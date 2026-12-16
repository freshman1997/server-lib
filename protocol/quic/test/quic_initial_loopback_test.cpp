#include "quic_transport.h"
#include "net/socket/udp_socket.h"

// Setup and verification must both run in Release builds.
#ifdef NDEBUG
#undef NDEBUG
#endif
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
    options.p2p_mode = true;
    options.alpn = "p2pdev/2";

    auto transport = yuan::net::quic::make_transport();
    std::string error;
    auto server = yuan::net::quic::make_server();
    assert(server);
    yuan::net::quic::ServerOptions server_options;
    server_options.port = 0;
    server_options.p2p_mode = true;
    server_options.alpn = options.alpn;
    assert(server->configure(server_options, &error));
    assert(server->listen(&error));

    options.port = server->local_port();
    transport->close();
    assert(transport->configure(options, &error));
    assert(transport->connect(&error));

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
    uint64_t stream_id = 0;
    assert(transport->open_stream(stream_id, &error));
    const std::vector<uint8_t> message{'q', 'u', 'i', 'c'};
    assert(transport->write(stream_id, message, &error));
    bool stream_received = false;
    for (int attempt = 0; attempt < 200; ++attempt) {
        std::vector<uint8_t> packet;
        server->poll(packet, &error);
        transport->poll(packet, &error);
        if (server->has_received_stream_data()) {
            stream_received = server->received_stream_data() == message;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    assert(stream_received);
    transport->close();
    return 0;
}
