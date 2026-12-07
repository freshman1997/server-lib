#include "quic_transport.h"
#include "net/socket/udp_socket.h"

#include <cassert>
#include <chrono>
#include <thread>

int main() {
    yuan::net::UdpSocket fixture(yuan::net::InetAddress{std::string{"127.0.0.1"}, 0});
    assert(fixture.bind());
    assert(fixture.set_nonblocking(true));

    yuan::net::quic::Options options;
    options.server_name = "127.0.0.1";
    options.port = fixture.local_port();
    options.local_port = 0;
    options.verify_peer = false;

    auto transport = yuan::net::quic::make_transport();
    std::string error;
    assert(transport->configure(options, &error));
    assert(transport->connect(&error));
    assert(transport->connection_phase() == yuan::net::quic::ConnectionPhase::handshaking);

    yuan::net::UdpDatagram datagram;
    bool received = false;
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (fixture.receive(datagram) > 0) { received = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    assert(received);
    assert(datagram.payload.size() >= 5);
    assert((datagram.payload[0] & 0x80u) != 0);
    assert(datagram.payload[1] == 0x00 && datagram.payload[2] == 0x00 && datagram.payload[3] == 0x01);
    transport->close();
    return 0;
}
