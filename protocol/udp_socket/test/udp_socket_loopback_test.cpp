#include "net/socket/udp_socket.h"

#include <cassert>
#include <string>

int main() {
    yuan::net::UdpSocket server(yuan::net::InetAddress{std::string{"127.0.0.1"}, 0});
    assert(server.bind());
    assert(server.set_nonblocking(true));
    assert(server.local_port() != 0);

    yuan::net::UdpSocket client(yuan::net::InetAddress{std::string{"127.0.0.1"}, 0});
    assert(client.bind());
    assert(client.set_nonblocking(true));
    const std::string text = "udp-socket-loopback";
    const yuan::net::InetAddress server_address{std::string{"127.0.0.1"}, server.local_port()};
    assert(client.send_to(server_address, reinterpret_cast<const uint8_t *>(text.data()), text.size()) == static_cast<int>(text.size()));

    yuan::net::UdpDatagram datagram;
    for (int i = 0; i < 100; ++i) {
        const int received = server.receive(datagram);
        if (received > 0) break;
    }
    assert(std::string(datagram.payload.begin(), datagram.payload.end()) == text);
    assert(datagram.peer.get_port() == client.local_port());
    return 0;
}
