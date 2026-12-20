#include "yuan/redis/value.h"

#include <iomanip>
#include <sstream>

namespace yuan::redis
{
    bool RedisValue::is_null() const noexcept
    {
        return std::holds_alternative<std::monostate>(value_);
    }
    bool RedisValue::is_bool() const noexcept
    {
        return std::holds_alternative<bool>(value_);
    }
    bool RedisValue::is_int() const noexcept
    {
        return std::holds_alternative<std::int64_t>(value_);
    }
    bool RedisValue::is_double() const noexcept
    {
        return std::holds_alternative<double>(value_);
    }
    bool RedisValue::is_string() const noexcept
    {
        return std::holds_alternative<std::string>(value_);
    }
    bool RedisValue::is_error() const noexcept
    {
        return std::holds_alternative<RedisError>(value_);
    }
    bool RedisValue::is_array() const noexcept
    {
        return std::holds_alternative<RedisArray>(value_);
    }
    bool RedisValue::is_map() const noexcept
    {
        return std::holds_alternative<RedisMap>(value_);
    }

    const std::string &RedisValue::as_string() const noexcept
    {
        static const std::string empty;
        const auto *value = std::get_if<std::string>(&value_);
        return value ? *value : empty;
    }

    std::optional<bool> RedisValue::as_bool() const noexcept
    {
        if (const auto *value = std::get_if<bool>(&value_))
            return *value;
        return std::nullopt;
    }

    std::optional<std::int64_t> RedisValue::as_int() const noexcept
    {
        if (const auto *value = std::get_if<std::int64_t>(&value_))
            return *value;
        return std::nullopt;
    }

    std::optional<double> RedisValue::as_double() const noexcept
    {
        if (const auto *value = std::get_if<double>(&value_))
            return *value;
        return std::nullopt;
    }

    const RedisArray *RedisValue::as_array() const noexcept
    {
        return std::get_if<RedisArray>(&value_);
    }
    RedisArray *RedisValue::as_array() noexcept
    {
        return std::get_if<RedisArray>(&value_);
    }
    const RedisMap *RedisValue::as_map() const noexcept
    {
        return std::get_if<RedisMap>(&value_);
    }
    RedisMap *RedisValue::as_map() noexcept
    {
        return std::get_if<RedisMap>(&value_);
    }
    const RedisError *RedisValue::as_error() const noexcept
    {
        return std::get_if<RedisError>(&value_);
    }

    std::string RedisValue::to_string() const
    {
        if (is_null())
            return {};
        if (const auto *value = std::get_if<bool>(&value_))
            return *value ? "true" : "false";
        if (const auto *value = std::get_if<std::int64_t>(&value_))
            return std::to_string(*value);
        if (const auto *value = std::get_if<double>(&value_)) {
            std::ostringstream stream;
            stream << std::setprecision(17) << *value;
            return stream.str();
        }
        if (const auto *value = std::get_if<std::string>(&value_))
            return *value;
        if (const auto *value = std::get_if<RedisError>(&value_))
            return value->message;
        if (const auto *value = std::get_if<RedisArray>(&value_)) {
            std::string result = "[";
            for (std::size_t i = 0; i < value->size(); ++i) {
                if (i != 0)
                    result += ",";
                result += (*value)[i].to_string();
            }
            return result + "]";
        }
        const auto &map = std::get<RedisMap>(value_);
        std::string result = "{";
        for (std::size_t i = 0; i < map.size(); ++i) {
            if (i != 0)
                result += ",";
            result += map[i].first.to_string() + ":" + map[i].second.to_string();
        }
        return result + "}";
    }

} // namespace yuan::redis
