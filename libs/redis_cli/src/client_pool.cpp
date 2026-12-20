#include "yuan/redis/client_pool.h"

namespace yuan::redis
{

    PooledRedisClient::PooledRedisClient(std::shared_ptr<SyncRedisClient> client, std::weak_ptr<RedisClientPool> pool,
                                         std::size_t slot)
        : client_(std::move(client)), pool_(std::move(pool)), slot_(slot)
    {
    }

    PooledRedisClient::~PooledRedisClient()
    {
        release();
    }
    PooledRedisClient::PooledRedisClient(PooledRedisClient &&other) noexcept
        : client_(std::move(other.client_)), pool_(std::move(other.pool_)), slot_(other.slot_)
    {
        other.slot_ = 0;
    }

    PooledRedisClient &PooledRedisClient::operator=(PooledRedisClient &&other) noexcept
    {
        if (this != &other) {
            release();
            client_ = std::move(other.client_);
            pool_ = std::move(other.pool_);
            slot_ = other.slot_;
            other.slot_ = 0;
        }
        return *this;
    }

    void PooledRedisClient::release()
    {
        if (client_) {
            if (auto pool = pool_.lock())
                pool->release(slot_);
            client_.reset();
        }
    }

    bool PooledRedisClient::connected() const
    {
        return client_ && client_->connected();
    }
    RedisResult<RedisValue> PooledRedisClient::execute(std::string command, std::vector<std::string> arguments)
    {
        if (!client_)
            return RedisResult<RedisValue>::failure(RedisTransportErrorKind::invalid, "empty pooled redis client");
        return client_->execute(std::move(command), std::move(arguments));
    }
    RedisResult<RedisValue> PooledRedisClient::pipeline(std::vector<RedisCommand> commands)
    {
        if (!client_)
            return RedisResult<RedisValue>::failure(RedisTransportErrorKind::invalid, "empty pooled redis client");
        return client_->pipeline(std::move(commands));
    }
    RedisResult<RedisValue> PooledRedisClient::multi_exec(std::vector<RedisCommand> commands,
                                                          std::vector<std::string> watch_keys)
    {
        if (!client_)
            return RedisResult<RedisValue>::failure(RedisTransportErrorKind::invalid, "empty pooled redis client");
        return client_->multi_exec(std::move(commands), std::move(watch_keys));
    }
    RedisResult<RedisValue> PooledRedisClient::multi_exec(const std::vector<std::string> &commands,
                                                          const std::vector<std::string> &watch_keys)
    {
        if (!client_)
            return RedisResult<RedisValue>::failure(RedisTransportErrorKind::invalid, "empty pooled redis client");
        return client_->multi_exec(commands, watch_keys);
    }

    RedisClientPool::~RedisClientPool()
    {
        close();
    }

    bool RedisClientPool::init(RedisOptions options, std::size_t size, std::shared_ptr<RedisIoContext> context)
    {
        close();
        if (size == 0)
            size = 1;
        context_ = context ? std::move(context) : std::make_shared<RedisIoContext>();
        std::vector<std::shared_ptr<SyncRedisClient>> clients;
        clients.reserve(size);
        for (std::size_t i = 0; i < size; ++i) {
            auto client_options = options;
            if (!client_options.name.empty())
                client_options.name += "-pool-" + std::to_string(i);
            clients.push_back(std::make_shared<SyncRedisClient>(std::move(client_options), context_));
            auto result = clients.back()->ping();
            if (!result || result.value().is_error()) {
                for (auto &client : clients)
                    client->close();
                clients.clear();
                context_.reset();
                return false;
            }
        }
        {
            std::lock_guard lock(mutex_);
            clients_ = std::move(clients);
            free_slots_.clear();
            for (std::size_t i = 0; i < clients_.size(); ++i)
                free_slots_.push_back(i);
            closing_ = false;
        }
        available_.notify_all();
        return true;
    }

    std::optional<PooledRedisClient> RedisClientPool::acquire(std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(mutex_);
        const auto ready = [this] { return closing_ || !free_slots_.empty(); };
        if (timeout.count() == 0)
            available_.wait(lock, ready);
        else if (!available_.wait_for(lock, timeout, ready))
            return std::nullopt;
        if (closing_ || free_slots_.empty())
            return std::nullopt;
        const auto slot = free_slots_.front();
        free_slots_.pop_front();
        return PooledRedisClient(clients_[slot], shared_from_this(), slot);
    }

    void RedisClientPool::release(std::size_t slot)
    {
        std::lock_guard lock(mutex_);
        if (closing_ || slot >= clients_.size())
            return;
        free_slots_.push_back(slot);
        available_.notify_one();
    }

    void RedisClientPool::close()
    {
        std::vector<std::shared_ptr<SyncRedisClient>> clients;
        {
            std::lock_guard lock(mutex_);
            if (closing_ && clients_.empty())
                return;
            closing_ = true;
            clients = std::move(clients_);
            free_slots_.clear();
        }
        available_.notify_all();
        for (auto &client : clients)
            client->close();
        context_.reset();
    }

    bool RedisClientPool::closing() const
    {
        std::lock_guard lock(mutex_);
        return closing_;
    }
    std::size_t RedisClientPool::size() const
    {
        std::lock_guard lock(mutex_);
        return clients_.size();
    }
    std::size_t RedisClientPool::available() const
    {
        std::lock_guard lock(mutex_);
        return free_slots_.size();
    }
    std::size_t RedisClientPool::in_use() const
    {
        std::lock_guard lock(mutex_);
        return clients_.size() >= free_slots_.size() ? (clients_.size() - free_slots_.size()) : 0;
    }

} // namespace yuan::redis
