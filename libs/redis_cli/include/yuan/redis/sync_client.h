#pragma once

#include "coroutine/runtime_view.h"
#include "coroutine/task.h"
#include "net/runtime/network_runtime.h"
#include "yuan/redis/async_client.h"

#include <condition_variable>
#include <exception>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

namespace yuan::redis {

class RedisIoContext : public std::enable_shared_from_this<RedisIoContext> {
public:
    RedisIoContext();
    ~RedisIoContext();

    RedisIoContext(const RedisIoContext &) = delete;
    RedisIoContext &operator=(const RedisIoContext &) = delete;

    coroutine::RuntimeView runtime_view() const noexcept;

    template <typename T>
    static coroutine::Task<void> run_task_to_promise(
        coroutine::Task<T> task,
        std::shared_ptr<std::promise<T>> promise)
    {
        try {
            promise->set_value(co_await task);
        } catch (...) {
            promise->set_exception(std::current_exception());
        }
    }

    template <typename T, typename Factory>
    T invoke(Factory factory)
    {
        auto promise = std::make_shared<std::promise<T>>();
        auto future = promise->get_future();
        runtime_->dispatch([factory = std::move(factory), promise]() mutable {
            auto driver = run_task_to_promise<T>(factory(), std::move(promise));
            driver.resume();
            driver.detach();
        });
        return future.get();
    }

    void stop();

private:
    std::unique_ptr<net::NetworkRuntime> runtime_;
    std::thread thread_;
};

class SyncRedisClient : public RedisCommandsMixin<SyncRedisClient, RedisResult<RedisValue>> {
public:
    using CommandsBase = RedisCommandsMixin<SyncRedisClient, RedisResult<RedisValue>>;
    using CommandsBase::pipeline;

    explicit SyncRedisClient(RedisOptions options, std::shared_ptr<RedisIoContext> context = {});
    ~SyncRedisClient();

    SyncRedisClient(const SyncRedisClient &) = delete;
    SyncRedisClient &operator=(const SyncRedisClient &) = delete;

    RedisResult<RedisValue> execute(std::string command, std::vector<std::string> arguments = {});
    RedisResult<RedisValue> pipeline(std::vector<RedisCommand> commands);
    RedisResult<RedisValue> multi_exec(std::vector<RedisCommand> commands,
                                       std::vector<std::string> watch_keys = {});
    RedisResult<RedisValue> multi_exec(const std::vector<std::string> &commands,
                                       const std::vector<std::string> &watch_keys = {});
    RedisResult<RedisValue> close();

    bool connected() const;
    const RedisOptions &options() const noexcept { return options_; }
    std::shared_ptr<RedisIoContext> context() const noexcept { return context_; }

private:
    std::shared_ptr<RedisIoContext> context_;
    RedisOptions options_;
    std::shared_ptr<AsyncRedisClient> async_;
};

} // namespace yuan::redis
