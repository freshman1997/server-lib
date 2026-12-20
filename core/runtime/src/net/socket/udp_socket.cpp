#include "net/socket/udp_socket.h"
#include "net/socket/socket_ops.h"

namespace yuan::net
{
    static constexpr int kInvalidSocket = -1;

    UdpSocket::UdpSocket(const InetAddress &local) : local_address_(local)
    {
        fd_ = local_address_.is_ipv6() ? socket::create_ipv6_udp_socket(false) : socket::create_ipv4_udp_socket(false);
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
        return socket::set_non_blocking(fd_, enabled);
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
        return socket::send_to(fd_, peer, data, size);
    }

    int UdpSocket::send_to_gso(const InetAddress &peer, const uint8_t *data, std::size_t size, std::size_t segment_size)
    {
        return socket::send_to_gso(fd_, peer, data, size, segment_size);
    }

    int UdpSocket::receive(UdpDatagram &out, std::size_t max_size)
    {
        if (!valid() || max_size == 0) {
            return -1;
        }
        out.payload.resize(max_size);
        const int received = receive(out.payload.data(), max_size, out.peer);
        if (received >= 0) {
            out.payload.resize(static_cast<std::size_t>(received));
        } else {
            out.payload.clear();
        }
        return received;
    }

    int UdpSocket::receive(uint8_t *data, std::size_t size, InetAddress &peer)
    {
        return socket::recv_from(fd_, data, size, &peer);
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
