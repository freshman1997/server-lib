#pragma once

#include "base/buffer/byte_buffer.h"
#include "yuan/redis/value.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yuan::redis {

struct RedisCommand {
    std::string name;
    std::vector<std::string> arguments;
};

class RespEncoder {
public:
    static ::yuan::buffer::ByteBuffer encode(std::span<const std::string_view> parts);
    static ::yuan::buffer::ByteBuffer encode(const RedisCommand &command);
};

enum class RespDecodeStatus {
    need_more,
    complete,
    protocol_error,
};

struct RespDecodeResult {
    RespDecodeStatus status = RespDecodeStatus::need_more;
    RedisValue value;
    std::string error;
};

class RespDecoder {
public:
    explicit RespDecoder(std::size_t max_frame_bytes = 16 * 1024 * 1024);

    void append(std::span<const char> bytes);
    void append(std::string_view bytes);
    RespDecodeResult next();
    std::size_t buffered_bytes() const noexcept;
    void clear() noexcept;

private:
    std::string input_;
    std::size_t offset_ = 0;
    std::size_t max_frame_bytes_;
};

} // namespace yuan::redis
