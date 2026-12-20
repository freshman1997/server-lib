#pragma once

#include "coroutine/runtime_view.h"
#include "coroutine/task.h"
#include "yuan/redis/option.h"
#include "yuan/redis/resp_codec.h"
#include "yuan/redis/result.h"
#include "yuan/redis/sync_client.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace yuan::net { class Connection; }

namespace yuan::redis {

struct SubMessage {
    std::string channel;
    std::string message;
};

struct PSubMessage {
    std::string pattern;
    std::string channel;
    std::string message;
};

enum class PubSubMessageKind {
    message,
    pmessage,
    subscribe,
    unsubscribe,
    psubscribe,
    punsubscribe,
    pong,
    unknown,
};

struct PubSubMessage {
    PubSubMessageKind kind = PubSubMessageKind::unknown;
    std::string channel;
    std::string pattern;
    std::string payload;
    std::int64_t subscription_count = 0;
    RedisValue raw;
};

class AsyncRedisSubscriber : public std::enable_shared_from_this<AsyncRedisSubscriber> {
public:
    AsyncRedisSubscriber(coroutine::RuntimeView runtime, RedisOptions options);
    ~AsyncRedisSubscriber();

    AsyncRedisSubscriber(const AsyncRedisSubscriber &) = delete;
    AsyncRedisSubscriber &operator=(const AsyncRedisSubscriber &) = delete;

    coroutine::Task<RedisResult<RedisValue>> subscribe(std::vector<std::string> channels);
    coroutine::Task<RedisResult<RedisValue>> psubscribe(std::vector<std::string> patterns);
    coroutine::Task<RedisResult<RedisValue>> unsubscribe(std::vector<std::string> channels = {});
    coroutine::Task<RedisResult<RedisValue>> punsubscribe(std::vector<std::string> patterns = {});
    coroutine::Task<RedisResult<RedisValue>> subscribe_mixed(std::vector<std::string> channels,
                                                             std::vector<std::string> patterns);
    coroutine::Task<RedisResult<RedisValue>> unsubscribe_mixed(std::vector<std::string> channels,
                                                               std::vector<std::string> patterns);
    coroutine::Task<RedisResult<RedisValue>> update_subscriptions(
        std::vector<std::string> subscribe_channels,
        std::vector<std::string> subscribe_patterns,
        std::vector<std::string> unsubscribe_channels,
        std::vector<std::string> unsubscribe_patterns);
    coroutine::Task<RedisResult<PubSubMessage>> next_message(std::uint32_t timeout_ms = 0);
    coroutine::Task<RedisResult<RedisValue>> ping(std::string payload = "");
    coroutine::Task<RedisResult<RedisValue>> close();

    bool connected() const noexcept;
    std::size_t pending_messages() const noexcept { return pending_.size(); }
    const RedisOptions &options() const noexcept { return options_; }

private:
    coroutine::Task<RedisResult<RedisValue>> connect_locked();
    coroutine::Task<RedisResult<RedisValue>> send_raw(const RedisCommand &command);
    coroutine::Task<RedisResult<RedisValue>> read_frame(std::uint32_t timeout_ms);
    coroutine::Task<RedisResult<RedisValue>> send_subscription_cmd(std::string cmd_name,
                                                                   std::vector<std::string> targets,
                                                                   std::string_view expected_kind);
    static PubSubMessage parse_pubsub_frame(RedisValue value);
    RedisResult<RedisValue> transport(RedisTransportErrorKind kind, std::string message) const;

    coroutine::RuntimeView runtime_;
    RedisOptions options_;
    std::shared_ptr<net::Connection> connection_;
    RespDecoder decoder_;
    std::deque<PubSubMessage> pending_;
    bool connected_ = false;
    bool bootstrapped_ = false;
};

class SyncRedisSubscriber {
public:
    explicit SyncRedisSubscriber(RedisOptions options, std::shared_ptr<RedisIoContext> context = {});
    ~SyncRedisSubscriber();

    SyncRedisSubscriber(const SyncRedisSubscriber &) = delete;
    SyncRedisSubscriber &operator=(const SyncRedisSubscriber &) = delete;

    RedisResult<RedisValue> subscribe(const std::vector<std::string> &channels);
    RedisResult<RedisValue> psubscribe(const std::vector<std::string> &patterns);
    RedisResult<RedisValue> unsubscribe(const std::vector<std::string> &channels = {});
    RedisResult<RedisValue> punsubscribe(const std::vector<std::string> &patterns = {});
    RedisResult<RedisValue> subscribe_mixed(const std::vector<std::string> &channels,
                                            const std::vector<std::string> &patterns);
    RedisResult<RedisValue> unsubscribe_mixed(const std::vector<std::string> &channels,
                                              const std::vector<std::string> &patterns);
    RedisResult<RedisValue> update_subscriptions(
        const std::vector<std::string> &subscribe_channels,
        const std::vector<std::string> &subscribe_patterns,
        const std::vector<std::string> &unsubscribe_channels,
        const std::vector<std::string> &unsubscribe_patterns);
    RedisResult<PubSubMessage> next_message(std::uint32_t timeout_ms = 0);
    RedisResult<RedisValue> ping(std::string payload = "");
    RedisResult<RedisValue> close();

    bool connected() const;
    const RedisOptions &options() const noexcept { return options_; }
    std::shared_ptr<RedisIoContext> context() const noexcept { return context_; }

private:
    std::shared_ptr<RedisIoContext> context_;
    RedisOptions options_;
    std::shared_ptr<AsyncRedisSubscriber> async_;
};

} // namespace yuan::redis
