#include "net/socket/udp_socket.h"
#include "net/socket/socket_ops.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#endif

namespace yuan::net
{
    static constexpr int kInvalidSocket = -1;

    UdpSocket::UdpSocket(const InetAddress &local)
        : local_address_(local)
    {
        fd_ = socket::create_ipv4_udp_socket(false);
    }

    UdpSocket::~UdpSocket()
    {
        close();
    }

    bool UdpSocket::bind()
    {
        if (!valid()) {
            return false;
        }
        if (socket::bind(fd_, local_address_) != 0) {
            return false;
        }
        const InetAddress bound = socket::get_local_address(fd_);
        if (bound.get_port() <= 0) {
            return false;
        }
        local_address_ = bound;
        return true;
    }

    bool UdpSocket::set_nonblocking(bool enabled)
    {
        if (!valid()) {
            return false;
        }
        return socket::set_none_block(fd_, enabled);
    }

    bool UdpSocket::valid() const noexcept
    {
        return fd_ != kInvalidSocket;
    }

    int UdpSocket::native_handle() const noexcept
    {
        return fd_;
    }

    uint16_t UdpSocket::local_port() const noexcept
    {
        return static_cast<uint16_t>(local_address_.get_port());
    }

    InetAddress UdpSocket::local_address() const
    {
        return local_address_;
    }

    int UdpSocket::send_to(const InetAddress &peer, const uint8_t *data, std::size_t size)
    {
        if (!valid() || !data) {
            return -1;
        }
        const auto address = peer.to_ipv4_address();
        return static_cast<int>(::sendto(fd_, reinterpret_cast<const char *>(data), static_cast<int>(size), 0,
                                         reinterpret_cast<const sockaddr *>(&address), sizeof(address)));
    }

    int UdpSocket::receive(UdpDatagram &out, std::size_t max_size)
    {
        if (!valid() || max_size == 0) {
            return -1;
        }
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

    void UdpSocket::close() noexcept
    {
        if (!valid()) {
            return;
        }
        socket::close_fd(fd_);
        fd_ = kInvalidSocket;
    }
} // namespace yuan::net
