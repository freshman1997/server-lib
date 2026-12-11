#ifndef YUAN_NET_TUNNEL_FRAME_H
#define YUAN_NET_TUNNEL_FRAME_H

#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <cstddef>

namespace yuan::net::tunnel {

enum class FrameType : uint8_t {
    hello = 1,
    hello_ok = 2,
    open_stream = 3,
    stream_opened = 4,
    data = 5,
    half_close = 6,
    close_stream = 7,
    ping = 8,
    pong = 9,
    error = 10,
    p2p_signal = 11,
    datagram = 12,
};

struct Frame {
    FrameType type = FrameType::error;
    uint16_t flags = 0;
    std::array<uint8_t, 16> session_id{};
    uint32_t stream_id = 0;
    std::vector<uint8_t> payload;
};

// Fixed network-order header: magic(4), version(1), type(1), flags(2),
// session_id(16), stream_id(4), payload_length(4).
std::vector<uint8_t> encode_frame(const Frame &frame);
bool decode_frame(const std::vector<uint8_t> &bytes, Frame &frame, std::string *error = nullptr);

class FrameDecoder
{
public:
    explicit FrameDecoder(std::size_t max_payload_size = 16u * 1024u * 1024u);

    bool append(const uint8_t *data, std::size_t size, std::vector<Frame> &out_frames,
                std::string *error = nullptr);
    bool append(const std::vector<uint8_t> &data, std::vector<Frame> &out_frames,
                std::string *error = nullptr);
    void reset();
    std::size_t buffered_bytes() const noexcept;

private:
    std::size_t max_payload_size_;
    std::vector<uint8_t> buffer_;
    std::size_t read_offset_ = 0;
};

} // namespace yuan::net::tunnel

#endif
