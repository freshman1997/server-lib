#ifdef _WIN32
#include <winsock2.h>
#include <mswsock.h>
#include <WS2tcpip.h>
#include <windows.h>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#ifndef UDP_SEND_MSG_SIZE
#define UDP_SEND_MSG_SIZE 2
#endif
#else
#include <netdb.h>
#include <netinet/tcp.h>
#include <netinet/udp.h>
#include <unistd.h>
#include <sys/socket.h>
#include <poll.h>
#include <fcntl.h>
#include <cstring>
#endif

#include "net/socket/socket_ops.h"
#include "base/platform.h"

namespace yuan::net::socket
{
#ifdef _WIN32
    namespace
    {
        bool ensure_winsock_initialized();

        struct WinsockAutoRuntime
        {
            WinsockAutoRuntime() : initialized_(ensure_winsock_initialized()) {}

            ~WinsockAutoRuntime()
            {
                if (initialized_) {
                    WSACleanup();
                }
            }

            bool initialized_ = false;
        };

        bool ensure_winsock_initialized()
        {
            static std::once_flag init_once;
            static bool initialized = false;
            std::call_once(init_once, []() {
                WSADATA wsa{};
                initialized = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
            });
            return initialized;
        }

        const WinsockAutoRuntime g_winsock_auto_runtime{};
    } // namespace
#endif

    bool initialize(std::string *error)
    {
#ifdef _WIN32
        if (!ensure_winsock_initialized()) {
            if (error) {
                *error = "WSAStartup failed";
            }
            return false;
        }
#else
        (void)error;
#endif
        return true;
    }

    void shutdown() noexcept
    {
        // Winsock lifetime is managed by WinsockAutoRuntime.
    }

    int create_ipv4_socket(int flag, int protocol)
    {
#ifdef _WIN32
        if (!ensure_winsock_initialized()) {
            return -1;
        }
#endif
        return ::socket(AF_INET, flag, protocol);
    }

    int create_ipv4_tcp_socket(bool noneBlock)
    {
        int fd = create_ipv4_socket(SOCK_STREAM, IPPROTO_TCP);
#ifdef SO_NOSIGPIPE
        if (fd >= 0) {
            int on = 1;
            ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
        }
#endif
        if (fd >= 0 && noneBlock) {
            set_non_blocking(fd, true);
        }
        return fd;
    }

    int create_ipv4_overlapped_tcp_socket(bool noneBlock)
    {
#ifdef _WIN32
        if (!ensure_winsock_initialized()) {
            return -1;
        }
        int fd = static_cast<int>(::WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED));
#else
        int fd = create_ipv4_socket(SOCK_STREAM, IPPROTO_TCP);
#endif
        if (fd >= 0 && noneBlock) {
            set_non_blocking(fd, true);
        }
        return fd;
    }

    int create_ipv4_udp_socket(bool noneBlock)
    {
        int fd = create_ipv4_socket(SOCK_DGRAM, IPPROTO_UDP);
        if (fd >= 0 && noneBlock) {
            set_non_blocking(fd, true);
        }
        return fd;
    }

    int create_ipv6_tcp_socket(bool noneBlock)
    {
#ifdef _WIN32
        if (!ensure_winsock_initialized()) {
            return -1;
        }
#endif
        int fd = ::socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
        if (fd >= 0) {
#ifdef SO_NOSIGPIPE
            int on = 1;
            ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
            set_ipv6_only(fd, false);
            if (noneBlock) {
                set_non_blocking(fd, true);
            }
        }
        return fd;
    }

    int create_ipv6_overlapped_tcp_socket(bool noneBlock)
    {
#ifdef _WIN32
        if (!ensure_winsock_initialized()) {
            return -1;
        }
        int fd = static_cast<int>(::WSASocketW(AF_INET6, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED));
#else
        int fd = ::socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
#endif
        if (fd >= 0) {
            set_ipv6_only(fd, false);
            if (noneBlock) {
                set_non_blocking(fd, true);
            }
        }
        return fd;
    }

    int create_ipv6_udp_socket(bool noneBlock)
    {
#ifdef _WIN32
        if (!ensure_winsock_initialized()) {
            return -1;
        }
#endif
        int fd = ::socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
        if (fd >= 0) {
            set_ipv6_only(fd, false);
            if (noneBlock) {
                set_non_blocking(fd, true);
            }
        }
        return fd;
    }

    void close_fd(int fd)
    {
#ifndef _WIN32
        ::close(fd);
#else
        ::closesocket(fd);
#endif
    }

    int bind(int fd, const InetAddress &addr)
    {
        sockaddr_storage saddr = addr.to_sockaddr();
        socklen_t len = addr.is_ipv6() ? sizeof(::sockaddr_in6) : sizeof(::sockaddr_in);
        return ::bind(fd, reinterpret_cast<const sockaddr *>(&saddr), len);
    }

    int listen(int fd, int backlog)
    {
        return ::listen(fd, backlog);
    }

    int accept(int fd, sockaddr_storage &peer_addr)
    {
        socklen_t ssz = static_cast<socklen_t>(sizeof(peer_addr));
        ::memset(&peer_addr, 0, sizeof(peer_addr));
        return ::accept(fd, reinterpret_cast<sockaddr *>(&peer_addr), &ssz);
    }

    int connect(int fd, const InetAddress &addr)
    {
        sockaddr_storage saddr = addr.to_sockaddr();
        socklen_t len = addr.is_ipv6() ? sizeof(::sockaddr_in6) : sizeof(::sockaddr_in);
        return ::connect(fd, reinterpret_cast<const sockaddr *>(&saddr), len);
    }

    InetAddress get_local_address(int fd)
    {
        sockaddr_storage addr_storage{};
        socklen_t len = static_cast<socklen_t>(sizeof(addr_storage));
        if (::getsockname(fd, reinterpret_cast<sockaddr *>(&addr_storage), &len) != 0) {
            return InetAddress();
        }
        return InetAddress(addr_storage);
    }

    int get_last_error()
    {
        return yuan::platform::GetLastNativeError();
    }

    bool set_reuse(int fd, bool on, bool exclude)
    {
        return set_reuse_addr(fd, on, exclude);
    }

    bool set_reuse_addr(int fd, bool on, bool exclusive)
    {
#ifndef _WIN32
        (void)exclusive;
        int optval = on ? 1 : 0;
        return ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &optval, static_cast<socklen_t>(sizeof optval)) == 0;
#else
        u_long optval = on ? 1 : 0;
        if (!exclusive) {
            return ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<char *>(&optval), sizeof(optval)) == 0;
        } else {
            return ::setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<char *>(&optval),
                                sizeof(optval)) == 0;
        }

#endif
    }

    bool set_reuse_port(int fd, bool on)
    {
#ifndef _WIN32
#ifdef SO_REUSEPORT
        int optval = on ? 1 : 0;
        return ::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &optval, static_cast<socklen_t>(sizeof optval)) == 0;
#else
        return !on;
#endif
#else
        (void)fd;
        return !on;
#endif
    }

    bool apply_listen_options(int fd, const ListenOptions &options)
    {
        if (options.reuse_addr && !set_reuse_addr(fd, true, options.exclusive_addr)) {
            return false;
        }
        if (options.reuse_port && !set_reuse_port(fd, true)) {
            return false;
        }
        if (options.non_block) {
            set_non_blocking(fd, true);
        }
        return true;
    }

    void set_no_delay(int fd, bool on)
    {
#ifndef _WIN32
        int optval = on ? 1 : 0;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &optval, static_cast<socklen_t>(sizeof optval));
#else
        u_long optval = on ? 1 : 0;
        ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (char *)&optval, sizeof(optval));
#endif
    }

    void set_keep_alive(int fd, bool on)
    {
#ifndef _WIN32
        int optval = on ? 1 : 0;
        ::setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &optval, static_cast<socklen_t>(sizeof optval));
#else
        u_long optval = on ? 1 : 0;
        ::setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, (char *)&optval, sizeof(optval));
#endif
    }

    bool set_non_blocking(int fd, bool on)
    {
#ifndef _WIN32
        const int flags = fcntl(fd, F_GETFL);
        return flags >= 0 && fcntl(fd, F_SETFL, on ? flags | O_NONBLOCK : flags & ~O_NONBLOCK) == 0;
#else
        u_long mode = on ? 1 : 0;
        return ioctlsocket(fd, FIONBIO, &mode) == 0;
#endif
    }

    void set_ipv6_only(int fd, bool on)
    {
        int optval = on ? 1 : 0;
#ifdef _WIN32
        ::setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char *>(&optval),
                     static_cast<int>(sizeof(optval)));
#else
        ::setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &optval, static_cast<socklen_t>(sizeof(optval)));
#endif
    }

    bool shutdown_read(int fd)
    {
        if (fd < 0) {
            return false;
        }
#ifdef _WIN32
        return ::shutdown(fd, SD_RECEIVE) == 0;
#else
        return ::shutdown(fd, SHUT_RD) == 0;
#endif
    }

    bool shutdown_write(int fd)
    {
        if (fd < 0) {
            return false;
        }
#ifdef _WIN32
        return ::shutdown(fd, SD_SEND) == 0;
#else
        return ::shutdown(fd, SHUT_WR) == 0;
#endif
    }

    bool set_recv_timeout(int fd, uint32_t timeout_ms)
    {
        if (fd < 0) {
            return false;
        }
#ifdef _WIN32
        DWORD tv = timeout_ms;
        return ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv)) == 0;
#else
        timeval tv{};
        tv.tv_sec = static_cast<long>(timeout_ms / 1000);
        tv.tv_usec = static_cast<long>((timeout_ms % 1000) * 1000);
        return ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0;
#endif
    }

    bool set_broadcast(int fd, bool on)
    {
        if (fd < 0) {
            return false;
        }
        int optval = on ? 1 : 0;
#ifdef _WIN32
        return ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&optval), sizeof(optval)) == 0;
#else
        return ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &optval, sizeof(optval)) == 0;
#endif
    }

    bool set_recv_buffer_size(int fd, int bytes)
    {
        if (fd < 0 || bytes <= 0) {
            return false;
        }
#ifdef _WIN32
        return ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char *>(&bytes), sizeof(bytes)) == 0;
#else
        return ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes)) == 0;
#endif
    }

    bool set_send_buffer_size(int fd, int bytes)
    {
        if (fd < 0 || bytes <= 0) {
            return false;
        }
#ifdef _WIN32
        return ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char *>(&bytes), sizeof(bytes)) == 0;
#else
        return ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes)) == 0;
#endif
    }

    bool disable_udp_connreset(int fd)
    {
        if (fd < 0) {
            return false;
        }
#ifdef _WIN32
        BOOL new_behavior = FALSE;
        DWORD bytes_returned = 0;
        return ::WSAIoctl(static_cast<SOCKET>(fd), SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior), nullptr, 0,
                          &bytes_returned, nullptr, nullptr) == 0;
#else
        return true;
#endif
    }

    int get_socket_error(int fd)
    {
        if (fd < 0) {
            return -1;
        }
        int so_err = 0;
#ifdef _WIN32
        int optlen = sizeof(so_err);
        if (::getsockopt(static_cast<SOCKET>(fd), SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&so_err), &optlen) !=
            0) {
            return get_last_error();
        }
#else
        socklen_t optlen = sizeof(so_err);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &optlen) != 0) {
            return get_last_error();
        }
#endif
        return so_err;
    }

    int connect_tcp(const std::string &host, uint16_t port, std::string *error)
    {
        if (!initialize(error)) {
            return -1;
        }

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;

        addrinfo *result = nullptr;
        const std::string port_str = std::to_string(port);
        if (::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &result) != 0 || !result) {
            if (error) {
                *error = "getaddrinfo failed";
            }
            return -1;
        }

        int out = -1;
        for (addrinfo *it = result; it != nullptr; it = it->ai_next) {
            const int fd = static_cast<int>(::socket(it->ai_family, it->ai_socktype, it->ai_protocol));
            if (fd < 0) {
                continue;
            }
            if (::connect(fd, it->ai_addr, static_cast<int>(it->ai_addrlen)) == 0) {
                out = fd;
                break;
            }
            close_fd(fd);
        }

        ::freeaddrinfo(result);
        if (out < 0 && error) {
            *error = "connect failed";
        }
        return out;
    }

    int connect_tcp_nonblocking(const std::string &host, uint16_t port, uint32_t timeout_ms, std::string *error)
    {
        if (!initialize(error)) {
            return -1;
        }

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;

        addrinfo *result = nullptr;
        const std::string port_str = std::to_string(port);
        if (::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &result) != 0 || !result) {
            if (error) {
                *error = "getaddrinfo failed";
            }
            return -1;
        }

        int out = -1;
        for (addrinfo *it = result; it != nullptr; it = it->ai_next) {
            const int fd = static_cast<int>(::socket(it->ai_family, it->ai_socktype, it->ai_protocol));
            if (fd < 0) {
                continue;
            }
            set_non_blocking(fd, true);
            const int rc = ::connect(fd, it->ai_addr, static_cast<int>(it->ai_addrlen));
            if (rc == 0) {
                out = fd;
                break;
            }
#ifdef _WIN32
            const int err = ::WSAGetLastError();
            const bool in_progress = (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS);
#else
            const int err = errno;
            const bool in_progress = (err == EINPROGRESS || err == EWOULDBLOCK);
#endif
            if (in_progress) {
#ifdef _WIN32
                WSAPOLLFD pfd{};
                pfd.fd = static_cast<SOCKET>(fd);
                pfd.events = POLLWRNORM;
                const int pr = ::WSAPoll(&pfd, 1, static_cast<INT>(timeout_ms));
#else
                pollfd pfd{};
                pfd.fd = fd;
                pfd.events = POLLOUT;
                const int pr = ::poll(&pfd, 1, static_cast<int>(timeout_ms));
#endif
                if (pr > 0) {
                    int so_err = 0;
#ifdef _WIN32
                    int optlen = sizeof(so_err);
                    const int gr = ::getsockopt(static_cast<SOCKET>(fd), SOL_SOCKET, SO_ERROR,
                                                reinterpret_cast<char *>(&so_err), &optlen);
#else
                    socklen_t optlen = sizeof(so_err);
                    const int gr = ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_err, &optlen);
#endif
                    if (gr == 0 && so_err == 0) {
                        out = fd;
                        break;
                    }
                }
            }
            close_fd(fd);
        }

        ::freeaddrinfo(result);
        if (out < 0 && error) {
            *error = "connect failed";
        }
        return out;
    }

    int listen_tcp(const std::string &host, uint16_t port, std::string *error)
    {
        if (!initialize(error)) {
            return -1;
        }

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_PASSIVE;

        addrinfo *result = nullptr;
        const char *node = host.empty() ? nullptr : host.c_str();
        const std::string port_str = std::to_string(port);
        if (::getaddrinfo(node, port_str.c_str(), &hints, &result) != 0 || !result) {
            if (error) {
                *error = "getaddrinfo failed";
            }
            return -1;
        }

        int out = -1;
        for (addrinfo *it = result; it != nullptr; it = it->ai_next) {
            const int fd = static_cast<int>(::socket(it->ai_family, it->ai_socktype, it->ai_protocol));
            if (fd < 0) {
                continue;
            }
            set_reuse_addr(fd, true, false);
            if (::bind(fd, it->ai_addr, static_cast<int>(it->ai_addrlen)) == 0 && ::listen(fd, 32) == 0) {
                out = fd;
                break;
            }
            close_fd(fd);
        }

        ::freeaddrinfo(result);
        if (out < 0 && error) {
            *error = "listen failed";
        }
        return out;
    }

    int accept_tcp(int fd)
    {
        if (fd < 0) {
            return -1;
        }
        sockaddr_storage peer_addr{};
        return accept(fd, peer_addr);
    }

    uint16_t get_local_port(int fd)
    {
        if (fd < 0) {
            return 0;
        }
        const int port = get_local_address(fd).get_port();
        return port > 0 ? static_cast<uint16_t>(port) : 0;
    }

    int recv_some(int fd, uint8_t *data, std::size_t size)
    {
        if (fd < 0 || !data || size == 0) {
            return -1;
        }
#ifdef _WIN32
        return ::recv(fd, reinterpret_cast<char *>(data), static_cast<int>(size), 0);
#else
        return static_cast<int>(::recv(fd, data, size, 0));
#endif
    }

    int send_some(int fd, const uint8_t *data, std::size_t size)
    {
        if (fd < 0 || !data || size == 0) {
            return -1;
        }
#ifdef _WIN32
        return ::send(fd, reinterpret_cast<const char *>(data), static_cast<int>(size), 0);
#elif defined(MSG_NOSIGNAL)
        return static_cast<int>(::send(fd, data, size, MSG_NOSIGNAL));
#else
        return static_cast<int>(::send(fd, data, size, 0));
#endif
    }

    int send_to(int fd, const InetAddress &peer, const uint8_t *data, std::size_t size)
    {
        if (fd < 0 || !data || size == 0) {
            return -1;
        }
        const sockaddr_storage saddr = peer.to_sockaddr();
        const int len =
            peer.is_ipv6() ? static_cast<int>(sizeof(::sockaddr_in6)) : static_cast<int>(sizeof(::sockaddr_in));
#ifdef _WIN32
        return ::sendto(static_cast<SOCKET>(fd), reinterpret_cast<const char *>(data), static_cast<int>(size), 0,
                        reinterpret_cast<const sockaddr *>(&saddr), len);
#else
        return static_cast<int>(
            ::sendto(fd, data, size, 0, reinterpret_cast<const sockaddr *>(&saddr), static_cast<socklen_t>(len)));
#endif
    }

    int send_to_gso(int fd, const InetAddress &peer, const uint8_t *data, std::size_t size, std::size_t segment_size)
    {
        if (fd < 0 || !data || size == 0) {
            return -1;
        }
        if (segment_size == 0 || segment_size >= size) {
            return send_to(fd, peer, data, size);
        }
#ifdef _WIN32
        static std::once_flag wsa_sendmsg_once;
        static LPFN_WSASENDMSG wsa_sendmsg_fn = nullptr;
        std::call_once(wsa_sendmsg_once, [fd]() {
            GUID guid = WSAID_WSASENDMSG;
            DWORD bytes = 0;
            ::WSAIoctl(static_cast<SOCKET>(fd), SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid),
                       &wsa_sendmsg_fn, sizeof(wsa_sendmsg_fn), &bytes, nullptr, nullptr);
        });
        if (!wsa_sendmsg_fn) {
            ::WSASetLastError(WSAEOPNOTSUPP);
            return -1;
        }
        sockaddr_storage saddr = peer.to_sockaddr();
        const int len =
            peer.is_ipv6() ? static_cast<int>(sizeof(::sockaddr_in6)) : static_cast<int>(sizeof(::sockaddr_in));
        WSABUF wsa_buf{};
        wsa_buf.len = static_cast<ULONG>(size);
        wsa_buf.buf = const_cast<CHAR *>(reinterpret_cast<const CHAR *>(data));
        alignas(WSACMSGHDR) char cmsg_buf[WSA_CMSG_SPACE(sizeof(DWORD))] = {};
        WSAMSG msg{};
        msg.name = reinterpret_cast<LPSOCKADDR>(&saddr);
        msg.namelen = len;
        msg.lpBuffers = &wsa_buf;
        msg.dwBufferCount = 1;
        msg.Control.buf = cmsg_buf;
        msg.Control.len = static_cast<ULONG>(sizeof(cmsg_buf));
        WSACMSGHDR *cmsg = WSA_CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = IPPROTO_UDP;
        cmsg->cmsg_type = UDP_SEND_MSG_SIZE;
        cmsg->cmsg_len = WSA_CMSG_LEN(sizeof(DWORD));
        const DWORD seg = static_cast<DWORD>(segment_size);
        std::memcpy(WSA_CMSG_DATA(cmsg), &seg, sizeof(seg));
        DWORD sent = 0;
        if (wsa_sendmsg_fn(static_cast<SOCKET>(fd), &msg, 0, &sent, nullptr, nullptr) != 0) {
            return -1;
        }
        return static_cast<int>(sent);
#elif defined(__linux__) && defined(UDP_SEGMENT)
        sockaddr_storage saddr = peer.to_sockaddr();
        const socklen_t len =
            peer.is_ipv6() ? static_cast<socklen_t>(sizeof(::sockaddr_in6)) : static_cast<socklen_t>(sizeof(::sockaddr_in));
        iovec iov{};
        iov.iov_base = const_cast<uint8_t *>(data);
        iov.iov_len = size;
        alignas(cmsghdr) char cmsg_buf[CMSG_SPACE(sizeof(uint16_t))] = {};
        msghdr msg{};
        msg.msg_name = &saddr;
        msg.msg_namelen = len;
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = cmsg_buf;
        msg.msg_controllen = sizeof(cmsg_buf);
        cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = SOL_UDP;
        cmsg->cmsg_type = UDP_SEGMENT;
        cmsg->cmsg_len = CMSG_LEN(sizeof(uint16_t));
        const uint16_t seg = static_cast<uint16_t>(segment_size);
        std::memcpy(CMSG_DATA(cmsg), &seg, sizeof(seg));
        return static_cast<int>(::sendmsg(fd, &msg, 0));
#else
        (void)peer;
        (void)segment_size;
        errno = ENOTSUP;
        return -1;
#endif
    }

    int recv_from(int fd, uint8_t *data, std::size_t size, InetAddress *peer)
    {
        if (fd < 0 || !data || size == 0) {
            return -1;
        }
        sockaddr_storage saddr{};
#ifdef _WIN32
        int slen = static_cast<int>(sizeof(saddr));
        const int n = ::recvfrom(static_cast<SOCKET>(fd), reinterpret_cast<char *>(data), static_cast<int>(size), 0,
                                 reinterpret_cast<sockaddr *>(&saddr), &slen);
#else
        socklen_t slen = static_cast<socklen_t>(sizeof(saddr));
        const int n = static_cast<int>(::recvfrom(fd, data, size, 0, reinterpret_cast<sockaddr *>(&saddr), &slen));
#endif
        if (n >= 0 && peer) {
            *peer = InetAddress(saddr);
        }
        return n;
    }

    bool read_exact(int fd, uint8_t *data, std::size_t size)
    {
        while (size > 0) {
            const int n = recv_some(fd, data, size);
            if (n <= 0) {
                return false;
            }
            data += n;
            size -= static_cast<std::size_t>(n);
        }
        return true;
    }

    bool write_all(int fd, const uint8_t *data, std::size_t size)
    {
        while (size > 0) {
            const int n = send_some(fd, data, size);
            if (n <= 0) {
                return false;
            }
            data += n;
            size -= static_cast<std::size_t>(n);
        }
        return true;
    }
} // namespace yuan::net::socket
