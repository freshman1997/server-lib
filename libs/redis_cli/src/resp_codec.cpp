#include "yuan/redis/resp_codec.h"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace yuan::redis
{
    namespace
    {

        enum class ParseStatus { complete, need_more, error };

        struct Parser
        {
            std::string_view input;
            std::size_t max_frame_bytes;
            std::size_t position = 0;
            std::string error;

            ParseStatus line(std::string_view &result)
            {
                const auto end = input.find("\r\n", position);
                if (end == std::string_view::npos)
                    return ParseStatus::need_more;
                result = input.substr(position, end - position);
                position = end + 2;
                return ParseStatus::complete;
            }

            bool number(std::string_view text, std::int64_t &result)
            {
                const auto *first = text.data();
                const auto *last = first + text.size();
                const auto parsed = std::from_chars(first, last, result);
                return parsed.ec == std::errc{} && parsed.ptr == last;
            }

            ParseStatus value(RedisValue &result)
            {
                if (position >= input.size())
                    return ParseStatus::need_more;
                const char type = input[position++];
                std::string_view line_value;
                switch (type) {
                    case '+':
                    case '=':
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        result = std::string(line_value);
                        return ParseStatus::complete;
                    case '-':
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        result = RedisError{std::string(line_value)};
                        return ParseStatus::complete;
                    case ':': {
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        std::int64_t number_value = 0;
                        if (!number(line_value, number_value))
                            return fail("invalid integer");
                        result = number_value;
                        return ParseStatus::complete;
                    }
                    case ',': {
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        std::string text(line_value);
                        char *end = nullptr;
                        const double number_value = std::strtod(text.c_str(), &end);
                        if (end != text.data() + text.size() || !std::isfinite(number_value))
                            return fail("invalid double");
                        result = number_value;
                        return ParseStatus::complete;
                    }
                    case '#':
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        if (line_value == "t")
                            result = true;
                        else if (line_value == "f")
                            result = false;
                        else
                            return fail("invalid boolean");
                        return ParseStatus::complete;
                    case '_':
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        if (!line_value.empty())
                            return fail("invalid null");
                        result = RedisValue{};
                        return ParseStatus::complete;
                    case '$':
                    case '!': {
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        std::int64_t length = 0;
                        if (!number(line_value, length) || length < -1)
                            return fail("invalid bulk length");
                        if (length == -1) {
                            result = RedisValue{};
                            return ParseStatus::complete;
                        }
                        if (static_cast<std::uint64_t>(length) > max_frame_bytes)
                            return fail("bulk frame is too large");
                        const auto bytes = static_cast<std::size_t>(length);
                        if (input.size() - position < bytes + 2)
                            return ParseStatus::need_more;
                        if (input[position + bytes] != '\r' || input[position + bytes + 1] != '\n')
                            return fail("bulk frame is missing CRLF");
                        std::string text(input.substr(position, bytes));
                        position += bytes + 2;
                        result = type == '!' ? RedisValue(RedisError{std::move(text)}) : RedisValue(std::move(text));
                        return ParseStatus::complete;
                    }
                    case '*':
                    case '~':
                    case '>': {
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        std::int64_t count = 0;
                        if (!number(line_value, count) || count < -1)
                            return fail("invalid aggregate length");
                        if (count == -1) {
                            result = RedisValue{};
                            return ParseStatus::complete;
                        }
                        if (static_cast<std::uint64_t>(count) > max_frame_bytes)
                            return fail("aggregate frame is too large");
                        RedisArray values;
                        values.reserve(static_cast<std::size_t>(count));
                        for (std::int64_t i = 0; i < count; ++i) {
                            RedisValue item;
                            const auto status = value(item);
                            if (status != ParseStatus::complete)
                                return status;
                            values.push_back(std::move(item));
                        }
                        result = RedisValue(std::move(values));
                        return ParseStatus::complete;
                    }
                    case '%': {
                        if (line(line_value) != ParseStatus::complete)
                            return ParseStatus::need_more;
                        std::int64_t count = 0;
                        if (!number(line_value, count) || count < -1)
                            return fail("invalid map length");
                        if (count == -1) {
                            result = RedisValue{};
                            return ParseStatus::complete;
                        }
                        RedisMap values;
                        values.reserve(static_cast<std::size_t>(count));
                        for (std::int64_t i = 0; i < count; ++i) {
                            RedisValue key;
                            RedisValue value_item;
                            auto status = value(key);
                            if (status != ParseStatus::complete)
                                return status;
                            status = value(value_item);
                            if (status != ParseStatus::complete)
                                return status;
                            values.emplace_back(std::move(key), std::move(value_item));
                        }
                        result = RedisValue(std::move(values));
                        return ParseStatus::complete;
                    }
                    default:
                        return fail("unknown RESP type");
                }
            }

            ParseStatus fail(const char *message)
            {
                error = message;
                return ParseStatus::error;
            }
        };

    } // namespace

    ::yuan::buffer::ByteBuffer RespEncoder::encode(std::span<const std::string_view> parts)
    {
        std::size_t bytes = 16;
        for (const auto part : parts)
            bytes += part.size() + 32;
        ::yuan::buffer::ByteBuffer result(bytes);
        const auto header = "*" + std::to_string(parts.size()) + "\r\n";
        result.append(std::string_view(header));
        for (const auto part : parts) {
            const auto length = "$" + std::to_string(part.size()) + "\r\n";
            result.append(std::string_view(length));
            result.append(part);
            result.append(std::string_view("\r\n"));
        }
        return result;
    }

    ::yuan::buffer::ByteBuffer RespEncoder::encode(const RedisCommand &command)
    {
        std::vector<std::string_view> parts;
        parts.reserve(command.arguments.size() + 1);
        parts.emplace_back(command.name);
        for (const auto &argument : command.arguments)
            parts.emplace_back(argument);
        return encode(parts);
    }

    RespDecoder::RespDecoder(std::size_t max_frame_bytes) : max_frame_bytes_(max_frame_bytes) {}
    void RespDecoder::append(std::span<const char> bytes)
    {
        input_.append(bytes.data(), bytes.size());
    }
    void RespDecoder::append(std::string_view bytes)
    {
        input_.append(bytes);
    }
    std::size_t RespDecoder::buffered_bytes() const noexcept
    {
        return input_.size() - offset_;
    }
    void RespDecoder::clear() noexcept
    {
        input_.clear();
        offset_ = 0;
    }

    RespDecodeResult RespDecoder::next()
    {
        RespDecodeResult result;
        if (buffered_bytes() == 0)
            return result;
        Parser parser{std::string_view(input_).substr(offset_), max_frame_bytes_};
        const auto status = parser.value(result.value);
        if (status == ParseStatus::need_more)
            return result;
        if (status == ParseStatus::error) {
            result.status = RespDecodeStatus::protocol_error;
            result.error = parser.error;
            clear();
            return result;
        }
        offset_ += parser.position;
        if (offset_ == input_.size())
            clear();
        else if (offset_ > 64 * 1024) {
            input_.erase(0, offset_);
            offset_ = 0;
        }
        result.status = RespDecodeStatus::complete;
        return result;
    }

} // namespace yuan::redis
