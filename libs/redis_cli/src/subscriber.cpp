#include "yuan/redis/subscriber.h"

#include "coroutine/io_awaitable.h"
#include "net/connection/connection.h"

namespace yuan::redis
{

    AsyncRedisSubscriber::AsyncRedisSubscriber(coroutine::RuntimeView runtime, RedisOptions options)
        : runtime_(runtime), options_(std::move(options)), decoder_(options_.max_response_bytes)
    {
    }

    AsyncRedisSubscriber::~AsyncRedisSubscriber()
    {
        connection_.reset();
    }

    bool AsyncRedisSubscriber::connected() const noexcept
    {
        return connected_ && connection_ && connection_->is_connected();
    }

    RedisResult<RedisValue> AsyncRedisSubscriber::transport(RedisTransportErrorKind kind, std::string message) const
    {
        return RedisResult<RedisValue>::failure(kind, std::move(message));
    }

    PubSubMessage AsyncRedisSubscriber::parse_pubsub_frame(RedisValue value)
    {
        PubSubMessage msg;
        if (const auto *arr = value.as_array(); arr && !arr->empty() && (*arr)[0].is_string()) {
            const auto &kind = (*arr)[0].as_string();
            if (kind == "message" && arr->size() >= 3) {
                msg.kind = PubSubMessageKind::message;
                msg.channel = (*arr)[1].as_string();
                msg.payload = (*arr)[2].as_string();
            } else if (kind == "pmessage" && arr->size() >= 4) {
                msg.kind = PubSubMessageKind::pmessage;
                msg.pattern = (*arr)[1].as_string();
                msg.channel = (*arr)[2].as_string();
                msg.payload = (*arr)[3].as_string();
            } else if (kind == "subscribe" || kind == "unsubscribe" || kind == "psubscribe" || kind == "punsubscribe") {
                if (kind == "subscribe")
                    msg.kind = PubSubMessageKind::subscribe;
                else if (kind == "unsubscribe")
                    msg.kind = PubSubMessageKind::unsubscribe;
                else if (kind == "psubscribe")
                    msg.kind = PubSubMessageKind::psubscribe;
                else
                    msg.kind = PubSubMessageKind::punsubscribe;
                if (arr->size() >= 2 && (*arr)[1].is_string()) {
                    if (kind == "psubscribe" || kind == "punsubscribe")
                        msg.pattern = (*arr)[1].as_string();
                    else
                        msg.channel = (*arr)[1].as_string();
                }
                if (arr->size() >= 3) {
                    if (auto cnt = (*arr)[2].as_int())
                        msg.subscription_count = *cnt;
                }
            } else if (kind == "pong") {
                msg.kind = PubSubMessageKind::pong;
                if (arr->size() >= 2 && (*arr)[1].is_string())
                    msg.payload = (*arr)[1].as_string();
            }
        } else if (value.is_string() && value.as_string() == "PONG") {
            msg.kind = PubSubMessageKind::pong;
            msg.payload = "PONG";
        }
        msg.raw = std::move(value);
        return msg;
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::connect_locked()
    {
        if (connected())
            co_return RedisResult<RedisValue>(RedisValue{"OK"});

        connection_.reset();
        connected_ = false;
        bootstrapped_ = false;
        decoder_.clear();
        pending_.clear();

        const std::uint32_t max_attempts = options_.reconnect ? (1u + options_.max_reconnect_retries) : 1u;
        RedisTransportErrorKind last_kind = RedisTransportErrorKind::connection;
        for (std::uint32_t attempt = 0; attempt < max_attempts; ++attempt) {
            const auto connection =
                co_await coroutine::async_connect(runtime_, options_.host, options_.port, options_.connect_timeout_ms);
            if (connection.result == coroutine::ConnectResult::success && connection.connection) {
                connection_ = connection.connection;
                connected_ = true;
                decoder_.clear();
                break;
            }
            last_kind = connection.result == coroutine::ConnectResult::timed_out
                            ? RedisTransportErrorKind::timeout
                            : RedisTransportErrorKind::connection;
        }
        if (!connected_)
            co_return transport(last_kind, "redis subscriber connection failed");

        bootstrapped_ = true;
        if (!options_.password.empty()) {
            std::vector<std::string> auth_args;
            if (!options_.username.empty())
                auth_args.push_back(options_.username);
            auth_args.push_back(options_.password);
            RedisCommand auth_cmd{"AUTH", std::move(auth_args)};
            auto sent = co_await send_raw(auth_cmd);
            if (!sent) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return sent;
            }
            auto auth_res = co_await read_frame(options_.command_timeout_ms);
            if (!auth_res || auth_res.value().is_error()) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return auth_res;
            }
        }
        if (options_.database != 0) {
            std::vector<std::string> select_args{std::to_string(options_.database)};
            RedisCommand select_cmd{"SELECT", std::move(select_args)};
            auto sent = co_await send_raw(select_cmd);
            if (!sent) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return sent;
            }
            auto select_res = co_await read_frame(options_.command_timeout_ms);
            if (!select_res || select_res.value().is_error()) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return select_res;
            }
        }
        if (!options_.name.empty()) {
            std::vector<std::string> name_args{"SETNAME", options_.name};
            RedisCommand name_cmd{"CLIENT", std::move(name_args)};
            auto sent = co_await send_raw(name_cmd);
            if (!sent) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return sent;
            }
            auto name_res = co_await read_frame(options_.command_timeout_ms);
            if (!name_res) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return name_res;
            }
        }
        co_return RedisResult<RedisValue>(RedisValue{"OK"});
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::send_raw(const RedisCommand &command)
    {
        if (!connected())
            co_return transport(RedisTransportErrorKind::closed, "redis subscriber connection is closed");
        const auto write_result = co_await coroutine::async_write(runtime_, connection_, RespEncoder::encode(command),
                                                                  options_.command_timeout_ms);
        if (write_result.status != coroutine::IoStatus::success) {
            connected_ = false;
            const auto kind = write_result.status == coroutine::IoStatus::timed_out
                                  ? RedisTransportErrorKind::timeout
                                  : RedisTransportErrorKind::connection;
            co_return transport(kind, "redis subscriber write failed");
        }
        co_return RedisResult<RedisValue>(RedisValue{"OK"});
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::read_frame(std::uint32_t timeout_ms)
    {
        if (!connected())
            co_return transport(RedisTransportErrorKind::closed, "redis subscriber connection is closed");
        for (;;) {
            auto decoded = decoder_.next();
            if (decoded.status == RespDecodeStatus::complete)
                co_return RedisResult<RedisValue>(std::move(decoded.value));
            if (decoded.status == RespDecodeStatus::protocol_error) {
                connected_ = false;
                co_return transport(RedisTransportErrorKind::protocol, std::move(decoded.error));
            }
            const auto read_result = co_await coroutine::async_read(runtime_, connection_, timeout_ms);
            if (read_result.status != coroutine::IoStatus::success) {
                if (read_result.status != coroutine::IoStatus::timed_out)
                    connected_ = false;
                const auto kind = read_result.status == coroutine::IoStatus::timed_out
                                      ? RedisTransportErrorKind::timeout
                                      : RedisTransportErrorKind::connection;
                co_return transport(kind, "redis subscriber read failed");
            }
            decoder_.append(read_result.data.readable_span());
        }
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::send_subscription_cmd(
        std::string cmd_name, std::vector<std::string> targets, std::string_view expected_kind)
    {
        if (!connected()) {
            auto conn_res = co_await connect_locked();
            if (!conn_res)
                co_return conn_res;
        }
        const std::size_t expected_acks = targets.empty() ? 1 : targets.size();
        RedisCommand sub_cmd{std::move(cmd_name), std::move(targets)};
        auto sent = co_await send_raw(sub_cmd);
        if (!sent)
            co_return sent;

        RedisArray acks;
        acks.reserve(expected_acks);
        while (acks.size() < expected_acks) {
            auto frame = co_await read_frame(options_.command_timeout_ms);
            if (!frame)
                co_return frame;
            if (frame.value().is_error())
                co_return frame;
            auto parsed = parse_pubsub_frame(frame.value());
            const bool is_expected =
                (expected_kind == "subscribe" && parsed.kind == PubSubMessageKind::subscribe) ||
                (expected_kind == "unsubscribe" && parsed.kind == PubSubMessageKind::unsubscribe) ||
                (expected_kind == "psubscribe" && parsed.kind == PubSubMessageKind::psubscribe) ||
                (expected_kind == "punsubscribe" && parsed.kind == PubSubMessageKind::punsubscribe);
            if (is_expected) {
                acks.push_back(std::move(frame.value()));
            } else {
                if (pending_.size() < options_.max_pubsub_pending_messages)
                    pending_.push_back(std::move(parsed));
            }
        }
        if (acks.size() == 1)
            co_return RedisResult<RedisValue>(std::move(acks.front()));
        co_return RedisResult<RedisValue>(RedisValue(std::move(acks)));
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::subscribe(std::vector<std::string> channels)
    {
        if (channels.empty())
            co_return transport(RedisTransportErrorKind::invalid, "subscribe requires at least one channel");
        co_return co_await send_subscription_cmd("SUBSCRIBE", std::move(channels), "subscribe");
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::psubscribe(std::vector<std::string> patterns)
    {
        if (patterns.empty())
            co_return transport(RedisTransportErrorKind::invalid, "psubscribe requires at least one pattern");
        co_return co_await send_subscription_cmd("PSUBSCRIBE", std::move(patterns), "psubscribe");
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::unsubscribe(std::vector<std::string> channels)
    {
        co_return co_await send_subscription_cmd("UNSUBSCRIBE", std::move(channels), "unsubscribe");
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::punsubscribe(std::vector<std::string> patterns)
    {
        co_return co_await send_subscription_cmd("PUNSUBSCRIBE", std::move(patterns), "punsubscribe");
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::subscribe_mixed(
        std::vector<std::string> channels, std::vector<std::string> patterns)
    {
        RedisArray results;
        if (!channels.empty()) {
            auto res = co_await subscribe(std::move(channels));
            if (!res)
                co_return res;
            results.push_back(std::move(res.value()));
        }
        if (!patterns.empty()) {
            auto res = co_await psubscribe(std::move(patterns));
            if (!res)
                co_return res;
            results.push_back(std::move(res.value()));
        }
        co_return RedisResult<RedisValue>(RedisValue(std::move(results)));
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::unsubscribe_mixed(
        std::vector<std::string> channels, std::vector<std::string> patterns)
    {
        RedisArray results;
        if (!channels.empty()) {
            auto res = co_await unsubscribe(std::move(channels));
            if (!res)
                co_return res;
            results.push_back(std::move(res.value()));
        }
        if (!patterns.empty()) {
            auto res = co_await punsubscribe(std::move(patterns));
            if (!res)
                co_return res;
            results.push_back(std::move(res.value()));
        }
        co_return RedisResult<RedisValue>(RedisValue(std::move(results)));
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::update_subscriptions(
        std::vector<std::string> subscribe_channels, std::vector<std::string> subscribe_patterns,
        std::vector<std::string> unsubscribe_channels, std::vector<std::string> unsubscribe_patterns)
    {
        RedisArray results;
        if (!unsubscribe_channels.empty()) {
            auto res = co_await unsubscribe(std::move(unsubscribe_channels));
            if (!res)
                co_return res;
            results.push_back(std::move(res.value()));
        }
        if (!unsubscribe_patterns.empty()) {
            auto res = co_await punsubscribe(std::move(unsubscribe_patterns));
            if (!res)
                co_return res;
            results.push_back(std::move(res.value()));
        }
        if (!subscribe_channels.empty()) {
            auto res = co_await subscribe(std::move(subscribe_channels));
            if (!res)
                co_return res;
            results.push_back(std::move(res.value()));
        }
        if (!subscribe_patterns.empty()) {
            auto res = co_await psubscribe(std::move(subscribe_patterns));
            if (!res)
                co_return res;
            results.push_back(std::move(res.value()));
        }
        co_return RedisResult<RedisValue>(RedisValue(std::move(results)));
    }

    coroutine::Task<RedisResult<PubSubMessage>> AsyncRedisSubscriber::next_message(std::uint32_t timeout_ms)
    {
        if (!pending_.empty()) {
            auto msg = std::move(pending_.front());
            pending_.pop_front();
            co_return RedisResult<PubSubMessage>(std::move(msg));
        }
        auto frame = co_await read_frame(timeout_ms);
        if (!frame)
            co_return RedisResult<PubSubMessage>::failure(frame.error().kind, frame.error().message);
        co_return RedisResult<PubSubMessage>(parse_pubsub_frame(std::move(frame.value())));
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::ping(std::string payload)
    {
        if (!connected()) {
            auto conn_res = co_await connect_locked();
            if (!conn_res)
                co_return conn_res;
        }
        std::vector<std::string> args;
        if (!payload.empty())
            args.push_back(std::move(payload));
        RedisCommand ping_cmd{"PING", std::move(args)};
        auto sent = co_await send_raw(ping_cmd);
        if (!sent)
            co_return sent;
        for (;;) {
            auto frame = co_await read_frame(options_.command_timeout_ms);
            if (!frame)
                co_return frame;
            auto parsed = parse_pubsub_frame(frame.value());
            if (parsed.kind == PubSubMessageKind::pong || frame.value().is_error())
                co_return frame;
            if (pending_.size() < options_.max_pubsub_pending_messages)
                pending_.push_back(std::move(parsed));
        }
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisSubscriber::close()
    {
        pending_.clear();
        if (connection_) {
            const auto status = co_await coroutine::async_close(runtime_, connection_);
            connection_.reset();
            connected_ = false;
            bootstrapped_ = false;
            co_return status == coroutine::IoStatus::success
                ? RedisResult<RedisValue>(RedisValue{"OK"})
                : transport(RedisTransportErrorKind::closed, "redis subscriber close failed");
        }
        co_return RedisResult<RedisValue>(RedisValue{"OK"});
    }

    SyncRedisSubscriber::SyncRedisSubscriber(RedisOptions options, std::shared_ptr<RedisIoContext> context)
        : context_(context ? std::move(context) : std::make_shared<RedisIoContext>()),
          options_(std::move(options)),
          async_(std::make_shared<AsyncRedisSubscriber>(context_->runtime_view(), options_))
    {
    }

    SyncRedisSubscriber::~SyncRedisSubscriber() = default;

    RedisResult<RedisValue> SyncRedisSubscriber::subscribe(const std::vector<std::string> &channels)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [sub = async_, channels]() { return sub->subscribe(channels); });
    }

    RedisResult<RedisValue> SyncRedisSubscriber::psubscribe(const std::vector<std::string> &patterns)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [sub = async_, patterns]() { return sub->psubscribe(patterns); });
    }

    RedisResult<RedisValue> SyncRedisSubscriber::unsubscribe(const std::vector<std::string> &channels)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [sub = async_, channels]() { return sub->unsubscribe(channels); });
    }

    RedisResult<RedisValue> SyncRedisSubscriber::punsubscribe(const std::vector<std::string> &patterns)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [sub = async_, patterns]() { return sub->punsubscribe(patterns); });
    }

    RedisResult<RedisValue> SyncRedisSubscriber::subscribe_mixed(
        const std::vector<std::string> &channels, const std::vector<std::string> &patterns)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [sub = async_, channels, patterns]() { return sub->subscribe_mixed(channels, patterns); });
    }

    RedisResult<RedisValue> SyncRedisSubscriber::unsubscribe_mixed(
        const std::vector<std::string> &channels, const std::vector<std::string> &patterns)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [sub = async_, channels, patterns]() { return sub->unsubscribe_mixed(channels, patterns); });
    }

    RedisResult<RedisValue> SyncRedisSubscriber::update_subscriptions(
        const std::vector<std::string> &subscribe_channels, const std::vector<std::string> &subscribe_patterns,
        const std::vector<std::string> &unsubscribe_channels, const std::vector<std::string> &unsubscribe_patterns)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [sub = async_, subscribe_channels, subscribe_patterns, unsubscribe_channels, unsubscribe_patterns]() {
                return sub->update_subscriptions(subscribe_channels, subscribe_patterns,
                                                 unsubscribe_channels, unsubscribe_patterns);
            });
    }

    RedisResult<PubSubMessage> SyncRedisSubscriber::next_message(std::uint32_t timeout_ms)
    {
        return context_->invoke<RedisResult<PubSubMessage>>(
            [sub = async_, timeout_ms]() { return sub->next_message(timeout_ms); });
    }

    RedisResult<RedisValue> SyncRedisSubscriber::ping(std::string payload)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [sub = async_, payload = std::move(payload)]() mutable { return sub->ping(std::move(payload)); });
    }

    RedisResult<RedisValue> SyncRedisSubscriber::close()
    {
        return context_->invoke<RedisResult<RedisValue>>([sub = async_]() { return sub->close(); });
    }

    bool SyncRedisSubscriber::connected() const
    {
        return async_->connected();
    }

} // namespace yuan::redis
