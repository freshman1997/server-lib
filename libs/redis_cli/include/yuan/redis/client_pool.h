#pragma once

#include "yuan/redis/sync_client.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>

namespace yuan::redis {

class RedisClientPool;

class PooledRedisClient : public RedisCommandsMixin<PooledRedisClient, RedisResult<RedisValue>> {
public:
    using CommandsBase = RedisCommandsMixin<PooledRedisClient, RedisResult<RedisValue>>;
    using CommandsBase::pipeline;

    PooledRedisClient() = default;
    ~PooledRedisClient();
    PooledRedisClient(PooledRedisClient &&other) noexcept;
    PooledRedisClient &operator=(PooledRedisClient &&other) noexcept;
    PooledRedisClient(const PooledRedisClient &) = delete;
    PooledRedisClient &operator=(const PooledRedisClient &) = delete;

    explicit operator bool() const noexcept { return static_cast<bool>(client_); }
    SyncRedisClient *operator->() noexcept { return client_.get(); }
    const SyncRedisClient *operator->() const noexcept { return client_.get(); }
    SyncRedisClient &client() { return *client_; }
    const SyncRedisClient &client() const { return *client_; }

    bool connected() const;
    RedisResult<RedisValue> execute(std::string command, std::vector<std::string> arguments = {});
    RedisResult<RedisValue> pipeline(std::vector<RedisCommand> commands);
    RedisResult<RedisValue> multi_exec(std::vector<RedisCommand> commands,
                                       std::vector<std::string> watch_keys = {});
    RedisResult<RedisValue> multi_exec(const std::vector<std::string> &commands,
                                       const std::vector<std::string> &watch_keys = {});

private:
    friend class RedisClientPool;
    PooledRedisClient(std::shared_ptr<SyncRedisClient> client,
                      std::weak_ptr<RedisClientPool> pool, std::size_t slot);
    void release();

    std::shared_ptr<SyncRedisClient> client_;
    std::weak_ptr<RedisClientPool> pool_;
    std::size_t slot_ = 0;
};

class RedisClientPool : public std::enable_shared_from_this<RedisClientPool> {
public:
    RedisClientPool() = default;
    ~RedisClientPool();
    RedisClientPool(const RedisClientPool &) = delete;
    RedisClientPool &operator=(const RedisClientPool &) = delete;

    bool init(RedisOptions options, std::size_t size,
              std::shared_ptr<RedisIoContext> context = {});
    std::optional<PooledRedisClient> acquire(std::chrono::milliseconds timeout = {});
    void close();
    bool closing() const;
    std::size_t size() const;
    std::size_t available() const;
    std::size_t in_use() const;

private:
    friend class PooledRedisClient;
    void release(std::size_t slot);

    mutable std::mutex mutex_;
    std::condition_variable available_;
    std::vector<std::shared_ptr<SyncRedisClient>> clients_;
    std::deque<std::size_t> free_slots_;
    std::shared_ptr<RedisIoContext> context_;
    bool closing_ = true;
};

} // namespace yuan::redis
