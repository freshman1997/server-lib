#include "tunnel_frame.h"

#include <algorithm>
#include <array>
#include <limits>

namespace yuan::net::tunnel
{
    namespace
    {
        constexpr std::array<uint8_t, 4> kMagic{'Y', 'T', 'N', 'L'};
        constexpr uint8_t kVersion = 1;
        constexpr std::size_t kHeaderSize = 32;
        constexpr uint32_t kMaxPayloadSize = 16u * 1024u * 1024u;

        void put_u16(uint8_t *out, uint16_t value)
        {
            out[0] = static_cast<uint8_t>(value >> 8);
            out[1] = static_cast<uint8_t>(value);
        }

        void put_u32(uint8_t *out, uint32_t value)
        {
            out[0] = static_cast<uint8_t>(value >> 24);
            out[1] = static_cast<uint8_t>(value >> 16);
            out[2] = static_cast<uint8_t>(value >> 8);
            out[3] = static_cast<uint8_t>(value);
        }

        uint16_t get_u16(const uint8_t *in)
        {
            return static_cast<uint16_t>((static_cast<uint16_t>(in[0]) << 8) | in[1]);
        }

        uint32_t get_u32(const uint8_t *in)
        {
            return (static_cast<uint32_t>(in[0]) << 24) | (static_cast<uint32_t>(in[1]) << 16) |
                   (static_cast<uint32_t>(in[2]) << 8) | static_cast<uint32_t>(in[3]);
        }

        void set_error(std::string *error, const char *message)
        {
            if (error) {
                *error = message;
            }
        }
    } // namespace

    std::vector<uint8_t> encode_frame(const Frame &frame)
    {
        if (frame.payload.size() > kMaxPayloadSize) {
            return {};
        }

        std::vector<uint8_t> bytes(kHeaderSize + frame.payload.size());
        std::copy(kMagic.begin(), kMagic.end(), bytes.begin());
        bytes[4] = kVersion;
        bytes[5] = static_cast<uint8_t>(frame.type);
        put_u16(bytes.data() + 6, frame.flags);
        std::copy(frame.session_id.begin(), frame.session_id.end(), bytes.begin() + 8);
        put_u32(bytes.data() + 24, frame.stream_id);
        put_u32(bytes.data() + 28, static_cast<uint32_t>(frame.payload.size()));
        std::copy(frame.payload.begin(), frame.payload.end(), bytes.begin() + kHeaderSize);
        return bytes;
    }

    bool decode_frame(const std::vector<uint8_t> &bytes, Frame &frame, std::string *error)
    {
        if (bytes.size() < kHeaderSize) {
            set_error(error, "tunnel frame is shorter than its header");
            return false;
        }
        if (!std::equal(kMagic.begin(), kMagic.end(), bytes.begin()) || bytes[4] != kVersion) {
            set_error(error, "unsupported tunnel frame header");
            return false;
        }

        const uint32_t payload_size = get_u32(bytes.data() + 28);
        if (payload_size > kMaxPayloadSize || bytes.size() != kHeaderSize + payload_size) {
            set_error(error, "invalid tunnel frame payload length");
            return false;
        }

        frame.type = static_cast<FrameType>(bytes[5]);
        frame.flags = get_u16(bytes.data() + 6);
        std::copy(bytes.begin() + 8, bytes.begin() + 24, frame.session_id.begin());
        frame.stream_id = get_u32(bytes.data() + 24);
        frame.payload.assign(bytes.begin() + kHeaderSize, bytes.end());
        return true;
    }

    FrameDecoder::FrameDecoder(std::size_t max_payload_size) : max_payload_size_(max_payload_size) {}

    bool FrameDecoder::append(const uint8_t *data, std::size_t size, std::vector<Frame> &out_frames, std::string *error)
    {
        if (size == 0) {
            return true;
        }
        if (!data) {
            set_error(error, "invalid tunnel decoder input");
            return false;
        }
        if (read_offset_ > 0 && read_offset_ == buffer_.size()) {
            buffer_.clear();
            read_offset_ = 0;
        }
        if (size > std::numeric_limits<std::size_t>::max() - buffer_.size()) {
            if (read_offset_ > 0) {
                buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(read_offset_));
                read_offset_ = 0;
            }
            if (size > std::numeric_limits<std::size_t>::max() - buffer_.size()) {
                set_error(error, "invalid tunnel decoder input");
                return false;
            }
        }
        buffer_.insert(buffer_.end(), data, data + size);

        while (buffer_.size() - read_offset_ >= kHeaderSize) {
            const uint8_t *cur = buffer_.data() + read_offset_;
            if (!std::equal(kMagic.begin(), kMagic.end(), cur) || cur[4] != kVersion) {
                set_error(error, "invalid tunnel decoder header");
                reset();
                return false;
            }
            const uint32_t payload_size = get_u32(cur + 28);
            if (payload_size > max_payload_size_ || payload_size > kMaxPayloadSize) {
                set_error(error, "tunnel decoder payload limit exceeded");
                reset();
                return false;
            }
            const std::size_t frame_size = kHeaderSize + static_cast<std::size_t>(payload_size);
            if (buffer_.size() - read_offset_ < frame_size) {
                break;
            }
            Frame frame;
            frame.type = static_cast<FrameType>(cur[5]);
            frame.flags = get_u16(cur + 6);
            std::copy(cur + 8, cur + 24, frame.session_id.begin());
            frame.stream_id = get_u32(cur + 24);
            frame.payload.assign(cur + kHeaderSize, cur + frame_size);
            out_frames.push_back(std::move(frame));
            read_offset_ += frame_size;
        }

        if (read_offset_ == buffer_.size()) {
            buffer_.clear();
            read_offset_ = 0;
        } else if (read_offset_ >= 64u * 1024u && read_offset_ * 2 >= buffer_.size()) {
            buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(read_offset_));
            read_offset_ = 0;
        }
        return true;
    }

    bool FrameDecoder::append(const std::vector<uint8_t> &data, std::vector<Frame> &out_frames, std::string *error)
    {
        return append(data.data(), data.size(), out_frames, error);
    }

    void FrameDecoder::reset()
    {
        buffer_.clear();
        read_offset_ = 0;
    }

    std::size_t FrameDecoder::buffered_bytes() const noexcept
    {
        return buffer_.size() - read_offset_;
    }
} // namespace yuan::net::tunnel
