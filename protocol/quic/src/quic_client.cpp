#include "quic_internal.h"

#include <cstdlib>
#ifndef _WIN32
#include <unistd.h>
#endif

namespace yuan::net::quic
{

    ClientTransport::~ClientTransport()
    {
        close();
    }

    bool ClientTransport::configure(const Options &options, std::string *error)
    {
        if (options.server_name.empty() || options.port == 0) {
            if (error)
                *error = "QUIC server name and port are required";
            return false;
        }
        close();
        options_ = options;
        state_ = State::configured;
        return true;
    }

    bool ClientTransport::connect(std::string *error)
    {
        QuicUtils::log("connect_start", options_.server_name + ":" + std::to_string(options_.port));
        if (!open_socket(error)) {
            state_ = State::failed;
            phase_ = ConnectionPhase::failed;
            return false;
        }
        phase_ = ConnectionPhase::udp_ready;
        QuicUtils::log("udp_ready", "local_port=" + std::to_string(local_port_));
#if YUAN_QUIC_HAS_NGTCP2
        phase_ = ConnectionPhase::quic_initializing;
#if YUAN_QUIC_BACKEND_READY
        if (!init_tls_session(error)) {
            phase_ = ConnectionPhase::failed;
            state_ = State::failed;
            QuicUtils::log("tls_session_failed", error ? *error : "");
            return false;
        }
        QuicUtils::log("tls_session_ready");
        if (!init_ngtcp2_connection(error)) {
            phase_ = ConnectionPhase::failed;
            state_ = State::failed;
            QuicUtils::log("ngtcp2_connection_failed", error ? *error : "");
            return false;
        }
        QuicUtils::log("ngtcp2_connection_created");
        if (!send_initial_packet(error)) {
            phase_ = ConnectionPhase::failed;
            state_ = State::failed;
            QuicUtils::log("initial_send_failed", error ? *error : "");
            return false;
        }
        QuicUtils::log("initial_sent");
        phase_ = ConnectionPhase::handshaking;
        state_ = State::connecting;
        return true;
#else
        if (error)
            *error = "ngtcp2 library or OpenSSL QUIC backend is not linkable";
        QuicUtils::log("backend_unavailable", *error);
        phase_ = ConnectionPhase::failed;
        state_ = State::failed;
        return false;
#endif
#else
        if (error)
            *error = "ngtcp2 adapter is disabled";
        phase_ = ConnectionPhase::failed;
        state_ = State::failed;
        return false;
#endif
    }

    bool ClientTransport::open_stream(uint64_t &stream_id, std::string *error)
    {
#if YUAN_QUIC_BACKEND_READY
        if (!conn_ || !handshake_completed()) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        int64_t id = -1;
        if (ngtcp2_conn_open_bidi_stream(conn_, &id, nullptr) != 0) {
            if (error)
                *error = "QUIC bidirectional stream open failed";
            return false;
        }
        stream_id_ = id;
        stream_id = static_cast<uint64_t>(id);
        return true;
#else
        (void)stream_id;
        if (error)
            *error = "QUIC backend unavailable";
        return false;
#endif
    }

    bool ClientTransport::write(uint64_t stream_id, const std::vector<uint8_t> &data, std::string *error)
    {
#if YUAN_QUIC_BACKEND_READY
        if (!conn_ || !handshake_completed()) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        pending_stream_id_ = static_cast<int64_t>(stream_id);
        pending_write_ = data;
        ngtcp2_conn_extend_max_streams_bidi(conn_, 4);
        return QuicUtils::write_stream_packet(conn_, &path_, *socket_, remote_address_, pending_stream_id_,
                                              pending_write_, error);
#else
        (void)stream_id;
        (void)data;
        if (error)
            *error = "QUIC backend unavailable";
        return false;
#endif
    }

    State ClientTransport::state() const noexcept
    {
        return state_;
    }

    Backend ClientTransport::backend() const noexcept
    {
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        return Backend::ngtcp2_openssl;
#elif YUAN_QUIC_HAS_NGTCP2
        return Backend::ngtcp2_core;
#else
        return Backend::none;
#endif
    }

    PollResult ClientTransport::poll(std::vector<uint8_t> &packet, std::string *error)
    {
        packet.clear();
        if (!socket_) {
            if (error)
                *error = "QUIC UDP socket is not open";
            return PollResult::failed;
        }
        yuan::net::UdpDatagram datagram;
        const int received = socket_->receive(datagram, 2048);
        if (received < 0)
            return PollResult::idle;
        if (received == 0)
            return PollResult::closed;
#if YUAN_QUIC_BACKEND_READY
        if (conn_) {
            sockaddr_in remote =
                QuicUtils::make_ipv4_addr(datagram.peer.get_ip(), static_cast<uint16_t>(datagram.peer.get_port()));
            ngtcp2_path path = QuicUtils::make_path(local_addr_, remote, this);
            ngtcp2_pkt_info pi{};
            const int read_rv = ngtcp2_conn_read_pkt(conn_, &path, &pi, datagram.payload.data(),
                                                     datagram.payload.size(), QuicUtils::now_ns());
            if (read_rv != 0) {
                if (error) {
                    *error = std::string("ngtcp2 client read packet failed: ") + ngtcp2_strerror(read_rv);
                }
                QuicUtils::log("read_failed", error ? *error : "");
                return PollResult::failed;
            }
            return QuicUtils::flush_poll_response(conn_, &path, *socket_, datagram.peer, pending_stream_id_,
                                                  pending_write_, packet, false, "client", error);
        }
#endif
        packet = std::move(datagram.payload);
        return PollResult::received;
    }

    bool ClientTransport::handshake_completed() const noexcept
    {
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        return conn_ && ngtcp2_conn_get_handshake_completed2(conn_) != 0;
#else
        return false;
#endif
    }

    bool ClientTransport::has_received_stream_data() const noexcept
    {
#if YUAN_QUIC_BACKEND_READY
        return inbox_.has_data();
#else
        return false;
#endif
    }

    int64_t ClientTransport::received_stream_id() const noexcept
    {
#if YUAN_QUIC_BACKEND_READY
        return inbox_.last_stream_id();
#else
        return -1;
#endif
    }

    const std::vector<uint8_t> &ClientTransport::received_stream_data() const noexcept
    {
#if YUAN_QUIC_BACKEND_READY
        return inbox_.last_data();
#else
        static const std::vector<uint8_t> empty;
        return empty;
#endif
    }

    void ClientTransport::clear_received_stream_data() noexcept
    {
#if YUAN_QUIC_BACKEND_READY
        inbox_.clear_legacy();
#endif
    }

    std::vector<StreamData> ClientTransport::take_received_streams()
    {
#if YUAN_QUIC_BACKEND_READY
        return inbox_.take_all();
#else
        return {};
#endif
    }

    bool ClientTransport::build_initial_packet(std::vector<uint8_t> &packet, std::string *error)
    {
        packet.clear();
        if (phase_ != ConnectionPhase::quic_initializing && phase_ != ConnectionPhase::handshaking) {
            if (error)
                *error = "QUIC connection is not initializing";
            return false;
        }
#if YUAN_QUIC_BACKEND_READY
        if (!conn_) {
            if (error)
                *error = "ngtcp2 connection is not initialized";
            return false;
        }
        std::array<uint8_t, 2048> buffer{};
        ngtcp2_pkt_info packet_info{};
        const ngtcp2_ssize written =
            ngtcp2_conn_write_pkt(conn_, &path_, &packet_info, buffer.data(), buffer.size(), QuicUtils::now_ns());
        if (written < 0) {
            if (error) {
                *error = std::string("ngtcp2_conn_write_pkt failed: ") + ngtcp2_strerror(static_cast<int>(written));
            }
            return false;
        }
        packet.assign(buffer.begin(), buffer.begin() + written);
        return !packet.empty();
#else
        if (error)
            *error = "QUIC Initial packet unavailable without linkable ngtcp2 and TLS backend";
        phase_ = ConnectionPhase::failed;
        state_ = State::failed;
        return false;
#endif
    }

    bool ClientTransport::send_initial_packet(std::string *error)
    {
        std::vector<uint8_t> packet;
        if (!build_initial_packet(packet, error))
            return false;
        if (packet.empty()) {
            if (error)
                *error = "ngtcp2 produced no Initial packet";
            return false;
        }
        if (!socket_ ||
            socket_->send_to(remote_address_, packet.data(), packet.size()) != static_cast<int>(packet.size())) {
            if (error)
                *error = "QUIC Initial packet send failed";
            return false;
        }
        return true;
    }

    uint16_t ClientTransport::local_port() const noexcept
    {
        return local_port_;
    }
    int ClientTransport::native_handle() const noexcept
    {
        return socket_ ? socket_->native_handle() : -1;
    }
    ConnectionPhase ClientTransport::connection_phase() const noexcept
    {
        return phase_;
    }
    bool ClientTransport::tls_session_ready() const noexcept
    {
        return tls_ready_;
    }

    void ClientTransport::close() noexcept
    {
        if (socket_)
            socket_->close();
        socket_.reset();
        local_port_ = 0;
        state_ = State::disabled;
        phase_ = ConnectionPhase::idle;
        tls_ready_ = false;
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        if (conn_)
            ngtcp2_conn_del(conn_);
        conn_ = nullptr;
        if (crypto_ctx_)
            ngtcp2_crypto_ossl_ctx_del(crypto_ctx_);
        crypto_ctx_ = nullptr;
        if (ssl_)
            SSL_free(ssl_);
        ssl_ = nullptr;
        if (ssl_ctx_)
            SSL_CTX_free(ssl_ctx_);
        ssl_ctx_ = nullptr;
        inbox_.clear_all();
#endif
    }

#if YUAN_QUIC_HAS_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
    ngtcp2_conn *ClientTransport::get_conn(ngtcp2_crypto_conn_ref *ref)
    {
        return ref ? static_cast<ClientTransport *>(ref->user_data)->conn_ : nullptr;
    }

    int ClientTransport::recv_stream_data_cb(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t, const uint8_t *data,
                                             size_t len, void *user_data, void *)
    {
        static_cast<ClientTransport *>(user_data)->inbox_.push(stream_id, data, len);
        return 0;
    }

    bool ClientTransport::init_ngtcp2_connection(std::string *error)
    {
        ngtcp2_cid dcid{}, scid{};
        dcid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
        scid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
        QuicUtils::rand_cb(dcid.data, dcid.datalen, nullptr);
        QuicUtils::rand_cb(scid.data, scid.datalen, nullptr);

        local_addr_ = QuicUtils::make_loopback_addr(local_port_);
        remote_addr_ = QuicUtils::make_loopback_addr(options_.port);
        remote_address_ = yuan::net::InetAddress{"127.0.0.1", options_.port};
        path_ = QuicUtils::make_path(local_addr_, remote_addr_, this);

        ngtcp2_settings settings{};
        ngtcp2_settings_default(&settings);
        settings.initial_ts = 0;
        ngtcp2_transport_params params = QuicUtils::default_transport_params();

        conn_ref_.get_conn = &ClientTransport::get_conn;
        conn_ref_.user_data = this;
        SSL_set_app_data(ssl_, &conn_ref_);

        ngtcp2_callbacks callbacks{};
        callbacks.client_initial = ngtcp2_crypto_client_initial_cb;
        callbacks.rand = &QuicUtils::rand_cb;
        callbacks.get_new_connection_id2 = &QuicUtils::new_cid_cb;
        callbacks.get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
        callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
        callbacks.recv_stream_data = &ClientTransport::recv_stream_data_cb;
        callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
        callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
        callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
        callbacks.recv_retry = ngtcp2_crypto_recv_retry_cb;
        callbacks.update_key = ngtcp2_crypto_update_key_cb;
        callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
        callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;

        const int rv = ngtcp2_conn_client_new(&conn_, &dcid, &scid, &path_, NGTCP2_PROTO_VER_V1, &callbacks, &settings,
                                              &params, nullptr, this);
        if (rv != 0 || !conn_) {
            if (error)
                *error = "ngtcp2_conn_client_new failed";
            return false;
        }
        ngtcp2_conn_set_tls_native_handle(conn_, crypto_ctx_);
        return true;
    }
#endif

    bool ClientTransport::init_tls_session(std::string *error)
    {
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        OPENSSL_init_ssl(0, nullptr);
        ssl_ctx_ = SSL_CTX_new(TLS_client_method());
        if (!ssl_ctx_) {
            if (error)
                *error = "QUIC TLS SSL_CTX creation failed";
            return false;
        }
        SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_3_VERSION);
        if (options_.verify_peer) {
            SSL_CTX_set_verify(ssl_ctx_, SSL_VERIFY_PEER, nullptr);
            bool loaded = false;
            if (!options_.trust_store.empty()) {
                loaded = SSL_CTX_load_verify_locations(ssl_ctx_, options_.trust_store.c_str(), nullptr) == 1;
            } else {
                loaded = SSL_CTX_set_default_verify_paths(ssl_ctx_) == 1;
#ifdef _WIN32
                HCERTSTORE sys_store = CertOpenSystemStoreA(0, "ROOT");
                if (sys_store) {
                    X509_STORE *x509_store = SSL_CTX_get_cert_store(ssl_ctx_);
                    PCCERT_CONTEXT cert_ctx = nullptr;
                    std::size_t added = 0;
                    while ((cert_ctx = CertEnumCertificatesInStore(sys_store, cert_ctx)) != nullptr) {
                        const unsigned char *der = cert_ctx->pbCertEncoded;
                        X509 *x509 = d2i_X509(nullptr, &der, static_cast<long>(cert_ctx->cbCertEncoded));
                        if (x509) {
                            if (x509_store && X509_STORE_add_cert(x509_store, x509) == 1) {
                                ++added;
                            }
                            X509_free(x509);
                        }
                    }
                    CertCloseStore(sys_store, 0);
                    if (added > 0)
                        loaded = true;
                }
#else
                const char *env_file = std::getenv("SSL_CERT_FILE");
                const char *env_dir = std::getenv("SSL_CERT_DIR");
                const bool has_env_override = (env_file && env_file[0] != '\0') || (env_dir && env_dir[0] != '\0');
                if (!has_env_override) {
                    static constexpr const char *kSystemCaFiles[] = {
                        "/etc/ssl/certs/ca-certificates.crt",
                        "/etc/pki/tls/certs/ca-bundle.crt",
                        "/etc/ssl/ca-bundle.pem",
                        "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
                        "/etc/ssl/cert.pem",
                    };
                    bool file_loaded = false;
                    for (const char *path : kSystemCaFiles) {
                        if (::access(path, R_OK) == 0 && SSL_CTX_load_verify_locations(ssl_ctx_, path, nullptr) == 1) {
                            file_loaded = true;
                            loaded = true;
                            break;
                        }
                    }
                    if (!file_loaded && ::access("/etc/ssl/certs", R_OK | X_OK) == 0 &&
                        SSL_CTX_load_verify_locations(ssl_ctx_, nullptr, "/etc/ssl/certs") == 1) {
                        loaded = true;
                    }
                    ERR_clear_error();
                }
#endif
            }
            if (!loaded) {
                if (error)
                    *error = "QUIC TLS trust store initialization failed";
                return false;
            }
        } else {
            SSL_CTX_set_verify(ssl_ctx_, SSL_VERIFY_NONE, nullptr);
        }
        ssl_ = SSL_new(ssl_ctx_);
        if (!ssl_) {
            if (error)
                *error = "QUIC TLS SSL creation failed";
            return false;
        }
        if (!options_.server_name.empty()) {
            if (SSL_set_tlsext_host_name(ssl_, options_.server_name.c_str()) != 1) {
                if (error)
                    *error = "QUIC TLS SNI setup failed";
                return false;
            }
            if (options_.verify_peer &&
                X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl_), options_.server_name.c_str(), 0) != 1) {
                if (error)
                    *error = "QUIC TLS hostname verification initialization failed";
                return false;
            }
        }
        if (ngtcp2_crypto_ossl_ctx_new(&crypto_ctx_, ssl_) != 0 ||
            ngtcp2_crypto_ossl_configure_client_session(ssl_) != 0) {
            if (error)
                *error = "QUIC TLS callback setup failed";
            return false;
        }
        SSL_set_connect_state(ssl_);
        tls_ready_ = true;
        return true;
#else
        (void)error;
        return false;
#endif
    }

    bool ClientTransport::open_socket(std::string *error)
    {
        socket_ = std::make_unique<yuan::net::UdpSocket>(yuan::net::InetAddress{"0.0.0.0", options_.local_port});
        if (!socket_->bind() || !socket_->set_nonblocking(true)) {
            if (error)
                *error = "QUIC UDP socket setup failed";
            close();
            return false;
        }
        local_port_ = socket_->local_port();
        return true;
    }

} // namespace yuan::net::quic
