#pragma once

#include "net/socket/inet_address.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace yuan::net {

struct UdpDatagram {
    std::vector<uint8_t> payload;
    InetAddress peer;
};

class UdpSocket {
public:
    explicit UdpSocket(const InetAddress &local = InetAddress());
    ~UdpSocket();

    UdpSocket(const UdpSocket &) = delete;
    UdpSocket &operator=(const UdpSocket &) = delete;

    bool bind();
    bool set_nonblocking(bool enabled = true);
    bool valid() const noexcept;
    int native_handle() const noexcept;
    uint16_t local_port() const noexcept;
    InetAddress local_address() const;

    int send_to(const InetAddress &peer, const uint8_t *data, std::size_t size);
    int receive(UdpDatagram &out, std::size_t max_size = 64 * 1024);
    int receive(uint8_t *data, std::size_t size, InetAddress &peer);
    void close() noexcept;

private:
    int fd_ = -1;
    InetAddress local_address_;
};

} // namespace yuan::net
