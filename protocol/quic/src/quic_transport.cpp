#include "quic_transport.h"
#include "net/socket/udp_socket.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <iostream>
#include <chrono>


#ifndef YUAN_QUIC_HAS_NGTCP2
#define YUAN_QUIC_HAS_NGTCP2 0
#endif
#ifndef YUAN_QUIC_HAS_OPENSSL_BACKEND
#define YUAN_QUIC_HAS_OPENSSL_BACKEND 0
#endif
#ifndef YUAN_QUIC_CAN_LINK_NGTCP2
#define YUAN_QUIC_CAN_LINK_NGTCP2 0
#endif

#if YUAN_QUIC_HAS_NGTCP2
#include <ngtcp2/ngtcp2.h>
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>
#include <openssl/ssl.h>
#endif
#endif

namespace yuan::net::quic {
namespace {
void quic_log(const char *event, const std::string &detail = {}) {
    std::cerr << "[quic] " << event;
    if (!detail.empty()) std::cerr << " detail=" << detail;
    std::cerr << '\n';
}

class Adapter final : public Transport {
public:
    ~Adapter() override { close(); }
    bool configure(const Options &options, std::string *error) override {
        if (options.server_name.empty() || options.port == 0) { if (error) *error = "QUIC server name and port are required"; return false; }
        close(); options_ = options; state_ = State::configured; return true;
    }
    bool connect(std::string *error) override {
        quic_log("connect_start", options_.server_name + ":" + std::to_string(options_.port));
        if (!open_socket(error)) { state_ = State::failed; phase_ = ConnectionPhase::failed; return false; }
        phase_ = ConnectionPhase::udp_ready;
        quic_log("udp_ready", "local_port=" + std::to_string(local_port_));
#if YUAN_QUIC_HAS_NGTCP2
        // The socket/event-loop/crypto callbacks are intentionally implemented
        // in the next adapter step. Keeping this boundary separate prevents
        // QUIC internals from leaking into tunnel or product code.
        phase_ = ConnectionPhase::quic_initializing;
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        if (!init_tls_session(error)) { phase_ = ConnectionPhase::failed; state_ = State::failed; quic_log("tls_session_failed", error ? *error : ""); return false; }
        quic_log("tls_session_ready");
        if (!init_ngtcp2_connection(error)) { phase_ = ConnectionPhase::failed; state_ = State::failed; quic_log("ngtcp2_connection_failed", error ? *error : ""); return false; }
        quic_log("ngtcp2_connection_created");
        if (!send_initial_packet(error)) { phase_ = ConnectionPhase::failed; state_ = State::failed; quic_log("initial_send_failed", error ? *error : ""); return false; }
        quic_log("initial_sent");
        phase_ = ConnectionPhase::handshaking; state_ = State::connecting; return true;
#else
        if (error) *error = "ngtcp2 library or OpenSSL QUIC backend is not linkable";
        quic_log("backend_unavailable", *error);
#endif
        phase_ = ConnectionPhase::failed; state_ = State::failed; return false;
#else
        if (error) *error = "ngtcp2 adapter is disabled"; state_ = State::failed; return false;
#endif
    }
    bool open_stream(uint64_t &, std::string *error) override { if (error) *error = "QUIC connection is not established"; return false; }
    bool write(uint64_t, const std::vector<uint8_t> &, std::string *error) override { if (error) *error = "QUIC connection is not established"; return false; }
    State state() const noexcept override { return state_; }
    Backend backend() const noexcept override {
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        return Backend::ngtcp2_openssl;
#elif YUAN_QUIC_HAS_NGTCP2
        return Backend::ngtcp2_core;
#else
        return Backend::none;
#endif
    }
    PollResult poll(std::vector<uint8_t> &packet, std::string *error) override {
        packet.clear();
        if (!socket_) { if (error) *error = "QUIC UDP socket is not open"; return PollResult::failed; }
        yuan::net::UdpDatagram datagram; const int received = socket_->receive(datagram, 2048);
        if (received < 0) return PollResult::idle;
        if (received == 0) return PollResult::closed;
        packet = std::move(datagram.payload); return PollResult::received;
    }
    bool build_initial_packet(std::vector<uint8_t> &packet, std::string *error) override {
        packet.clear();
        if (phase_ != ConnectionPhase::quic_initializing && phase_ != ConnectionPhase::handshaking) {
            if (error) *error = "QUIC connection is not initializing";
            return false;
        }
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        if (!conn_) { if (error) *error = "ngtcp2 connection is not initialized"; return false; }
        std::array<uint8_t, 2048> buffer{};
        ngtcp2_pkt_info packet_info{};
        const auto timestamp = static_cast<ngtcp2_tstamp>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        const ngtcp2_ssize written = ngtcp2_conn_write_pkt(
            conn_, &path_, &packet_info, buffer.data(), buffer.size(), timestamp);
        if (written < 0) { if (error) *error = "ngtcp2_conn_write_pkt failed"; return false; }
        packet.assign(buffer.begin(), buffer.begin() + written);
        return !packet.empty();
#else
        if (error) *error = "QUIC Initial packet unavailable without linkable ngtcp2 and TLS backend";
#endif
        phase_ = ConnectionPhase::failed; state_ = State::failed; return false;
    }
    bool send_initial_packet(std::string *error) override {
        std::vector<uint8_t> packet;
        if (!build_initial_packet(packet, error)) return false;
        if (packet.empty()) { if (error) *error = "ngtcp2 produced no Initial packet"; return false; }
        if (!socket_ || socket_->send_to(remote_address_, packet.data(), packet.size()) != static_cast<int>(packet.size())) { if (error) *error = "QUIC Initial packet send failed"; return false; }
        return true;
    }
    uint16_t local_port() const noexcept override { return local_port_; }
    ConnectionPhase connection_phase() const noexcept override { return phase_; }
    bool tls_session_ready() const noexcept override { return tls_ready_; }
    void close() noexcept override {
        if (socket_) socket_->close();
        socket_.reset(); local_port_ = 0; state_ = State::disabled; phase_ = ConnectionPhase::idle; tls_ready_ = false;
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        if (crypto_ctx_) ngtcp2_crypto_ossl_ctx_del(crypto_ctx_);
        crypto_ctx_ = nullptr;
        if (ssl_) SSL_free(ssl_);
        ssl_ = nullptr;
        if (ssl_ctx_) SSL_CTX_free(ssl_ctx_);
        ssl_ctx_ = nullptr;
#endif
    }
private:
    Options options_;
    State state_ = State::disabled;
    std::unique_ptr<yuan::net::UdpSocket> socket_;
    uint16_t local_port_ = 0;
    ConnectionPhase phase_ = ConnectionPhase::idle;
    bool tls_ready_ = false;
    sockaddr_in local_addr_{};
    sockaddr_in remote_addr_{};
    yuan::net::InetAddress remote_address_;
#if YUAN_QUIC_HAS_NGTCP2
    ngtcp2_path path_{};
#endif
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
    SSL_CTX *ssl_ctx_ = nullptr;
    SSL *ssl_ = nullptr;
    ngtcp2_crypto_ossl_ctx *crypto_ctx_ = nullptr;
    ngtcp2_conn *conn_ = nullptr;
    ngtcp2_crypto_conn_ref conn_ref_{};
#endif

#if YUAN_QUIC_HAS_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
    static ngtcp2_conn *get_conn(ngtcp2_crypto_conn_ref *ref) {
        return ref ? static_cast<Adapter *>(ref->user_data)->conn_ : nullptr;
    }

    bool init_ngtcp2_connection(std::string *error) {
        ngtcp2_cid dcid{}, scid{};
        dcid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
        scid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
        for (std::size_t i = 0; i < dcid.datalen; ++i) { dcid.data[i] = static_cast<uint8_t>(0x10 + i); scid.data[i] = static_cast<uint8_t>(0x80 + i); }

        local_addr_.sin_family = AF_INET; local_addr_.sin_addr.s_addr = htonl(INADDR_LOOPBACK); local_addr_.sin_port = htons(local_port_);
        remote_addr_.sin_family = AF_INET; remote_addr_.sin_addr.s_addr = htonl(INADDR_LOOPBACK); remote_addr_.sin_port = htons(options_.port);
        remote_address_ = yuan::net::InetAddress{"127.0.0.1", options_.port};
        path_.local.addr = reinterpret_cast<sockaddr *>(&local_addr_); path_.local.addrlen = sizeof(local_addr_);
        path_.remote.addr = reinterpret_cast<sockaddr *>(&remote_addr_); path_.remote.addrlen = sizeof(remote_addr_);
        path_.user_data = this;

        ngtcp2_settings settings{}; ngtcp2_settings_default(&settings);
        settings.initial_ts = 0;
        ngtcp2_transport_params params{}; ngtcp2_transport_params_default(&params);
        conn_ref_.get_conn = &Adapter::get_conn; conn_ref_.user_data = this;
        SSL_set_app_data(ssl_, &conn_ref_);
        ngtcp2_callbacks callbacks{};
        callbacks.client_initial = ngtcp2_crypto_client_initial_cb;
        callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
        callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
        callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
        callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
        callbacks.recv_retry = ngtcp2_crypto_recv_retry_cb;
        callbacks.update_key = ngtcp2_crypto_update_key_cb;
        callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
        callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
        const int rv = ngtcp2_conn_client_new(&conn_, &dcid, &scid, &path_, NGTCP2_PROTO_VER_V1,
                                              &callbacks, &settings, &params, nullptr, this);
        if (rv != 0 || !conn_) { if (error) *error = "ngtcp2_conn_client_new failed"; return false; }
        ngtcp2_conn_set_tls_native_handle(conn_, crypto_ctx_);
        return true;
    }
#endif

    bool init_tls_session(std::string *error) {
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        OPENSSL_init_ssl(0, nullptr);
        ssl_ctx_ = SSL_CTX_new(TLS_client_method());
        if (!ssl_ctx_) { if (error) *error = "QUIC TLS SSL_CTX creation failed"; return false; }
        SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_3_VERSION);
        if (options_.verify_peer) {
            SSL_CTX_set_verify(ssl_ctx_, SSL_VERIFY_PEER, nullptr);
            if (SSL_CTX_set_default_verify_paths(ssl_ctx_) != 1) { if (error) *error = "QUIC TLS trust store initialization failed"; return false; }
        } else {
            SSL_CTX_set_verify(ssl_ctx_, SSL_VERIFY_NONE, nullptr);
        }
        ssl_ = SSL_new(ssl_ctx_);
        if (!ssl_) { if (error) *error = "QUIC TLS SSL creation failed"; return false; }
        if (!options_.server_name.empty() && SSL_set_tlsext_host_name(ssl_, options_.server_name.c_str()) != 1) { if (error) *error = "QUIC TLS SNI setup failed"; return false; }
        if (ngtcp2_crypto_ossl_ctx_new(&crypto_ctx_, ssl_) != 0 || ngtcp2_crypto_ossl_configure_client_session(ssl_) != 0) { if (error) *error = "QUIC TLS callback setup failed"; return false; }
        tls_ready_ = true;
        return true;
#else
        (void) error; return false;
#endif
    }

    bool open_socket(std::string *error) {
        socket_ = std::make_unique<yuan::net::UdpSocket>(yuan::net::InetAddress{"0.0.0.0", options_.local_port});
        if (!socket_->bind() || !socket_->set_nonblocking(true)) { if (error) *error = "QUIC UDP socket setup failed"; close(); return false; }
        local_port_ = socket_->local_port(); return true;
    }
};
}

std::unique_ptr<Transport> make_transport() { return std::make_unique<Adapter>(); }
}
