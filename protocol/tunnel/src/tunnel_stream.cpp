#include "tunnel_stream.h"

#include <array>
#include <utility>

namespace yuan::net::tunnel
{

    SecureChannelByteStream::SecureChannelByteStream(SecureChannel &channel) noexcept : channel_(channel) {}

    int SecureChannelByteStream::read(void *buffer, std::size_t size, TunnelError *error)
    {
        std::string detail;
        const int n = channel_.read(buffer, size, &detail);
        if (n == 0) {
            ErrorUtils::assign(error, ErrorCode::eof, detail.empty() ? "peer closed" : std::move(detail));
            return 0;
        }
        if (n < 0) {
            ErrorUtils::assign(error, ErrorCode::io_error,
                               detail.empty() ? "secure channel read failed" : std::move(detail));
            return -1;
        }
        return n;
    }

    int SecureChannelByteStream::write(const void *buffer, std::size_t size, TunnelError *error)
    {
        std::string detail;
        const int n = channel_.write(buffer, size, &detail);
        if (n <= 0) {
            ErrorUtils::assign(error, ErrorCode::io_error,
                               detail.empty() ? "secure channel write failed" : std::move(detail));
            return -1;
        }
        return n;
    }

    void SecureChannelByteStream::close() noexcept
    {
        channel_.close();
    }

    BufferedFrameStream::BufferedFrameStream(ByteStream &stream, uint32_t max_payload_size) noexcept
        : stream_(stream), max_payload_size_(max_payload_size)
    {
    }

    bool BufferedFrameStream::read_exact(uint8_t *data, std::size_t size, TunnelError *error)
    {
        while (size > 0) {
            const int n = stream_.read(data, size, error);
            if (n <= 0) {
                return false;
            }
            data += n;
            size -= static_cast<std::size_t>(n);
        }
        return true;
    }

    bool BufferedFrameStream::write_all(const uint8_t *data, std::size_t size, TunnelError *error)
    {
        while (size > 0) {
            const int n = stream_.write(data, size, error);
            if (n <= 0) {
                return false;
            }
            data += n;
            size -= static_cast<std::size_t>(n);
        }
        return true;
    }

    bool BufferedFrameStream::read_frame(Frame &frame, TunnelError *error)
    {
        std::array<uint8_t, kHeaderSize> header{};
        if (!read_exact(header.data(), header.size(), error)) {
            return false;
        }
        const uint32_t payload_size = (static_cast<uint32_t>(header[28]) << 24) |
                                      (static_cast<uint32_t>(header[29]) << 16) |
                                      (static_cast<uint32_t>(header[30]) << 8) | static_cast<uint32_t>(header[31]);
        if (payload_size > max_payload_size_) {
            ErrorUtils::assign(error, ErrorCode::frame_too_large, "frame payload too large");
            return false;
        }
        std::vector<uint8_t> bytes(header.begin(), header.end());
        if (payload_size > 0) {
            bytes.resize(kHeaderSize + payload_size);
            if (!read_exact(bytes.data() + kHeaderSize, payload_size, error)) {
                return false;
            }
        }
        std::string decode_error;
        if (!decode_frame(bytes, frame, &decode_error)) {
            ErrorUtils::assign(error, ErrorCode::frame_malformed, std::move(decode_error));
            return false;
        }
        return true;
    }

    bool BufferedFrameStream::write_frame(const Frame &frame, TunnelError *error)
    {
        const auto encoded = encode_frame(frame);
        if (encoded.empty()) {
            ErrorUtils::assign(error, ErrorCode::frame_too_large, "cannot encode frame");
            return false;
        }
        return write_all(encoded.data(), encoded.size(), error);
    }

    void BufferedFrameStream::close() noexcept
    {
        stream_.close();
    }

    CallbackFrameStream::CallbackFrameStream(Writer writer, std::size_t max_payload_size)
        : writer_(std::move(writer)), decoder_(max_payload_size)
    {
    }

    bool CallbackFrameStream::push_bytes(const uint8_t *data, std::size_t size, TunnelError *error)
    {
        if (closed_) {
            ErrorUtils::assign(error, ErrorCode::eof, "frame stream closed");
            return false;
        }
        std::vector<Frame> decoded;
        std::string decode_error;
        if (!decoder_.append(data, size, decoded, &decode_error)) {
            ErrorUtils::assign(error, ErrorCode::frame_malformed, std::move(decode_error));
            return false;
        }
        for (auto &f : decoded) {
            frames_.push_back(std::move(f));
        }
        return true;
    }

    bool CallbackFrameStream::push_bytes(const std::vector<uint8_t> &data, TunnelError *error)
    {
        return push_bytes(data.data(), data.size(), error);
    }

    void CallbackFrameStream::reset()
    {
        decoder_.reset();
        frames_.clear();
    }

    bool CallbackFrameStream::read_frame(Frame &frame, TunnelError *error)
    {
        if (frames_.empty()) {
            ErrorUtils::assign(error, closed_ ? ErrorCode::eof : ErrorCode::timeout,
                               closed_ ? "frame stream closed" : "no frame available");
            return false;
        }
        frame = std::move(frames_.front());
        frames_.pop_front();
        return true;
    }

    bool CallbackFrameStream::write_frame(const Frame &frame, TunnelError *error)
    {
        if (closed_) {
            ErrorUtils::assign(error, ErrorCode::eof, "frame stream closed");
            return false;
        }
        if (!writer_) {
            ErrorUtils::assign(error, ErrorCode::transport_unavailable, "frame stream writer not set");
            return false;
        }
        const auto encoded = encode_frame(frame);
        if (encoded.empty()) {
            ErrorUtils::assign(error, ErrorCode::frame_too_large, "cannot encode frame");
            return false;
        }
        std::string write_error;
        if (!writer_(encoded, &write_error)) {
            ErrorUtils::assign(error, ErrorCode::io_error,
                               write_error.empty() ? "frame stream write failed" : std::move(write_error));
            return false;
        }
        return true;
    }

    void CallbackFrameStream::close() noexcept
    {
        closed_ = true;
    }

} // namespace yuan::net::tunnel
