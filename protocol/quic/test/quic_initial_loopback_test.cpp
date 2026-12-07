#include "quic_transport.h"
#include "net/socket/udp_socket.h"

#include <cassert>
#include <chrono>
#include <thread>
#include <string>
#include <vector>
#include <cstdint>

int main() {
    yuan::net::quic::Options options;
    options.server_name = "127.0.0.1";
    options.port = 0;
    options.local_port = 0;
    options.verify_peer = false;

    auto transport = yuan::net::quic::make_transport();
    std::string error;
    auto server = yuan::net::quic::make_server();
    assert(server);
    yuan::net::quic::ServerOptions server_options;
    server_options.port = 0;
    server_options.certificate_file = "E:/test/server-lib/third_party/openssl-3.5.6/demos/guide/servercert.pem";
    server_options.private_key_file = "E:/test/server-lib/third_party/openssl-3.5.6/demos/guide/serverkey.pem";
    assert(server->configure(server_options, &error));
    assert(server->listen(&error));

    options.port = server->local_port();
    transport->close();
    assert(transport->configure(options, &error));
    assert(transport->connect(&error));

    yuan::net::UdpDatagram datagram;
    bool received = false;
    for (int attempt = 0; attempt < 500; ++attempt) {
        std::vector<uint8_t> packet;
        server->poll(packet, &error);
        transport->poll(packet, &error);
        if (transport->handshake_completed() && server->handshake_completed()) {
            received = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    assert(received);
    (void)datagram;
    transport->close();
    return 0;
}
