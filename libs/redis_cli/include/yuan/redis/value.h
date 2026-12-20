#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace yuan::redis {

struct RedisError {
    std::string message;
};

class RedisValue;
using RedisArray = std::vector<RedisValue>;
using RedisMap = std::vector<std::pair<RedisValue, RedisValue>>;

class RedisValue {
public:
    using Storage = std::variant<std::monostate, bool, std::int64_t, double,
                                 std::string, RedisError, RedisArray, RedisMap>;

    RedisValue() = default;
    RedisValue(std::nullptr_t) {}
    RedisValue(bool value) : value_(value) {}
    RedisValue(std::int64_t value) : value_(value) {}
    RedisValue(int value) : value_(static_cast<std::int64_t>(value)) {}
    RedisValue(double value) : value_(value) {}
    RedisValue(std::string value) : value_(std::move(value)) {}
    RedisValue(std::string_view value) : value_(std::string(value)) {}
    RedisValue(const char *value) : value_(std::string(value ? value : "")) {}
    RedisValue(RedisError value) : value_(std::move(value)) {}
    RedisValue(RedisArray value) : value_(std::move(value)) {}
    RedisValue(RedisMap value) : value_(std::move(value)) {}

    bool is_null() const noexcept;
    bool is_bool() const noexcept;
    bool is_int() const noexcept;
    bool is_double() const noexcept;
    bool is_string() const noexcept;
    bool is_error() const noexcept;
    bool is_array() const noexcept;
    bool is_map() const noexcept;

    const std::string &as_string() const noexcept;
    std::optional<bool> as_bool() const noexcept;
    std::optional<std::int64_t> as_int() const noexcept;
    std::optional<double> as_double() const noexcept;
    const RedisArray *as_array() const noexcept;
    RedisArray *as_array() noexcept;
    const RedisMap *as_map() const noexcept;
    RedisMap *as_map() noexcept;
    const RedisError *as_error() const noexcept;

    std::string to_string() const;
    const Storage &storage() const noexcept { return value_; }

private:
    Storage value_;
};

} // namespace yuan::redis
