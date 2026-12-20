#include "yuan/redis/sync_client.h"

#include "net/runtime/network_runtime.h"

namespace yuan::redis
{

    RedisIoContext::RedisIoContext() : runtime_(std::make_unique<net::NetworkRuntime>())
    {
        thread_ = std::thread([this] { runtime_->run(); });
    }

    RedisIoContext::~RedisIoContext()
    {
        stop();
    }

    coroutine::RuntimeView RedisIoContext::runtime_view() const noexcept
    {
        return runtime_ ? runtime_->runtime_view() : coroutine::RuntimeView{};
    }

    void RedisIoContext::stop()
    {
        if (runtime_)
            runtime_->stop();
        if (thread_.joinable())
            thread_.join();
        runtime_.reset();
    }

    SyncRedisClient::SyncRedisClient(RedisOptions options, std::shared_ptr<RedisIoContext> context)
        : context_(context ? std::move(context) : std::make_shared<RedisIoContext>()), options_(std::move(options)),
          async_(std::make_shared<AsyncRedisClient>(context_->runtime_view(), options_))
    {
    }

    SyncRedisClient::~SyncRedisClient() = default;

    RedisResult<RedisValue> SyncRedisClient::execute(std::string command, std::vector<std::string> arguments)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [client = async_, command = std::move(command), arguments = std::move(arguments)]() mutable {
                return client->execute(std::move(command), std::move(arguments));
            });
    }

    RedisResult<RedisValue> SyncRedisClient::pipeline(std::vector<RedisCommand> commands)
    {
        return context_->invoke<RedisResult<RedisValue>>([client = async_, commands = std::move(commands)]() mutable {
            return client->pipeline(std::move(commands));
        });
    }

    RedisResult<RedisValue> SyncRedisClient::multi_exec(std::vector<RedisCommand> commands,
                                                        std::vector<std::string> watch_keys)
    {
        return context_->invoke<RedisResult<RedisValue>>(
            [client = async_, commands = std::move(commands), watch_keys = std::move(watch_keys)]() mutable {
                return client->multi_exec(std::move(commands), std::move(watch_keys));
            });
    }

    RedisResult<RedisValue> SyncRedisClient::multi_exec(const std::vector<std::string> &commands,
                                                        const std::vector<std::string> &watch_keys)
    {
        return multi_exec(detail::parse_command_lines(commands), watch_keys);
    }

    RedisResult<RedisValue> SyncRedisClient::close()
    {
        return context_->invoke<RedisResult<RedisValue>>([client = async_] { return client->close(); });
    }

    bool SyncRedisClient::connected() const
    {
        return async_->connected();
    }

} // namespace yuan::redis
