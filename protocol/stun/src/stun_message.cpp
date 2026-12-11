#include "stun_message.h"
#include "net/socket/inet_address.h"

#include <algorithm>
#include <array>

namespace yuan::net::stun
{
    namespace
    {
        constexpr uint32_t kCookie = 0x2112A442u;
        constexpr uint16_t kBinding = 0x0001;
        constexpr uint16_t kXorMappedAddress = 0x0020;
        constexpr uint16_t kSoftware = 0x8022;
        void error(std::string *out, const char *text)
        {
            if (out)
                *out = text;
        }
        uint16_t type_for(MessageClass c)
        {
            switch (c) {
                case MessageClass::request:
                    return kBinding;
                case MessageClass::indication:
                    return 0x0011;
                case MessageClass::success_response:
                    return 0x0101;
                case MessageClass::error_response:
                    return 0x0111;
            }
            return kBinding;
        }
        MessageClass class_for(uint16_t type)
        {
            switch (type) {
                case 0x0001:
                    return MessageClass::request;
                case 0x0011:
                    return MessageClass::indication;
                case 0x0101:
                    return MessageClass::success_response;
                case 0x0111:
                    return MessageClass::error_response;
                default:
                    return MessageClass::request;
            }
        }
        void put16(uint8_t *p, uint16_t v)
        {
            p[0] = static_cast<uint8_t>(v >> 8);
            p[1] = static_cast<uint8_t>(v);
        }
        void put32(uint8_t *p, uint32_t v)
        {
            p[0] = static_cast<uint8_t>(v >> 24);
            p[1] = static_cast<uint8_t>(v >> 16);
            p[2] = static_cast<uint8_t>(v >> 8);
            p[3] = static_cast<uint8_t>(v);
        }
        uint16_t get16(const uint8_t *p)
        {
            return static_cast<uint16_t>((p[0] << 8) | p[1]);
        }
        void xor_address(uint8_t *address, std::size_t size, const std::array<uint8_t, 12> &transaction_id)
        {
            std::array<uint8_t, 16> mask{};
            put32(mask.data(), kCookie);
            std::copy(transaction_id.begin(), transaction_id.end(), mask.begin() + 4);
            for (std::size_t i = 0; i < size; ++i) {
                address[i] ^= mask[i];
            }
        }
    } // namespace

    std::vector<uint8_t> encode(const Message &message, std::string *out_error)
    {
        std::vector<uint8_t> attributes;
        if (message.xor_mapped_address) {
            std::array<uint8_t, 16> address{};
            const auto size = InetAddress::parse_ip_bytes(message.xor_mapped_address->address, address);
            if (size == 0) {
                error(out_error, "invalid XOR-MAPPED-ADDRESS");
                return {};
            }
            const std::size_t offset = attributes.size();
            attributes.resize(offset + 8 + size, 0);
            put16(attributes.data() + offset, kXorMappedAddress);
            put16(attributes.data() + offset + 2, static_cast<uint16_t>(4 + size));
            attributes[offset + 5] = size == 4 ? 0x01 : 0x02;
            put16(attributes.data() + offset + 6,
                  static_cast<uint16_t>(message.xor_mapped_address->port ^ (kCookie >> 16)));
            xor_address(address.data(), size, message.transaction_id);
            std::copy_n(address.data(), size, attributes.data() + offset + 8);
        }
        if (!message.software.empty()) {
            const std::size_t offset = attributes.size();
            const auto length = static_cast<uint16_t>(message.software.size());
            attributes.resize(offset + 4 + ((length + 3) & ~3u), 0);
            put16(attributes.data() + offset, kSoftware);
            put16(attributes.data() + offset + 2, length);
            std::copy(message.software.begin(), message.software.end(),
                      attributes.begin() + static_cast<std::ptrdiff_t>(offset + 4));
        }
        std::vector<uint8_t> result(20 + attributes.size(), 0);
        put16(result.data(), type_for(message.message_class));
        put16(result.data() + 2, static_cast<uint16_t>(attributes.size()));
        put32(result.data() + 4, kCookie);
        std::copy(message.transaction_id.begin(), message.transaction_id.end(), result.begin() + 8);
        std::copy(attributes.begin(), attributes.end(), result.begin() + 20);
        return result;
    }

    bool decode(const std::vector<uint8_t> &bytes, Message &message, std::string *out_error)
    {
        if (bytes.size() < 20 || (bytes[4] != 0x21 || bytes[5] != 0x12 || bytes[6] != 0xA4 || bytes[7] != 0x42)) {
            error(out_error, "invalid STUN header");
            return false;
        }
        if ((bytes[0] & 0xC0u) != 0) {
            error(out_error, "invalid STUN header leading bits");
            return false;
        }
        const uint16_t length = get16(bytes.data() + 2);
        if (length % 4 != 0 || bytes.size() != 20u + length) {
            error(out_error, "invalid STUN length");
            return false;
        }
        const uint16_t type = get16(bytes.data());
        if (type != 0x0001 && type != 0x0101 && type != 0x0011 && type != 0x0111) {
            error(out_error, "unsupported STUN message type");
            return false;
        }
        message.message_class = class_for(type);
        std::copy(bytes.begin() + 8, bytes.begin() + 20, message.transaction_id.begin());
        message.xor_mapped_address.reset();
        message.software.clear();
        std::size_t offset = 20;
        while (offset < bytes.size()) {
            if (offset + 4 > bytes.size())
                return false;
            const uint16_t attr = get16(bytes.data() + offset);
            const uint16_t attr_len = get16(bytes.data() + offset + 2);
            const std::size_t padded = (attr_len + 3u) & ~3u;
            if (offset + 4 + padded > bytes.size()) {
                error(out_error, "invalid STUN attribute length");
                return false;
            }
            const bool mapped_ipv4 = attr == kXorMappedAddress && attr_len == 8 && bytes[offset + 5] == 0x01;
            const bool mapped_ipv6 = attr == kXorMappedAddress && attr_len == 20 && bytes[offset + 5] == 0x02;
            if (mapped_ipv4 || mapped_ipv6) {
                const uint16_t port = get16(bytes.data() + offset + 6) ^ static_cast<uint16_t>(kCookie >> 16);
                const std::size_t size = attr_len - 4;
                std::array<uint8_t, 16> address{};
                std::copy_n(bytes.data() + offset + 8, size, address.data());
                xor_address(address.data(), size, message.transaction_id);
                const auto text = mapped_ipv4 ? InetAddress::from_ipv4_bytes(address.data()) :
                                                InetAddress::from_ipv6_bytes(address.data());
                if (text.empty())
                    return false;
                message.xor_mapped_address = Endpoint{text, port};
            } else if (attr == kSoftware)
                message.software.assign(reinterpret_cast<const char *>(bytes.data() + offset + 4), attr_len);
            offset += 4 + padded;
        }
        return true;
    }

    Message make_binding_request(const std::array<uint8_t, 12> &transaction_id)
    {
        Message message;
        message.transaction_id = transaction_id;
        message.message_class = MessageClass::request;
        return message;
    }
} // namespace yuan::net::stun
