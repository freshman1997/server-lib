#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <optional>
#include <vector>

namespace yuan::net::stun {

enum class MessageClass { request, indication, success_response, error_response };
enum class Method { binding };

struct Endpoint {
    std::string address;
    uint16_t port = 0;
};

struct Message {
    Method method = Method::binding;
    MessageClass message_class = MessageClass::request;
    std::array<uint8_t, 12> transaction_id{};
    std::optional<Endpoint> xor_mapped_address;
    std::string software;
};

std::vector<uint8_t> encode(const Message &message, std::string *error = nullptr);
bool decode(const std::vector<uint8_t> &bytes, Message &message, std::string *error = nullptr);
Message make_binding_request(const std::array<uint8_t, 12> &transaction_id);

} // namespace yuan::net::stun
