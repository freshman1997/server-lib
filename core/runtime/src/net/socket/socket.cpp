#include "net/socket/socket.h"

#include "base/platform.h"
#include "net/socket/socket_ops.h"

#include <string>
#include <utility>

#ifdef _WIN32
#include <io.h>
#include <winsock2.h>
#include <windows.h>
#else
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace yuan::net
{
    namespace
    {
        bool is_connect_in_progress_error()
        {
            const auto err = platform::GetLastNativeError();
            const auto kind = platform::ClassifyNativeError(err);
            return kind == platform::NativeError::would_block || kind == platform::NativeError::in_progress ||
                   kind == platform::NativeError::already || kind == platform::NativeError::invalid_argument;
        }

        bool is_connect_success_error()
        {
#ifdef _WIN32
            return platform::GetLastNativeError() == WSAEISCONN;
#else
            return platform::GetLastNativeError() == EISCONN;
#endif
        }
    } // namespace

    Socket::Socket(std::string_view ip, int port, bool udp, int fd)
        : fd_(fd)
    {
        const std::string input_ip = ip.empty() ? std::string{} : std::string(ip);
        const std::string real_ip = input_ip.empty() ? std::string{} : InetAddress::normalize_host(input_ip);
        addr_ = InetAddress(real_ip.empty() ? input_ip : real_ip, port);
        if (fd_ < 0) {
            if (addr_.is_ipv6()) {
                fd_ = udp ? socket::create_ipv6_udp_socket(true) : socket::create_ipv6_tcp_socket(true);
            } else {
                fd_ = udp ? socket::create_ipv4_udp_socket(true) : socket::create_ipv4_tcp_socket(true);
            }
        }
    }

    Socket::~Socket()
    {
        close();
    }

    Socket::Socket(Socket &&other) noexcept
        : fd_(std::exchange(other.fd_, -1)),
          addr_(std::move(other.addr_))
    {
    }

    Socket &Socket::operator=(Socket &&other) noexcept
    {
        if (this != &other) {
            close();
            fd_ = std::exchange(other.fd_, -1);
            addr_ = std::move(other.addr_);
        }
        return *this;
    }

    bool Socket::bind() const
    {
        return socket::bind(fd_, addr_) == 0;
    }

    bool Socket::listen() const
    {
        return listen(128);
    }

    bool Socket::listen(const int backlog) const
    {
        return socket::listen(fd_, backlog) == 0;
    }

    int Socket::accept(struct sockaddr_storage &peer_addr) const
    {
        return socket::accept(fd_, peer_addr);
    }

    bool Socket::connect() const
    {
        const int res = socket::connect(fd_, addr_);
        if (res < 0) {
            return is_connect_in_progress_error() || is_connect_success_error();
        }
        return res == 0;
    }

    InetAddress Socket::local_address() const
    {
        return socket::get_local_address(fd_);
    }

    int Socket::last_error() const
    {
        return socket::get_last_error();
    }

    void Socket::set_no_delay(const bool on) const
    {
        socket::set_no_delay(fd_, on);
    }

    bool Socket::set_reuse(const bool on, const bool exclude) const
    {
        return socket::set_reuse(fd_, on, exclude);
    }

    bool Socket::set_reuse_addr(const bool on, const bool exclusive) const
    {
        return socket::set_reuse_addr(fd_, on, exclusive);
    }

    bool Socket::set_reuse_port(const bool on) const
    {
        return socket::set_reuse_port(fd_, on);
    }

    bool Socket::apply_listen_options(const ListenOptions &options) const
    {
        return socket::apply_listen_options(fd_, options);
    }

    void Socket::set_keep_alive(const bool on) const
    {
        socket::set_keep_alive(fd_, on);
    }

    void Socket::set_non_blocking(const bool on) const
    {
        socket::set_non_blocking(fd_, on);
    }

    bool Socket::shutdown_write() const
    {
        return socket::shutdown_write(fd_);
    }

    void Socket::close() noexcept
    {
        if (fd_ >= 0) {
            socket::close_fd(fd_);
            fd_ = -1;
        }
    }
} // namespace yuan::net
