#include "stun_probe.h"

#include <array>
#include <chrono>
#include <random>

namespace yuan::net::stun
{
    namespace
    {

        void set_error(std::string *error, const char *text)
        {
            if (error) {
                *error = text;
            }
        }

        uint64_t now_ms()
        {
            return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count());
        }

    } // namespace

    Probe::~Probe()
    {
        stop();
    }

    bool Probe::start(const ProbeOptions &options, std::string *error)
    {
        stop();
        options_ = options;
        if (options_.server_host.empty()) {
            set_error(error, "STUN server host is required");
            return false;
        }

        const auto endpoints = yuan::net::InetAddress::resolve_all(options_.server_host, options_.server_port);
        if (endpoints.empty()) {
            set_error(error, "STUN server resolution failed");
            return false;
        }

        std::array<uint8_t, 12> id{};
        std::random_device random;
        for (auto &byte : id) {
            byte = static_cast<uint8_t>(random());
        }
        transaction_id_ = id;

        const auto request = encode(make_binding_request(transaction_id_), error);
        for (const auto &endpoint : endpoints) {
            const yuan::net::InetAddress local(endpoint.is_ipv6() ? "::" : "0.0.0.0", options_.local_port);
            auto candidate = std::make_unique<yuan::net::UdpSocket>(local);
            if (!candidate->bind() || !candidate->set_nonblocking()) {
                continue;
            }
            const int sent = candidate->send_to(endpoint, request.data(), request.size());
            if (sent == static_cast<int>(request.size())) {
                socket_ = std::move(candidate);
                started_at_ms_ = now_ms();
                state_ = ProbeState::checking;
                return true;
            }
        }

        stop();
        set_error(error, "STUN request send failed");
        return false;
    }

    ProbeState Probe::poll(uint64_t current_ms, Endpoint *mapped, std::string *error)
    {
        if (state_ != ProbeState::checking || !socket_) {
            return state_;
        }

        yuan::net::UdpDatagram datagram;
        const int received = socket_->receive(datagram, 2048);
        if (received > 0) {
            Message message;
            if (decode(datagram.payload, message, error) && message.message_class == MessageClass::success_response &&
                message.transaction_id == transaction_id_ && message.xor_mapped_address) {
                if (mapped) {
                    *mapped = *message.xor_mapped_address;
                }
                state_ = ProbeState::succeeded;
                return state_;
            }
        }

        if (current_ms >= started_at_ms_ + options_.timeout_ms) {
            state_ = ProbeState::timed_out;
            set_error(error, "STUN probe timed out");
        }
        return state_;
    }

    void Probe::stop()
    {
        socket_.reset();
        state_ = ProbeState::idle;
    }

} // namespace yuan::net::stun
