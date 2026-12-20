#include "plugin_redis_storage.h"

#include "logger.h"

#include <algorithm>
#include <cstdlib>
#include <cstdint>

namespace yuan::app
{
    namespace
    {
        using RedisResult = yuan::redis::RedisResult<yuan::redis::RedisValue>;

        bool is_redis_error(const RedisResult &result)
        {
            return !result || result.value().is_error();
        }

        bool is_redis_null(const RedisResult &result)
        {
            return is_redis_error(result) || result.value().is_null();
        }

        bool is_positive_integer(const RedisResult &result)
        {
            return !is_redis_error(result) && result.value().is_int() &&
                   result.value().as_int().value_or(0) > 0;
        }
    }

    PluginRedisStorage::PluginRedisStorage(const std::string &plugin_name)
        : plugin_name_(plugin_name)
    {
    }

    PluginRedisStorage::~PluginRedisStorage()
    {
        if (client_ && client_->connected()) {
            client_->close();
        }
    }

    bool PluginRedisStorage::init()
    {
        if (initialized_) {
            return true;
        }

        try {
            yuan::redis::RedisOptions options;
            if (const char *host = std::getenv("YUAN_PLUGIN_REDIS_HOST"); host && *host != '\0') {
                config_.host = host;
            }
            if (const char *port = std::getenv("YUAN_PLUGIN_REDIS_PORT"); port && *port != '\0') {
                config_.port = std::atoi(port);
            }

            options.host = config_.host;
            options.port = static_cast<std::uint16_t>(config_.port);
            options.password = config_.password;
            options.database = config_.db;
            options.name = "plugin_" + plugin_name_;

            client_ = std::make_shared<yuan::redis::SyncRedisClient>(std::move(options));
            const auto ping = client_->ping();
            if (!ping || ping.value().is_error() || !client_->connected()) {
                LOG_ERROR("plugin redis storage: failed to connect redis for '{}'", plugin_name_);
                client_.reset();
                return false;
            }

            initialized_ = true;
            LOG_INFO("plugin redis storage initialized for '{}'", plugin_name_);
            return true;
        } catch (const std::exception &e) {
            LOG_ERROR("plugin redis storage init failed for '{}': {}", plugin_name_, e.what());
            return false;
        }
    }

    std::string PluginRedisStorage::make_key(const std::string &key) const
    {
        const auto &prefix = config_.key_prefix.empty() ? "yuan:plugin:" : config_.key_prefix;
        return prefix + plugin_name_ + ":" + key;
    }

    bool PluginRedisStorage::set(const std::string &key, const std::string &value)
    {
        if (!is_available()) return false;
        const auto result = client_->set(make_key(key), value);
        return !is_redis_error(result);
    }

    bool PluginRedisStorage::set(const std::string &key,
                                 const std::string &value,
                                 std::chrono::milliseconds ttl)
    {
        if (!is_available()) return false;
        const auto seconds = std::max<std::int64_t>(1, ttl.count() / 1000);
        const auto result = client_->execute("SET", {make_key(key), value, "EX", std::to_string(seconds)});
        return !is_redis_error(result);
    }

    std::optional<std::string> PluginRedisStorage::get(const std::string &key) const
    {
        if (!is_available()) return std::nullopt;
        const auto result = client_->get(make_key(key));
        if (is_redis_null(result)) return std::nullopt;
        return result.value().is_string()
                   ? std::optional<std::string>(result.value().as_string())
                   : std::optional<std::string>(result.value().to_string());
    }

    bool PluginRedisStorage::del(const std::string &key)
    {
        if (!is_available()) return false;
        return is_positive_integer(client_->del({make_key(key)}));
    }

    bool PluginRedisStorage::exists(const std::string &key) const
    {
        if (!is_available()) return false;
        return is_positive_integer(client_->exists(make_key(key)));
    }

    bool PluginRedisStorage::hset(const std::string &key,
                                  const std::string &field,
                                  const std::string &value)
    {
        if (!is_available()) return false;
        return !is_redis_error(client_->hset(make_key(key), field, value));
    }

    std::optional<std::string> PluginRedisStorage::hget(const std::string &key,
                                                        const std::string &field) const
    {
        if (!is_available()) return std::nullopt;
        const auto result = client_->hget(make_key(key), field);
        if (is_redis_null(result)) return std::nullopt;
        return result.value().is_string()
                   ? std::optional<std::string>(result.value().as_string())
                   : std::optional<std::string>(result.value().to_string());
    }

    bool PluginRedisStorage::hdel(const std::string &key, const std::string &field)
    {
        if (!is_available()) return false;
        return is_positive_integer(client_->execute("HDEL", {make_key(key), field}));
    }

    std::unordered_map<std::string, std::string> PluginRedisStorage::hgetall(const std::string &key) const
    {
        if (!is_available()) return {};
        const auto result = client_->hgetall(make_key(key));
        if (is_redis_error(result)) return {};

        std::unordered_map<std::string, std::string> out;
        if (const auto *map = result.value().as_map()) {
            for (const auto &[field, value] : *map) {
                out[field.to_string()] = value.to_string();
            }
        } else if (const auto *array = result.value().as_array()) {
            for (std::size_t i = 0; i + 1 < array->size(); i += 2) {
                out[(*array)[i].to_string()] = (*array)[i + 1].to_string();
            }
        }
        return out;
    }

    bool PluginRedisStorage::is_available() const
    {
        return initialized_ && client_ && client_->connected();
    }

} // namespace yuan::app
