#pragma once

#include "coroutine/runtime_view.h"
#include "coroutine/task.h"
#include "yuan/redis/commands.h"
#include "yuan/redis/option.h"
#include "yuan/redis/resp_codec.h"
#include "yuan/redis/result.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yuan::net { class Connection; }

namespace yuan::redis {

class AsyncRedisClient
    : public std::enable_shared_from_this<AsyncRedisClient>,
      public RedisCommandsMixin<AsyncRedisClient, coroutine::Task<RedisResult<RedisValue>>> {
public:
    using CommandsBase = RedisCommandsMixin<AsyncRedisClient, coroutine::Task<RedisResult<RedisValue>>>;
    using CommandsBase::pipeline;

    AsyncRedisClient(coroutine::RuntimeView runtime, RedisOptions options);
    ~AsyncRedisClient();

    AsyncRedisClient(const AsyncRedisClient &) = delete;
    AsyncRedisClient &operator=(const AsyncRedisClient &) = delete;

    coroutine::Task<RedisResult<RedisValue>> execute(std::string command,
                                                     std::vector<std::string> arguments = {});
    coroutine::Task<RedisResult<RedisValue>> pipeline(std::vector<RedisCommand> commands);
    coroutine::Task<RedisResult<RedisValue>> multi_exec(std::vector<RedisCommand> commands,
                                                        std::vector<std::string> watch_keys = {});
    coroutine::Task<RedisResult<RedisValue>> multi_exec(std::vector<std::string> commands,
                                                        std::vector<std::string> watch_keys = {});
    coroutine::Task<RedisResult<RedisValue>> close();

    bool connected() const noexcept;
    const RedisOptions &options() const noexcept { return options_; }

private:
    struct Gate;
    coroutine::Task<RedisResult<RedisValue>> execute_locked(const RedisCommand &command);
    coroutine::Task<RedisResult<RedisValue>> send_locked(const RedisCommand &command);
    coroutine::Task<RedisResult<RedisValue>> connect_locked();
    RedisResult<RedisValue> transport(RedisTransportErrorKind kind, std::string message) const;

    coroutine::RuntimeView runtime_;
    RedisOptions options_;
    std::shared_ptr<net::Connection> connection_;
    RespDecoder decoder_;
    std::unique_ptr<Gate> gate_;
    bool connected_ = false;
    bool bootstrapped_ = false;
};

} // namespace yuan::redis
