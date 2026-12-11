#pragma once

#include "stun_message.h"

#include "net/socket/udp_socket.h"

#include <cstdint>
#include <memory>
#include <string>

namespace yuan::net::stun
{

    enum class ProbeState { idle, checking, succeeded, timed_out, failed };

    struct ProbeOptions
    {
        std::string server_host;
        uint16_t server_port = 3478;
        uint32_t timeout_ms = 1000;
        uint16_t local_port = 0;
    };

    class Probe
    {
    public:
        Probe() = default;
        ~Probe();
        bool start(const ProbeOptions &options, std::string *error = nullptr);
        ProbeState poll(uint64_t now_ms, Endpoint *mapped = nullptr, std::string *error = nullptr);
        void stop();
        ProbeState state() const noexcept { return state_; }

    private:
        std::unique_ptr<yuan::net::UdpSocket> socket_;
        uint64_t started_at_ms_ = 0;
        ProbeOptions options_;
        std::array<uint8_t, 12> transaction_id_{};
        ProbeState state_ = ProbeState::idle;
    };

} // namespace yuan::net::stun
