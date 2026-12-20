#ifndef __SOCKET_OPS_H__
#define __SOCKET_OPS_H__
#include "inet_address.h"
#include "listen_options.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace yuan::net::socket
{
    bool initialize(std::string *error = nullptr);

    void shutdown() noexcept;

    int create_ipv4_socket(int flag, int protocol);

    int create_ipv4_tcp_socket(bool noneBlock = false);

    int create_ipv4_overlapped_tcp_socket(bool noneBlock = false);

    int create_ipv4_udp_socket(bool noneBlock = false);

    int create_ipv6_tcp_socket(bool noneBlock = false);

    int create_ipv6_overlapped_tcp_socket(bool noneBlock = false);

    int create_ipv6_udp_socket(bool noneBlock = false);

    void close_fd(int fd);

    int bind(int fd, const InetAddress & addr);

    int listen(int fd, int backlog);

    int accept(int fd, sockaddr_storage & peer_addr);

    int connect(int fd, const InetAddress & addr);

    InetAddress get_local_address(int fd);

    int get_last_error();

    bool set_reuse(int fd, bool on, bool exclude = false);

    bool set_reuse_addr(int fd, bool on, bool exclusive = false);

    bool set_reuse_port(int fd, bool on);

    bool apply_listen_options(int fd, const ListenOptions &options);

    void set_no_delay(int fd, bool on);

    void set_keep_alive(int fd, bool on);

    bool set_non_blocking(int fd, bool on);

    void set_ipv6_only(int fd, bool on);

    bool shutdown_read(int fd);

    bool shutdown_write(int fd);

    bool set_recv_timeout(int fd, uint32_t timeout_ms);

    bool set_broadcast(int fd, bool on);

    bool set_recv_buffer_size(int fd, int bytes);

    bool set_send_buffer_size(int fd, int bytes);

    bool disable_udp_connreset(int fd);

    int get_socket_error(int fd);

    int connect_tcp(const std::string &host, uint16_t port, std::string *error = nullptr);

    int connect_tcp_nonblocking(const std::string &host, uint16_t port, uint32_t timeout_ms = 5000,
                                std::string *error = nullptr);

    int listen_tcp(const std::string &host, uint16_t port, std::string *error = nullptr);

    int accept_tcp(int fd);

    uint16_t get_local_port(int fd);

    int recv_some(int fd, uint8_t *data, std::size_t size);

    int send_some(int fd, const uint8_t *data, std::size_t size);

    int send_to(int fd, const InetAddress &peer, const uint8_t *data, std::size_t size);

    int send_to_gso(int fd, const InetAddress &peer, const uint8_t *data, std::size_t size, std::size_t segment_size);

    int recv_from(int fd, uint8_t *data, std::size_t size, InetAddress *peer = nullptr);

    bool read_exact(int fd, uint8_t *data, std::size_t size);

    bool write_all(int fd, const uint8_t *data, std::size_t size);
}

#endif
