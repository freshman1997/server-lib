#include "stun_probe.h"

#include <array>
#include <chrono>
#include <random>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yuan::net::stun {
namespace {
void set_error(std::string *error, const char *text) { if (error) *error = text; }
uint64_t now_ms() { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
}

Probe::~Probe() { stop(); }

bool Probe::start(const ProbeOptions &options, std::string *error) {
    stop(); options_ = options;
    if (options_.server_host.empty()) { set_error(error, "STUN server host is required"); return false; }
#ifdef _WIN32
    socket_ = static_cast<int>(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
#else
    socket_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_ >= 0) fcntl(socket_, F_SETFL, O_NONBLOCK);
#endif
    if (socket_ < 0) { set_error(error, "UDP socket creation failed"); return false; }
    sockaddr_in local{}; local.sin_family = AF_INET; local.sin_addr.s_addr = htonl(INADDR_LOOPBACK); local.sin_port = htons(options_.local_port);
    if (bind(socket_, reinterpret_cast<const sockaddr *>(&local), sizeof(local)) != 0) { stop(); set_error(error, "UDP socket bind failed"); return false; }
#ifdef _WIN32
    u_long mode = 1; ioctlsocket(static_cast<SOCKET>(socket_), FIONBIO, &mode);
#endif
    addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
    addrinfo *result = nullptr;
    if (getaddrinfo(options_.server_host.c_str(), std::to_string(options_.server_port).c_str(), &hints, &result) != 0 || !result) { stop(); set_error(error, "STUN server resolution failed"); return false; }
    std::array<uint8_t, 12> id{}; std::random_device random; for (auto &byte : id) byte = static_cast<uint8_t>(random()); transaction_id_ = id;
    const auto request = encode(make_binding_request(transaction_id_), error);
    const int sent = static_cast<int>(sendto(socket_, reinterpret_cast<const char *>(request.data()), static_cast<int>(request.size()), 0, result->ai_addr, static_cast<int>(result->ai_addrlen)));
    freeaddrinfo(result);
    if (sent != static_cast<int>(request.size())) { stop(); set_error(error, "STUN request send failed"); return false; }
    started_at_ms_ = now_ms(); state_ = ProbeState::checking; return true;
}

ProbeState Probe::poll(uint64_t current_ms, Endpoint *mapped, std::string *error) {
    if (state_ != ProbeState::checking) return state_;
    std::array<uint8_t, 2048> buffer{};
    sockaddr_storage address{};
#ifdef _WIN32
    int length = sizeof(address); const int received = recvfrom(static_cast<SOCKET>(socket_), reinterpret_cast<char *>(buffer.data()), static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr *>(&address), &length);
#else
    socklen_t length = sizeof(address); const int received = static_cast<int>(recvfrom(socket_, buffer.data(), buffer.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&address), &length));
#endif
    if (received > 0) {
        Message message; std::vector<uint8_t> bytes(buffer.begin(), buffer.begin() + received);
        if (decode(bytes, message, error) && message.message_class == MessageClass::success_response && message.transaction_id == transaction_id_ && message.xor_mapped_address) {
            if (mapped) *mapped = *message.xor_mapped_address; state_ = ProbeState::succeeded; return state_;
        }
    }
    if (current_ms >= started_at_ms_ + options_.timeout_ms) { state_ = ProbeState::timed_out; set_error(error, "STUN probe timed out"); }
    return state_;
}

void Probe::stop() {
    if (socket_ >= 0) {
#ifdef _WIN32
        closesocket(static_cast<SOCKET>(socket_));
#else
        close(socket_);
#endif
    }
    socket_ = -1; state_ = ProbeState::idle;
}
}
