#include "quic_transport.h"
#include "net/socket/udp_socket.h"
#include "logger.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <iostream>
#include <cstring>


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
#include <openssl/rand.h>
#endif
#endif

namespace yuan::net::quic {
namespace {
void quic_log(const char *event, const std::string &detail = {}) {
    if (detail.empty()) LOG_INFO("[quic] {}", event);
    else LOG_INFO("[quic] {} detail={}", event, detail);
}

#if YUAN_QUIC_HAS_NGTCP2
void quic_rand(uint8_t *dest, size_t len, const ngtcp2_rand_ctx *) {
    if (RAND_bytes(dest, static_cast<int>(len)) != 1) std::memset(dest, 0, len);
}
int quic_new_cid(ngtcp2_conn *, ngtcp2_cid *cid, ngtcp2_stateless_reset_token *token,
                 size_t len, void *) {
    if (RAND_bytes(cid->data, static_cast<int>(len)) != 1 ||
        RAND_bytes(token->data, sizeof(token->data)) != 1) return NGTCP2_ERR_CALLBACK_FAILURE;
    cid->datalen = len;
    return 0;
}
#endif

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
    bool open_stream(uint64_t &stream_id, std::string *error) override {
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        if (!conn_ || !handshake_completed()) { if (error) *error = "QUIC handshake is not complete"; return false; }
        int64_t id = -1;
        if (ngtcp2_conn_open_bidi_stream(conn_, &id, nullptr) != 0) { if (error) *error = "QUIC bidirectional stream open failed"; return false; }
        stream_id_ = id;
        stream_id = static_cast<uint64_t>(id); return true;
#else
        if (error) *error = "QUIC backend unavailable"; return false;
#endif
    }
    bool write(uint64_t stream_id, const std::vector<uint8_t> &data, std::string *error) override {
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        if (!conn_ || !handshake_completed()) { if (error) *error = "QUIC handshake is not complete"; return false; }
        pending_stream_id_ = static_cast<int64_t>(stream_id); pending_write_ = data;
        ngtcp2_conn_extend_max_streams_bidi(conn_, 4);
        std::array<uint8_t, 4096> output{}; ngtcp2_pkt_info pi{}; ngtcp2_ssize consumed = 0;
        ngtcp2_vec vec{pending_write_.data(), pending_write_.size()};
        const auto timestamp = static_cast<ngtcp2_tstamp>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        const auto written = ngtcp2_conn_writev_stream(conn_, &path_, &pi, output.data(), output.size(),
            &consumed, NGTCP2_WRITE_STREAM_FLAG_NONE, pending_stream_id_, &vec, 1, timestamp);
        if (written <= 0 || socket_->send_to(remote_address_, output.data(), static_cast<size_t>(written)) != written) {
            if (error) *error = std::string("QUIC stream write failed: ") + ngtcp2_strerror(static_cast<int>(written)); return false;
        }
        pending_write_.clear(); return true;
#else
        (void)stream_id; (void)data; if (error) *error = "QUIC backend unavailable"; return false;
#endif
    }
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
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        if (conn_) {
            ngtcp2_path path{};
            path.local.addr = reinterpret_cast<sockaddr *>(&local_addr_);
            path.local.addrlen = sizeof(local_addr_);
            sockaddr_in remote{};
            remote.sin_family = AF_INET;
            inet_pton(AF_INET, datagram.peer.get_ip().c_str(), &remote.sin_addr);
            remote.sin_port = htons(static_cast<uint16_t>(datagram.peer.get_port()));
            path.remote.addr = reinterpret_cast<sockaddr *>(&remote);
            path.remote.addrlen = sizeof(remote);
            path.user_data = this;
            ngtcp2_pkt_info pi{};
            const auto timestamp = static_cast<ngtcp2_tstamp>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
            const int read_rv = ngtcp2_conn_read_pkt(conn_, &path, &pi, datagram.payload.data(),
                                     datagram.payload.size(), timestamp);
            if (read_rv != 0) {
                if (error) *error = std::string("ngtcp2 client read packet failed: ") + ngtcp2_strerror(read_rv);
                quic_log("read_failed", error ? *error : "");
                return PollResult::failed;
            }
            std::array<uint8_t, 4096> output{};
            ngtcp2_ssize written = 0;
            if (!pending_write_.empty()) {
                ngtcp2_vec vec{pending_write_.data(), pending_write_.size()};
                ngtcp2_ssize consumed = 0;
                written = ngtcp2_conn_writev_stream(conn_, &path, &pi, output.data(), output.size(),
                    &consumed, NGTCP2_WRITE_STREAM_FLAG_NONE, pending_stream_id_, &vec, 1, timestamp);
                if (written >= 0 && consumed > 0) pending_write_.erase(pending_write_.begin(), pending_write_.begin() + consumed);
            } else {
                written = ngtcp2_conn_write_pkt(conn_, &path, &pi, output.data(), output.size(), timestamp);
            }
            if (written < 0) {
                if (error) *error = "ngtcp2 client write packet failed";
                return PollResult::failed;
            }
            if (written > 0) {
                if (socket_->send_to(datagram.peer, output.data(), static_cast<std::size_t>(written)) != written) {
                    if (error) *error = "QUIC client response send failed";
                    return PollResult::failed;
                }
                packet.assign(output.begin(), output.begin() + written);
            }
        } else {
            packet = std::move(datagram.payload);
        }
#else
        packet = std::move(datagram.payload);
#endif
        return PollResult::received;
    }
    bool handshake_completed() const noexcept override {
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        return conn_ && ngtcp2_conn_get_handshake_completed2(conn_) != 0;
#else
        return false;
#endif
    }
    bool has_received_stream_data() const noexcept override {
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        return !received_stream_data_.empty();
#else
        return false;
#endif
    }
    int64_t received_stream_id() const noexcept override {
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        return received_stream_id_;
#else
        return -1;
#endif
    }
    const std::vector<uint8_t> &received_stream_data() const noexcept override {
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        return received_stream_data_;
#else
        static const std::vector<uint8_t> empty;
        return empty;
#endif
    }
    void clear_received_stream_data() noexcept override {
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        received_stream_data_.clear(); received_stream_id_ = -1;
#endif
    }
    std::vector<StreamData> take_received_streams() override {
        std::vector<StreamData> result;
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        result.swap(received_streams_);
#endif
        return result;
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
        if (written < 0) { if (error) *error = std::string("ngtcp2_conn_write_pkt failed: ") + ngtcp2_strerror(static_cast<int>(written)); return false; }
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
        if (conn_) ngtcp2_conn_del(conn_);
        conn_ = nullptr;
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
    int64_t stream_id_ = -1;
    int64_t pending_stream_id_ = -1;
    std::vector<uint8_t> pending_write_;
    int64_t received_stream_id_ = -1;
    std::vector<uint8_t> received_stream_data_;
    std::vector<StreamData> received_streams_;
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
        params.initial_max_streams_bidi = 4;
        params.initial_max_stream_data_bidi_local = 64 * 1024;
        params.initial_max_stream_data_bidi_remote = 64 * 1024;
        params.initial_max_data = 256 * 1024;
        conn_ref_.get_conn = &Adapter::get_conn; conn_ref_.user_data = this;
        SSL_set_app_data(ssl_, &conn_ref_);
        ngtcp2_callbacks callbacks{};
        callbacks.client_initial = ngtcp2_crypto_client_initial_cb;
        callbacks.rand = &quic_rand;
        callbacks.get_new_connection_id2 = &quic_new_cid;
        callbacks.get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
        callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
        callbacks.recv_stream_data = &Adapter::recv_stream_data_cb;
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

    static int recv_stream_data_cb(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t,
                                   const uint8_t *data, size_t len, void *user_data, void *) {
        auto *self = static_cast<Adapter *>(user_data);
        self->received_stream_id_ = stream_id;
        self->received_stream_data_.insert(self->received_stream_data_.end(), data, data + len);
        self->received_streams_.push_back(StreamData{stream_id, std::vector<uint8_t>(data, data + len)});
        return 0;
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
        SSL_set_connect_state(ssl_);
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

#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
class ServerAdapter final : public Server {
public:
    ~ServerAdapter() override { close(); }

    bool configure(const ServerOptions &options, std::string *error) override {
        close();
        if (options.certificate_file.empty() || options.private_key_file.empty()) {
            if (error) *error = "QUIC server certificate and private key are required";
            return false;
        }
        options_ = options;
        return true;
    }

    bool listen(std::string *error) override {
        socket_ = std::make_unique<yuan::net::UdpSocket>(
            yuan::net::InetAddress{"0.0.0.0", options_.port});
        if (!socket_->bind() || !socket_->set_nonblocking(true)) {
            if (error) *error = "QUIC server UDP socket setup failed";
            close();
            return false;
        }
        local_port_ = socket_->local_port();
        OPENSSL_init_ssl(0, nullptr);
        ssl_ctx_ = SSL_CTX_new(TLS_server_method());
        if (!ssl_ctx_ || SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_3_VERSION) != 1 ||
            SSL_CTX_use_certificate_file(ssl_ctx_, options_.certificate_file.c_str(), SSL_FILETYPE_PEM) != 1 ||
            SSL_CTX_use_PrivateKey_file(ssl_ctx_, options_.private_key_file.c_str(), SSL_FILETYPE_PEM) != 1 ||
            SSL_CTX_check_private_key(ssl_ctx_) != 1) {
            if (error) *error = "QUIC server TLS certificate initialization failed";
            close();
            return false;
        }
        quic_log("server_listening", "local_port=" + std::to_string(local_port_));
        return true;
    }

    PollResult poll(std::vector<uint8_t> &packet, std::string *error) override {
        packet.clear();
        if (!socket_) { if (error) *error = "QUIC server socket is not open"; return PollResult::failed; }
        yuan::net::UdpDatagram datagram;
        const int received = socket_->receive(datagram, 64 * 1024);
        if (received < 0) return PollResult::idle;
        if (received == 0) return PollResult::closed;
        if (!conn_ && !create_connection(datagram, error)) return PollResult::failed;
        remote_addr_.sin_family = AF_INET;
        inet_pton(AF_INET, datagram.peer.get_ip().c_str(), &remote_addr_.sin_addr);
        remote_addr_.sin_port = htons(static_cast<uint16_t>(datagram.peer.get_port()));
        ngtcp2_path path{};
        path.local.addr = reinterpret_cast<sockaddr *>(&local_addr_);
        path.local.addrlen = sizeof(local_addr_);
        path.remote.addr = reinterpret_cast<sockaddr *>(&remote_addr_);
        path.remote.addrlen = sizeof(remote_addr_);
        path.user_data = this;
        path_ = path;
        remote_address_ = datagram.peer;
        const auto timestamp = static_cast<ngtcp2_tstamp>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        ngtcp2_pkt_info pi{};
        const int rv = ngtcp2_conn_read_pkt(conn_, &path, &pi, datagram.payload.data(),
                                            datagram.payload.size(), timestamp);
        if (rv != 0) {
            if (error) *error = std::string("ngtcp2 server read packet failed: ") + ngtcp2_strerror(rv);
            quic_log("server_read_failed", error ? *error : "");
            return PollResult::failed;
        }
        std::array<uint8_t, 4096> output{};
            ngtcp2_ssize written = 0;
            if (!pending_write_.empty()) {
                ngtcp2_vec vec{pending_write_.data(), pending_write_.size()};
                ngtcp2_ssize consumed = 0;
                written = ngtcp2_conn_writev_stream(conn_, &path, &pi, output.data(), output.size(),
                    &consumed, NGTCP2_WRITE_STREAM_FLAG_NONE, pending_stream_id_, &vec, 1, timestamp);
                if (written >= 0 && consumed > 0) pending_write_.erase(pending_write_.begin(), pending_write_.begin() + consumed);
            } else {
                written = ngtcp2_conn_write_pkt(conn_, &path, &pi, output.data(), output.size(), timestamp);
            }
        if (written < 0) {
            if (error) *error = "ngtcp2 server write packet failed";
            return PollResult::failed;
        }
        if (written > 0) {
            if (socket_->send_to(datagram.peer, output.data(), static_cast<std::size_t>(written)) != written) {
                if (error) *error = "QUIC server response send failed";
                return PollResult::failed;
            }
            packet.assign(output.begin(), output.begin() + written);
            return PollResult::received;
        }
        return PollResult::idle;
    }

    bool handshake_completed() const noexcept override {
        return conn_ && ngtcp2_conn_get_handshake_completed2(conn_) != 0;
    }
    bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error) override {
        if (!conn_ || !handshake_completed()) { if (error) *error = "QUIC handshake is not complete"; return false; }
        pending_stream_id_ = stream_id; pending_write_ = data;
        std::array<uint8_t, 4096> output{}; ngtcp2_pkt_info pi{}; ngtcp2_ssize consumed = 0;
        ngtcp2_vec vec{pending_write_.data(), pending_write_.size()};
        const auto timestamp = static_cast<ngtcp2_tstamp>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        const auto written = ngtcp2_conn_writev_stream(conn_, &path_, &pi, output.data(), output.size(),
            &consumed, NGTCP2_WRITE_STREAM_FLAG_NONE, pending_stream_id_, &vec, 1, timestamp);
        if (written <= 0 || socket_->send_to(remote_address_, output.data(), static_cast<size_t>(written)) != written) {
            if (error) *error = "QUIC stream write failed"; return false;
        }
        pending_write_.clear(); return true;
    }
    bool has_received_stream_data() const noexcept override { return !received_stream_data_.empty(); }
    int64_t received_stream_id() const noexcept override { return received_stream_id_; }
    const std::vector<uint8_t> &received_stream_data() const noexcept override { return received_stream_data_; }
    void clear_received_stream_data() noexcept override { received_stream_data_.clear(); received_stream_id_ = -1; }
    std::vector<StreamData> take_received_streams() override {
        std::vector<StreamData> result; result.swap(received_streams_); return result;
    }
    uint16_t local_port() const noexcept override { return local_port_; }
    void close() noexcept override {
        if (conn_) ngtcp2_conn_del(conn_);
        conn_ = nullptr;
        if (crypto_ctx_) ngtcp2_crypto_ossl_ctx_del(crypto_ctx_);
        crypto_ctx_ = nullptr;
        if (ssl_) SSL_free(ssl_);
        ssl_ = nullptr;
        if (ssl_ctx_) SSL_CTX_free(ssl_ctx_);
        ssl_ctx_ = nullptr;
        if (socket_) socket_->close();
        socket_.reset();
        local_port_ = 0;
    }

private:
    static ngtcp2_conn *get_conn(ngtcp2_crypto_conn_ref *ref) {
        return ref ? static_cast<ServerAdapter *>(ref->user_data)->conn_ : nullptr;
    }
    static int recv_crypto(ngtcp2_conn *conn, ngtcp2_encryption_level level,
                           uint64_t offset, const uint8_t *data, size_t len, void *user_data) {
        return ngtcp2_crypto_recv_crypto_data_cb(conn, level, offset, data, len, user_data);
    }
    static int recv_stream(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t,
                           const uint8_t *data, size_t len, void *user_data, void *) {
        auto *self = static_cast<ServerAdapter *>(user_data);
        quic_log("server_stream_received", "bytes=" + std::to_string(len));
        self->received_stream_id_ = stream_id;
        self->received_stream_data_.insert(self->received_stream_data_.end(), data, data + len);
        self->received_streams_.push_back(StreamData{stream_id, std::vector<uint8_t>(data, data + len)});
        return 0;
    }
    static int handshake_done(ngtcp2_conn *, void *user_data) {
        quic_log("server_handshake_completed");
        static_cast<ServerAdapter *>(user_data)->handshake_seen_ = true;
        return 0;
    }
    bool create_connection(const yuan::net::UdpDatagram &datagram, std::string *error) {
        ngtcp2_pkt_hd header{};
        if (ngtcp2_pkt_decode_hd_long(&header, datagram.payload.data(), datagram.payload.size()) < 0) {
            if (error) *error = "invalid QUIC Initial header";
            return false;
        }
        sockaddr_in remote{};
        remote.sin_family = AF_INET;
        inet_pton(AF_INET, datagram.peer.get_ip().c_str(), &remote.sin_addr);
        remote.sin_port = htons(static_cast<uint16_t>(datagram.peer.get_port()));
        local_addr_.sin_family = AF_INET;
        local_addr_.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        local_addr_.sin_port = htons(local_port_);
        ngtcp2_path path{};
        path.local.addr = reinterpret_cast<sockaddr *>(&local_addr_);
        path.local.addrlen = sizeof(local_addr_);
        path.remote.addr = reinterpret_cast<sockaddr *>(&remote);
        path.remote.addrlen = sizeof(remote);
        ngtcp2_cid server_scid{};
        server_scid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
        for (size_t i = 0; i < server_scid.datalen; ++i) server_scid.data[i] = static_cast<uint8_t>(0xa0 + i);
        ngtcp2_settings settings{}; ngtcp2_settings_default(&settings);
        settings.initial_ts = 0;
        ngtcp2_transport_params params{}; ngtcp2_transport_params_default(&params);
        params.initial_max_streams_bidi = 4;
        params.initial_max_stream_data_bidi_local = 64 * 1024;
        params.initial_max_stream_data_bidi_remote = 64 * 1024;
        params.initial_max_data = 256 * 1024;
        params.original_dcid = header.dcid;
        params.original_dcid_present = 1;
        ngtcp2_callbacks callbacks{};
        callbacks.recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
        callbacks.rand = &quic_rand;
        callbacks.get_new_connection_id2 = &quic_new_cid;
        callbacks.get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
        callbacks.recv_crypto_data = &recv_crypto;
        callbacks.recv_stream_data = &recv_stream;
        callbacks.handshake_completed = &handshake_done;
        callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
        callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
        callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
        callbacks.update_key = ngtcp2_crypto_update_key_cb;
        callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
        callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;
        const int rv = ngtcp2_conn_server_new(&conn_, &header.scid, &server_scid, &path,
                                              header.version, &callbacks, &settings, &params, nullptr, this);
        if (rv != 0) { if (error) *error = "ngtcp2_conn_server_new failed"; return false; }
        conn_ref_.get_conn = &ServerAdapter::get_conn;
        conn_ref_.user_data = this;
        ssl_ = SSL_new(ssl_ctx_);
        if (ssl_) SSL_set_accept_state(ssl_);
        SSL_set_app_data(ssl_, &conn_ref_);
        if (ngtcp2_crypto_ossl_ctx_new(&crypto_ctx_, ssl_) != 0 ||
            ngtcp2_crypto_ossl_configure_server_session(ssl_) != 0) {
            if (error) *error = "QUIC server TLS callback setup failed";
            return false;
        }
        ngtcp2_conn_set_tls_native_handle(conn_, crypto_ctx_);
        quic_log("server_connection_created");
        return true;
    }

    ServerOptions options_;
    std::unique_ptr<yuan::net::UdpSocket> socket_;
    uint16_t local_port_ = 0;
    sockaddr_in local_addr_{};
    sockaddr_in remote_addr_{};
    ngtcp2_path path_{};
    yuan::net::InetAddress remote_address_;
    SSL_CTX *ssl_ctx_ = nullptr;
    SSL *ssl_ = nullptr;
    ngtcp2_crypto_ossl_ctx *crypto_ctx_ = nullptr;
    ngtcp2_conn *conn_ = nullptr;
    ngtcp2_crypto_conn_ref conn_ref_{};
    int64_t pending_stream_id_ = -1;
    std::vector<uint8_t> pending_write_;
    int64_t received_stream_id_ = -1;
    std::vector<uint8_t> received_stream_data_;
    std::vector<StreamData> received_streams_;
    bool handshake_seen_ = false;
};
#endif
}

std::unique_ptr<Transport> make_transport() { return std::make_unique<Adapter>(); }
std::unique_ptr<Server> make_server() {
#if YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
    return std::make_unique<ServerAdapter>();
#else
    return {};
#endif
}

std::unique_ptr<ServerEndpoint> make_server_endpoint() {
    // The endpoint implementation is enabled only when the ngtcp2 backend is
    // available.  Until the connection demultiplexer is constructed, callers
    // must keep using the legacy single-connection facade above.
    return {};
}
}
