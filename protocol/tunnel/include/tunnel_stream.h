#ifndef YUAN_NET_TUNNEL_STREAM_H
#define YUAN_NET_TUNNEL_STREAM_H

#include "secure_channel.h"
#include "tunnel_error.h"
#include "tunnel_frame.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

namespace yuan::net::tunnel {

class ByteStream {
public:
    virtual ~ByteStream() = default;
    virtual int read(void *buffer, std::size_t size, TunnelError *error = nullptr) = 0;
    virtual int write(const void *buffer, std::size_t size, TunnelError *error = nullptr) = 0;
    virtual bool shutdown_write(TunnelError *error = nullptr) {
        (void)error;
        return true;
    }
    virtual void close() noexcept = 0;
};

class FrameStream {
public:
    virtual ~FrameStream() = default;
    virtual bool read_frame(Frame &frame, TunnelError *error = nullptr) = 0;
    virtual bool write_frame(const Frame &frame, TunnelError *error = nullptr) = 0;
    virtual void close() noexcept = 0;
};

class SecureChannelByteStream final : public ByteStream {
public:
    explicit SecureChannelByteStream(SecureChannel &channel) noexcept;

    int read(void *buffer, std::size_t size, TunnelError *error = nullptr) override;
    int write(const void *buffer, std::size_t size, TunnelError *error = nullptr) override;
    void close() noexcept override;

private:
    SecureChannel &channel_;
};

class BufferedFrameStream final : public FrameStream {
public:
    explicit BufferedFrameStream(ByteStream &stream,
                                 uint32_t max_payload_size = 16u * 1024u * 1024u) noexcept;

    bool read_frame(Frame &frame, TunnelError *error = nullptr) override;
    bool write_frame(const Frame &frame, TunnelError *error = nullptr) override;
    void close() noexcept override;

private:
    static constexpr std::size_t kHeaderSize = 32;

    bool read_exact(uint8_t *data, std::size_t size, TunnelError *error);
    bool write_all(const uint8_t *data, std::size_t size, TunnelError *error);

    ByteStream &stream_;
    uint32_t max_payload_size_;
};

class CallbackFrameStream final : public FrameStream {
public:
    using Writer = std::function<bool(const std::vector<uint8_t> &, std::string *)>;

    explicit CallbackFrameStream(Writer writer,
                                 std::size_t max_payload_size = 16u * 1024u * 1024u);

    bool push_bytes(const uint8_t *data, std::size_t size, TunnelError *error = nullptr);
    bool push_bytes(const std::vector<uint8_t> &data, TunnelError *error = nullptr);
    bool has_frame() const noexcept { return !frames_.empty(); }
    std::size_t buffered_bytes() const noexcept { return decoder_.buffered_bytes(); }
    void reset();

    bool read_frame(Frame &frame, TunnelError *error = nullptr) override;
    bool write_frame(const Frame &frame, TunnelError *error = nullptr) override;
    void close() noexcept override;

private:
    Writer writer_;
    FrameDecoder decoder_;
    std::deque<Frame> frames_;
    bool closed_ = false;
};

} // namespace yuan::net::tunnel

#endif
