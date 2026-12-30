#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yuan::net {
class UdpSocket;
struct UdpDatagram;
}

namespace yuan::net::quic {

enum class State { disabled, configured, connecting, connected, failed };
enum class Backend { none, ngtcp2_core, ngtcp2_openssl };
enum class PollResult { idle, received, closed, failed };
enum class ConnectionPhase { idle, udp_ready, quic_initializing, handshaking, established, failed };
enum class DatagramResult { sent, blocked, unsupported, too_large, failed };

struct Options {
    std::string server_name;
    uint16_t port = 4433;
    bool verify_peer = true;
    std::string trust_store;
    uint16_t local_port = 0;
    std::string alpn = "p2pdev/1";
    bool p2p_mode = false;
    bool external_receive = false; // Caller demultiplexes UDP; poll only drives timers/output.
    std::string remote_ipv4; // Optional resolved endpoint; TLS still verifies server_name.
    uint32_t idle_timeout_ms = 0; // Advertised QUIC idle timeout; zero retains backend defaults.
    uint32_t initial_peer_bidi_streams = 0; // Zero retains the mode's default receive limit.
    bool enable_datagrams = false;
};

struct ServerOptions {
    uint16_t port = 4433;
    // Both may be empty in p2p_mode, which then uses an ephemeral certificate.
    std::string certificate_file;
    std::string private_key_file;
    std::string alpn = "p2pdev/1";
    bool p2p_mode = false;
    bool external_receive = false;
    uint32_t initial_peer_bidi_streams = 0; // Zero retains the mode's default receive limit.
    bool enable_datagrams = false;
    bool kcp_nocwnd = false;
};

struct StreamData {
    int64_t stream_id = -1;
    std::vector<uint8_t> data;
    bool fin = false;
    bool reset = false;
    uint64_t app_error_code = 0;
    uint64_t offset = 0;
};

using ChannelBinding = std::array<uint8_t, 32>;
// Conservative payload ceiling for an unfragmented DATAGRAM on a 1200-byte QUIC path.
inline constexpr std::size_t kMaxDatagramPayload = 1100;

class DatagramTransport {
public:
    virtual ~DatagramTransport() = default;
    // Best-effort notification before an intentional local shutdown.
    virtual void notify_shutdown() noexcept {}
    // No send queue. A blocked datagram is never transmitted later by the backend.
    virtual DatagramResult send_datagram(const std::vector<uint8_t> &) { return DatagramResult::unsupported; }
    virtual std::vector<std::vector<uint8_t>> take_received_datagrams() { return {}; }
};

class Transport : public DatagramTransport {
public:
    virtual ~Transport() = default;
    virtual std::size_t write_capacity(uint64_t) const noexcept { return 0; }
    // In manual mode, taking events does not replenish receive credit.
    virtual void set_manual_receive_credit() {}
    virtual void release_receive_credit(uint64_t, std::size_t) {}
    virtual PollResult input_datagram(const UdpDatagram &, std::string * = nullptr) { return PollResult::failed; }
    virtual bool channel_binding(std::string_view, ChannelBinding &) const { return false; }
    virtual bool configure(const Options &options, std::string *error = nullptr) = 0;
    // Borrow an already-bound UDP socket, typically one prepared by ICE.
    // The caller retains ownership and must keep it alive until close().
    virtual bool attach_udp_socket(yuan::net::UdpSocket *, std::string *error = nullptr)
    {
        if (error)
            *error = "QUIC backend does not support external UDP sockets";
        return false;
    }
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
    // The caller's storage is only borrowed for the duration of this call.
    virtual bool write_bytes(uint64_t stream_id, std::span<const uint8_t> data, std::string *error = nullptr)
    {
        return write(stream_id, data.empty() ? std::vector<uint8_t>{} :
            std::vector<uint8_t>(data.begin(), data.end()), error);
    }
    virtual bool half_close_stream(uint64_t, std::string *error = nullptr)
    {
        if (error)
            *error = "QUIC backend does not support stream half-close";
        return false;
    }
    virtual bool reset_stream(uint64_t, uint64_t, std::string *error = nullptr)
    {
        if (error)
            *error = "QUIC backend does not support stream reset";
        return false;
    }
    virtual State state() const noexcept = 0;
    virtual uint64_t rtt_ms() const noexcept { return 0; }
    virtual void close() noexcept = 0;
};

std::unique_ptr<Transport> make_transport();

class Server : public DatagramTransport {
public:
    virtual ~Server() = default;
    virtual bool configure(const ServerOptions &options, std::string *error = nullptr) = 0;
    virtual bool listen(std::string *error = nullptr) = 0;
    virtual PollResult poll(std::vector<uint8_t> &packet, std::string *error = nullptr) = 0;
    virtual bool handshake_completed() const noexcept = 0;
    virtual bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error = nullptr) = 0;
    virtual bool half_close_stream(int64_t, std::string *error = nullptr)
    {
        if (error)
            *error = "QUIC backend does not support stream half-close";
        return false;
    }
    virtual bool reset_stream(int64_t, uint64_t, std::string *error = nullptr)
    {
        if (error)
            *error = "QUIC backend does not support stream reset";
        return false;
    }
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
class ServerConnection : public DatagramTransport {
public:
    virtual ~ServerConnection() = default;
    virtual std::size_t write_capacity(uint64_t) const noexcept { return 0; }
    virtual void set_manual_receive_credit() {}
    virtual void release_receive_credit(uint64_t, std::size_t) {}
    virtual bool channel_binding(std::string_view, ChannelBinding &) const { return false; }
    virtual uint64_t connection_id() const noexcept = 0;
    virtual bool open_stream(uint64_t &, std::string * = nullptr) { return false; }
    virtual PollResult poll(std::vector<uint8_t> &packet, std::string *error = nullptr) = 0;
    virtual bool handshake_completed() const noexcept = 0;
    virtual bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error = nullptr) = 0;
    // The caller's storage is only borrowed for the duration of this call.
    virtual bool write_bytes(int64_t stream_id, std::span<const uint8_t> data, std::string *error = nullptr)
    {
        return write(stream_id, data.empty() ? std::vector<uint8_t>{} :
            std::vector<uint8_t>(data.begin(), data.end()), error);
    }
    virtual bool half_close_stream(int64_t, std::string *error = nullptr)
    {
        if (error)
            *error = "QUIC backend does not support stream half-close";
        return false;
    }
    virtual bool reset_stream(int64_t, uint64_t, std::string *error = nullptr)
    {
        if (error)
            *error = "QUIC backend does not support stream reset";
        return false;
    }
    virtual std::vector<StreamData> take_received_streams() = 0;
    virtual uint64_t rtt_ms() const noexcept { return 0; }
    virtual void close() noexcept = 0;
};

class ServerEndpoint {
public:
    virtual ~ServerEndpoint() = default;
    virtual PollResult input_datagram(const UdpDatagram &, std::string * = nullptr) { return PollResult::failed; }
    virtual bool configure(const ServerOptions &options, std::string *error = nullptr) = 0;
    virtual bool attach_udp_socket(yuan::net::UdpSocket *, std::string *error = nullptr)
    {
        if (error)
            *error = "QUIC endpoint does not support external UDP sockets";
        return false;
    }
    virtual bool listen(std::string *error = nullptr) = 0;
    virtual uint16_t local_port() const noexcept = 0;
    virtual int native_handle() const noexcept { return -1; }
    virtual PollResult poll(std::vector<std::shared_ptr<ServerConnection>> &connections,
                            std::string *error = nullptr) = 0;
    virtual void close() noexcept = 0;
};

std::unique_ptr<ServerEndpoint> make_server_endpoint();

} // namespace yuan::net::quic
