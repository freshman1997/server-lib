#pragma once

#include <string>
#include <optional>
#include <utility>

namespace yuan::redis {

enum class RedisTransportErrorKind {
    connection,
    timeout,
    protocol,
    closed,
    invalid,
};

struct RedisTransportError {
    RedisTransportErrorKind kind = RedisTransportErrorKind::connection;
    std::string message;
};

template <typename T>
class RedisResult {
public:
    RedisResult() = default;
    RedisResult(T value) : value_(std::move(value)) {}
    RedisResult(RedisTransportError error) : error_(std::move(error)) {}

    static RedisResult failure(RedisTransportErrorKind kind, std::string message)
    {
        return RedisResult(RedisTransportError{kind, std::move(message)});
    }

    explicit operator bool() const noexcept { return value_.has_value(); }
    bool has_value() const noexcept { return value_.has_value(); }
    const T &value() const { return *value_; }
    T &value() { return *value_; }
    const RedisTransportError &error() const { return error_; }

private:
    std::optional<T> value_;
    RedisTransportError error_{};
};

} // namespace yuan::redis
