#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace yuan::net::quic {

enum class State { disabled, configured, connecting, connected, failed };
enum class Backend { none, ngtcp2_core, ngtcp2_openssl };
enum class PollResult { idle, received, closed, failed };
enum class ConnectionPhase { idle, udp_ready, quic_initializing, handshaking, established, failed };

struct Options {
    std::string server_name;
    uint16_t port = 4433;
    bool verify_peer = true;
    std::string trust_store;
    uint16_t local_port = 0;
};

struct ServerOptions {
    uint16_t port = 4433;
    std::string certificate_file;
    std::string private_key_file;
};

struct StreamData {
    int64_t stream_id = -1;
    std::vector<uint8_t> data;
};

class Transport {
public:
    virtual ~Transport() = default;
    virtual bool configure(const Options &options, std::string *error = nullptr) = 0;
    virtual bool connect(std::string *error = nullptr) = 0;
    virtual Backend backend() const noexcept = 0;
    virtual PollResult poll(std::vector<uint8_t> &packet, std::string *error = nullptr) = 0;
    virtual bool handshake_completed() const noexcept = 0;
    virtual bool has_received_stream_data() const noexcept = 0;
    virtual int64_t received_stream_id() const noexcept = 0;
    virtual const std::vector<uint8_t> &received_stream_data() const noexcept = 0;
    virtual void clear_received_stream_data() noexcept = 0;
    virtual std::vector<StreamData> take_received_streams() = 0;
    virtual bool build_initial_packet(std::vector<uint8_t> &packet, std::string *error = nullptr) = 0;
    virtual bool send_initial_packet(std::string *error = nullptr) = 0;
    virtual bool tls_session_ready() const noexcept = 0;
    virtual uint16_t local_port() const noexcept = 0;
    virtual int native_handle() const noexcept { return -1; }
    virtual ConnectionPhase connection_phase() const noexcept = 0;
    virtual bool open_stream(uint64_t &stream_id, std::string *error = nullptr) = 0;
    virtual bool write(uint64_t stream_id, const std::vector<uint8_t> &data, std::string *error = nullptr) = 0;
    virtual State state() const noexcept = 0;
    virtual void close() noexcept = 0;
};

std::unique_ptr<Transport> make_transport();

class Server {
public:
    virtual ~Server() = default;
    virtual bool configure(const ServerOptions &options, std::string *error = nullptr) = 0;
    virtual bool listen(std::string *error = nullptr) = 0;
    virtual PollResult poll(std::vector<uint8_t> &packet, std::string *error = nullptr) = 0;
    virtual bool handshake_completed() const noexcept = 0;
    virtual bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error = nullptr) = 0;
    virtual bool has_received_stream_data() const noexcept = 0;
    virtual int64_t received_stream_id() const noexcept = 0;
    virtual const std::vector<uint8_t> &received_stream_data() const noexcept = 0;
    virtual void clear_received_stream_data() noexcept = 0;
    virtual std::vector<StreamData> take_received_streams() = 0;
    virtual uint16_t local_port() const noexcept = 0;
    virtual int native_handle() const noexcept { return -1; }
    virtual void close() noexcept = 0;
};

std::unique_ptr<Server> make_server();

// A listener owns one UDP socket and demultiplexes packets into independent
// QUIC connections.  ServerConnection owns TLS/CID/stream state for exactly
// one peer.  Server is retained as the legacy single-connection facade.
class ServerConnection {
public:
    virtual ~ServerConnection() = default;
    virtual uint64_t connection_id() const noexcept = 0;
    virtual PollResult poll(std::vector<uint8_t> &packet, std::string *error = nullptr) = 0;
    virtual bool handshake_completed() const noexcept = 0;
    virtual bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error = nullptr) = 0;
    virtual std::vector<StreamData> take_received_streams() = 0;
    virtual void close() noexcept = 0;
};

class ServerEndpoint {
public:
    virtual ~ServerEndpoint() = default;
    virtual bool configure(const ServerOptions &options, std::string *error = nullptr) = 0;
    virtual bool listen(std::string *error = nullptr) = 0;
    virtual uint16_t local_port() const noexcept = 0;
    virtual int native_handle() const noexcept { return -1; }
    virtual PollResult poll(std::vector<std::shared_ptr<ServerConnection>> &connections,
                            std::string *error = nullptr) = 0;
    virtual void close() noexcept = 0;
};

std::unique_ptr<ServerEndpoint> make_server_endpoint();

} // namespace yuan::net::quic
