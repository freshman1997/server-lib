#include "net/socket/udp_socket.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yuan::net {
namespace {
constexpr int invalid_socket = -1;
}

UdpSocket::UdpSocket(const InetAddress &local) : local_address_(local) {
#ifdef _WIN32
    fd_ = static_cast<int>(::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP));
#else
    fd_ = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#endif
}

UdpSocket::~UdpSocket() { close(); }

bool UdpSocket::bind() {
    if (!valid()) return false;
    auto address = local_address_.to_ipv4_address();
    if (::bind(fd_, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0) return false;
    sockaddr_in bound{};
#ifdef _WIN32
    int length = sizeof(bound);
#else
    socklen_t length = sizeof(bound);
#endif
    if (getsockname(fd_, reinterpret_cast<sockaddr *>(&bound), &length) != 0) return false;
    local_address_ = InetAddress(bound);
    return true;
}

bool UdpSocket::set_nonblocking(bool enabled) {
    if (!valid()) return false;
#ifdef _WIN32
    u_long value = enabled ? 1UL : 0UL;
    return ioctlsocket(static_cast<SOCKET>(fd_), FIONBIO, &value) == 0;
#else
    const int flags = fcntl(fd_, F_GETFL, 0);
    return flags >= 0 && fcntl(fd_, F_SETFL, enabled ? flags | O_NONBLOCK : flags & ~O_NONBLOCK) == 0;
#endif
}

bool UdpSocket::valid() const noexcept { return fd_ != invalid_socket; }
int UdpSocket::native_handle() const noexcept { return fd_; }

uint16_t UdpSocket::local_port() const noexcept {
    return static_cast<uint16_t>(local_address_.get_port());
}

InetAddress UdpSocket::local_address() const { return local_address_; }

int UdpSocket::send_to(const InetAddress &peer, const uint8_t *data, std::size_t size) {
    if (!valid() || !data) return -1;
    const auto address = peer.to_ipv4_address();
    return static_cast<int>(::sendto(fd_, reinterpret_cast<const char *>(data), static_cast<int>(size), 0,
                                     reinterpret_cast<const sockaddr *>(&address), sizeof(address)));
}

int UdpSocket::receive(UdpDatagram &out, std::size_t max_size) {
    if (!valid() || max_size == 0) return -1;
    out.payload.resize(max_size);
    sockaddr_storage peer{};
#ifdef _WIN32
    int peer_size = sizeof(peer);
    const int received = ::recvfrom(static_cast<SOCKET>(fd_), reinterpret_cast<char *>(out.payload.data()),
                                    static_cast<int>(max_size), 0, reinterpret_cast<sockaddr *>(&peer), &peer_size);
#else
    socklen_t peer_size = sizeof(peer);
    const int received = static_cast<int>(::recvfrom(fd_, out.payload.data(), max_size, 0,
                                                      reinterpret_cast<sockaddr *>(&peer), &peer_size));
#endif
    if (received >= 0) {
        out.payload.resize(static_cast<std::size_t>(received));
        out.peer = InetAddress(peer);
    } else {
        out.payload.clear();
    }
    return received;
}

void UdpSocket::close() noexcept {
    if (!valid()) return;
#ifdef _WIN32
    closesocket(static_cast<SOCKET>(fd_));
#else
    ::close(fd_);
#endif
    fd_ = invalid_socket;
}
}
