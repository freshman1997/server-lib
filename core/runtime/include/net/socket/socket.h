#ifndef __YUAN_NET_SOCKET_H__
#define __YUAN_NET_SOCKET_H__

#include "net/socket/inet_address.h"
#include "net/socket/listen_options.h"

#include <string_view>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#endif

namespace yuan::net
{
    class Socket
    {
    public:
        Socket() noexcept = default;
        explicit Socket(std::string_view ip, int port, bool udp = false, int fd = -1);
        ~Socket();

        Socket(const Socket &) = delete;
        Socket &operator=(const Socket &) = delete;

        Socket(Socket &&other) noexcept;
        Socket &operator=(Socket &&other) noexcept;

        bool bind() const;
        bool listen() const;
        bool listen(int backlog) const;
        int accept(struct sockaddr_storage &peer_addr) const;
        bool connect() const;

        int last_error() const;

        void set_no_delay(bool on) const;
        bool set_reuse(bool on, bool exclude = false) const;
        bool set_reuse_addr(bool on, bool exclusive = false) const;
        bool set_reuse_port(bool on) const;
        bool apply_listen_options(const ListenOptions &options) const;
        void set_keep_alive(bool on) const;
        void set_non_blocking(bool on) const;
        bool shutdown_write() const;

        void close() noexcept;

        int fd() const noexcept
        {
            return fd_;
        }

        bool valid() const noexcept
        {
            return fd_ >= 0;
        }

        explicit operator bool() const noexcept
        {
            return valid();
        }

        const InetAddress &address() const noexcept
        {
            return addr_;
        }

        InetAddress local_address() const;

    private:
        int fd_ = -1;
        InetAddress addr_{};
    };
} // namespace yuan::net

#endif
