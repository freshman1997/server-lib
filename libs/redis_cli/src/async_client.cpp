#include "yuan/redis/async_client.h"

#include "coroutine/io_awaitable.h"
#include "event/event_loop.h"
#include "net/connection/connection.h"

#include <algorithm>
#include <coroutine>
#include <deque>

namespace yuan::redis
{

    struct AsyncRedisClient::Gate
    {
        bool locked = false;
        std::deque<std::coroutine_handle<>> waiters;
        net::EventLoop *loop = nullptr;

        struct LockAwaiter
        {
            Gate *gate;
            bool await_ready() noexcept
            {
                if (!gate->locked) {
                    gate->locked = true;
                    return true;
                }
                return false;
            }
            void await_suspend(std::coroutine_handle<> h) noexcept
            {
                gate->waiters.push_back(h);
            }
            void await_resume() noexcept {}
        };

        struct Guard
        {
            Gate *gate = nullptr;
            explicit Guard(Gate *g) noexcept : gate(g) {}
            Guard(const Guard &) = delete;
            Guard &operator=(const Guard &) = delete;
            Guard(Guard &&other) noexcept : gate(other.gate) { other.gate = nullptr; }
            ~Guard()
            {
                if (gate)
                    gate->unlock();
            }
        };

        LockAwaiter lock() noexcept { return LockAwaiter{this}; }

        void unlock() noexcept
        {
            if (!waiters.empty()) {
                auto next = waiters.front();
                waiters.pop_front();
                if (loop)
                    loop->post_coroutine(next);
                else
                    next.resume();
            } else {
                locked = false;
            }
        }
    };

    AsyncRedisClient::AsyncRedisClient(coroutine::RuntimeView runtime, RedisOptions options)
        : runtime_(runtime), options_(std::move(options)), decoder_(options_.max_response_bytes),
          gate_(std::make_unique<Gate>())
    {
        auto loop = runtime_.event_loop();
        gate_->loop = loop ? &*loop : nullptr;
    }

    AsyncRedisClient::~AsyncRedisClient()
    {
        connection_.reset();
    }

    bool AsyncRedisClient::connected() const noexcept
    {
        return connected_ && connection_ && connection_->is_connected();
    }

    RedisResult<RedisValue> AsyncRedisClient::transport(RedisTransportErrorKind kind, std::string message) const
    {
        return RedisResult<RedisValue>::failure(kind, std::move(message));
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisClient::connect_locked()
    {
        if (connected())
            co_return RedisResult<RedisValue>(RedisValue{"OK"});

        connection_.reset();
        connected_ = false;
        bootstrapped_ = false;
        decoder_.clear();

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
            co_return transport(last_kind, "redis connection failed");

        bootstrapped_ = true;
        if (!options_.password.empty()) {
            std::vector<std::string> auth_args;
            if (!options_.username.empty())
                auth_args.push_back(options_.username);
            auth_args.push_back(options_.password);
            RedisCommand auth_command{"AUTH", std::move(auth_args)};
            auto auth_result = co_await send_locked(auth_command);
            if (!auth_result || auth_result.value().is_error()) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return auth_result;
            }
        }
        if (options_.database != 0) {
            std::vector<std::string> select_args{std::to_string(options_.database)};
            RedisCommand select_command{"SELECT", std::move(select_args)};
            auto select_result = co_await send_locked(select_command);
            if (!select_result || select_result.value().is_error()) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return select_result;
            }
        }
        if (!options_.name.empty()) {
            std::vector<std::string> name_args{"SETNAME", options_.name};
            RedisCommand name_command{"CLIENT", std::move(name_args)};
            auto name_result = co_await send_locked(name_command);
            if (!name_result) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return name_result;
            }
        }
        co_return RedisResult<RedisValue>(RedisValue{"OK"});
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisClient::send_locked(const RedisCommand &command)
    {
        if (!connected())
            co_return RedisResult<RedisValue>::failure(RedisTransportErrorKind::closed, "redis connection is closed");

        const auto write_result = co_await coroutine::async_write(runtime_, connection_, RespEncoder::encode(command),
                                                                  options_.command_timeout_ms);
        if (write_result.status != coroutine::IoStatus::success) {
            connected_ = false;
            bootstrapped_ = false;
            connection_.reset();
            const auto kind = write_result.status == coroutine::IoStatus::timed_out
                                  ? RedisTransportErrorKind::timeout
                                  : RedisTransportErrorKind::connection;
            co_return transport(kind, "redis write failed");
        }

        for (;;) {
            auto decoded = decoder_.next();
            if (decoded.status == RespDecodeStatus::complete)
                co_return RedisResult<RedisValue>(std::move(decoded.value));
            if (decoded.status == RespDecodeStatus::protocol_error) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return transport(RedisTransportErrorKind::protocol, std::move(decoded.error));
            }
            const auto read_result = co_await coroutine::async_read(runtime_, connection_, options_.command_timeout_ms);
            if (read_result.status != coroutine::IoStatus::success) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                const auto kind = read_result.status == coroutine::IoStatus::timed_out
                                      ? RedisTransportErrorKind::timeout
                                      : RedisTransportErrorKind::connection;
                co_return transport(kind, "redis read failed");
            }
            decoder_.append(read_result.data.readable_span());
        }
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisClient::execute_locked(const RedisCommand &command)
    {
        const bool was_connected = connected();
        if (!was_connected) {
            auto connection_result = co_await connect_locked();
            if (!connection_result)
                co_return connection_result;
        }
        auto res = co_await send_locked(command);
        if (!res && was_connected && options_.reconnect &&
            res.error().kind == RedisTransportErrorKind::connection) {
            auto reconnect_result = co_await connect_locked();
            if (!reconnect_result)
                co_return reconnect_result;
            co_return co_await send_locked(command);
        }
        co_return res;
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisClient::execute(std::string command,
                                                                       std::vector<std::string> arguments)
    {
        co_await gate_->lock();
        Gate::Guard guard(gate_.get());
        RedisCommand request{std::move(command), std::move(arguments)};
        co_return co_await execute_locked(request);
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisClient::pipeline(std::vector<RedisCommand> commands)
    {
        if (commands.empty())
            co_return RedisResult<RedisValue>(RedisValue(RedisArray{}));
        co_await gate_->lock();
        Gate::Guard guard(gate_.get());
        if (!connected()) {
            auto connection_result = co_await connect_locked();
            if (!connection_result)
                co_return connection_result;
        }
        std::size_t bytes = 0;
        std::vector<::yuan::buffer::ByteBuffer> encoded;
        encoded.reserve(commands.size());
        for (const auto &command : commands) {
            encoded.push_back(RespEncoder::encode(command));
            bytes += encoded.back().readable_bytes();
        }
        ::yuan::buffer::ByteBuffer payload(bytes);
        for (const auto &part : encoded)
            payload.append(part.readable_span());
        const auto write_result =
            co_await coroutine::async_write(runtime_, connection_, std::move(payload), options_.command_timeout_ms);
        if (write_result.status != coroutine::IoStatus::success) {
            connected_ = false;
            bootstrapped_ = false;
            connection_.reset();
            co_return transport(write_result.status == coroutine::IoStatus::timed_out
                                    ? RedisTransportErrorKind::timeout
                                    : RedisTransportErrorKind::connection,
                                "redis pipeline write failed");
        }

        RedisArray values;
        values.reserve(commands.size());
        while (values.size() < commands.size()) {
            auto decoded = decoder_.next();
            if (decoded.status == RespDecodeStatus::complete) {
                values.push_back(std::move(decoded.value));
                continue;
            }
            if (decoded.status == RespDecodeStatus::protocol_error) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return transport(RedisTransportErrorKind::protocol, std::move(decoded.error));
            }
            const auto read_result = co_await coroutine::async_read(runtime_, connection_, options_.command_timeout_ms);
            if (read_result.status != coroutine::IoStatus::success) {
                connected_ = false;
                bootstrapped_ = false;
                connection_.reset();
                co_return transport(read_result.status == coroutine::IoStatus::timed_out
                                        ? RedisTransportErrorKind::timeout
                                        : RedisTransportErrorKind::connection,
                                    "redis pipeline read failed");
            }
            decoder_.append(read_result.data.readable_span());
        }
        co_return RedisResult<RedisValue>(RedisValue(std::move(values)));
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisClient::close()
    {
        co_await gate_->lock();
        Gate::Guard guard(gate_.get());
        if (connection_) {
            const auto status = co_await coroutine::async_close(runtime_, connection_);
            connection_.reset();
            connected_ = false;
            bootstrapped_ = false;
            co_return status == coroutine::IoStatus::success
                ? RedisResult<RedisValue>(RedisValue{"OK"})
                : transport(RedisTransportErrorKind::closed, "redis close failed");
        }
        co_return RedisResult<RedisValue>(RedisValue{"OK"});
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisClient::multi_exec(
        std::vector<RedisCommand> commands, std::vector<std::string> watch_keys)
    {
        co_await gate_->lock();
        Gate::Guard guard(gate_.get());
        if (!watch_keys.empty()) {
            RedisCommand watch_cmd{"WATCH", std::move(watch_keys)};
            auto watch_res = co_await execute_locked(watch_cmd);
            if (!watch_res || watch_res.value().is_error())
                co_return watch_res;
        }
        RedisCommand multi_cmd{"MULTI", {}};
        auto multi_res = co_await execute_locked(multi_cmd);
        if (!multi_res || multi_res.value().is_error()) {
            if (!watch_keys.empty()) {
                RedisCommand unwatch_cmd{"UNWATCH", {}};
                (void)co_await execute_locked(unwatch_cmd);
            }
            co_return multi_res;
        }
        for (auto &cmd : commands) {
            auto queued = co_await send_locked(cmd);
            if (!queued || queued.value().is_error()) {
                RedisCommand discard_cmd{"DISCARD", {}};
                (void)co_await send_locked(discard_cmd);
                co_return queued;
            }
        }
        RedisCommand exec_cmd{"EXEC", {}};
        co_return co_await send_locked(exec_cmd);
    }

    coroutine::Task<RedisResult<RedisValue>> AsyncRedisClient::multi_exec(
        std::vector<std::string> commands, std::vector<std::string> watch_keys)
    {
        co_return co_await multi_exec(detail::parse_command_lines(commands), std::move(watch_keys));
    }

} // namespace yuan::redis
