#include "quic_internal.h"
#if YUAN_QUIC_BACKEND_READY
#include "p2p_tls_credentials.h"
#endif

namespace yuan::net::quic
{

#if YUAN_QUIC_BACKEND_READY
    namespace
    {
        bool valid_credentials(const ServerOptions &options)
        {
            if (options.certificate_file.empty() && options.private_key_file.empty())
                return options.p2p_mode;
            return !options.certificate_file.empty() && !options.private_key_file.empty();
        }

        bool use_credentials(SSL_CTX *context, const ServerOptions &options)
        {
            if (options.certificate_file.empty())
                return options.p2p_mode && use_ephemeral_p2p_certificate(context);
            return SSL_CTX_use_certificate_file(context, options.certificate_file.c_str(), SSL_FILETYPE_PEM) == 1 &&
                   SSL_CTX_use_PrivateKey_file(context, options.private_key_file.c_str(), SSL_FILETYPE_PEM) == 1 &&
                   SSL_CTX_check_private_key(context) == 1;
        }

        // OpenSSL skips the selection callback if ClientHello omits ALPN.
        int require_alpn(SSL *ssl, int *alert, void *)
        {
            const unsigned char *extension = nullptr;
            size_t size = 0;
            if (SSL_client_hello_get0_ext(ssl, TLSEXT_TYPE_application_layer_protocol_negotiation,
                                          &extension, &size) == 1 && size > 2)
                return SSL_CLIENT_HELLO_SUCCESS;
            *alert = SSL_AD_NO_APPLICATION_PROTOCOL;
            return SSL_CLIENT_HELLO_ERROR;
        }

        int select_alpn(SSL *, const unsigned char **out, unsigned char *out_len,
                        const unsigned char *input, unsigned int input_len, void *arg)
        {
            const auto *expected = static_cast<const std::string *>(arg);
            const unsigned char *cursor = input;
            const unsigned char *end = input + input_len;
            while (cursor < end) {
                const unsigned int length = *cursor++;
                if (!length || length > end - cursor)
                    break;
                if (expected && length == expected->size() &&
                    std::memcmp(cursor, expected->data(), length) == 0) {
                    *out = cursor;
                    *out_len = static_cast<unsigned char>(length);
                    return SSL_TLSEXT_ERR_OK;
                }
                cursor += length;
            }
            return SSL_TLSEXT_ERR_ALERT_FATAL;
        }
    }
#endif

#if YUAN_QUIC_BACKEND_READY
    SingleServer::~SingleServer()
    {
        close();
    }

    bool SingleServer::configure(const ServerOptions &options, std::string *error)
    {
        close();
        if (options.alpn.empty() || options.alpn.size() > 255 || (options.p2p_mode && options.alpn != "p2pdev/2")) {
            if (error)
                *error = "P2P QUIC requires ALPN p2pdev/2";
            return false;
        }
        if (!valid_credentials(options)) {
            if (error)
                *error = "QUIC server certificate and private key are required";
            return false;
        }
        options_ = options;
        return true;
    }

    bool SingleServer::listen(std::string *error)
    {
        socket_ = std::make_unique<yuan::net::UdpSocket>(yuan::net::InetAddress{"0.0.0.0", options_.port});
        if (!socket_->bind() || !socket_->set_nonblocking(true)) {
            if (error)
                *error = "QUIC server UDP socket setup failed";
            close();
            return false;
        }
        QuicUtils::request_udp_send_buffer(*socket_);
        local_port_ = socket_->local_port();
        OPENSSL_init_ssl(0, nullptr);
        ssl_ctx_ = SSL_CTX_new(TLS_server_method());
        if (!ssl_ctx_ || SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_3_VERSION) != 1 ||
            !use_credentials(ssl_ctx_, options_)) {
            if (error)
                *error = "QUIC server TLS certificate initialization failed";
            close();
            return false;
        }
        SSL_CTX_set_alpn_select_cb(ssl_ctx_, &select_alpn, &options_.alpn);
        if (options_.p2p_mode)
            SSL_CTX_set_client_hello_cb(ssl_ctx_, require_alpn, nullptr);
        QuicUtils::log("server_listening", "local_port=" + std::to_string(local_port_));
        return true;
    }

    PollResult SingleServer::poll(std::vector<uint8_t> &packet, std::string *error)
    {
        packet.clear();
        if (!socket_) {
            if (error)
                *error = "QUIC server socket is not open";
            return PollResult::failed;
        }
        yuan::net::UdpDatagram datagram;
        const int received = measure<TimingStage::udp_recv>([&] { return socket_->receive(datagram, 64 * 1024); });
        if (received <= 0 && conn_)
            return QuicUtils::flush_poll_response(conn_, &path_, *socket_, remote_address_, outbox_, &packet,
                                                  true, "server", error);
        if (received <= 0)
            return PollResult::idle;
        if (!conn_ && !create_connection(datagram, error))
            return PollResult::failed;

        remote_addr_ = QuicUtils::make_sockaddr(datagram.peer);
        path_ = QuicUtils::make_path(local_addr_, remote_addr_, this);
        remote_address_ = datagram.peer;

        ngtcp2_pkt_info pi{};
        const int rv = measure<TimingStage::read_packet>([&] {
            return ngtcp2_conn_read_pkt(conn_, &path_, &pi, datagram.payload.data(), datagram.payload.size(), QuicUtils::now_ns());
        }, datagram.payload.size());
        if (rv != 0) {
            if (error) {
                *error = std::string("ngtcp2 server read packet failed: ") + ngtcp2_strerror(rv);
                const int tls_error = ngtcp2_conn_get_tls_error2(conn_);
                if (tls_error)
                    *error += " tls=" + std::to_string(tls_error);
                if (const auto openssl_error = ERR_get_error()) {
                    char detail[256]{};
                    ERR_error_string_n(openssl_error, detail, sizeof(detail));
                    *error += " openssl=" + std::string(detail);
                }
                *error += " bytes=" + std::to_string(datagram.payload.size());
                *error += " first=" + std::to_string(datagram.payload.front());
                ngtcp2_pkt_hd header{};
                const auto header_size = ngtcp2_pkt_decode_hd_long(
                    &header, datagram.payload.data(), datagram.payload.size());
                if (header_size >= 0)
                    *error += " long_type=" + std::to_string(static_cast<unsigned>(header.type)) +
                        " dcid_len=" + std::to_string(header.dcid.datalen) +
                        " scid_len=" + std::to_string(header.scid.datalen);
            }
            QuicUtils::log("server_read_failed", error ? *error : "");
            return PollResult::failed;
        }
        return QuicUtils::flush_poll_response(conn_, &path_, *socket_, datagram.peer, outbox_, &packet, true, "server", error);
    }

    bool SingleServer::handshake_completed() const noexcept
    {
        return conn_ && ngtcp2_conn_get_handshake_completed2(conn_) != 0;
    }

    bool SingleServer::write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error)
    {
        if (!conn_ || !handshake_completed()) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        return QuicUtils::send(conn_, &path_, *socket_, remote_address_, outbox_, stream_id, data, false, error);
    }

    bool SingleServer::half_close_stream(int64_t stream_id, std::string *error)
    {
        if (!conn_ || !handshake_completed()) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        return QuicUtils::send(conn_, &path_, *socket_, remote_address_, outbox_, stream_id, {}, true, error);
    }

    bool SingleServer::reset_stream(int64_t stream_id, uint64_t app_error_code,
                                    std::string *error)
    {
        if (!conn_ || !handshake_completed()) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        if (ngtcp2_conn_shutdown_stream(conn_, 0, stream_id, app_error_code) != 0) {
            if (error)
                *error = "QUIC stream reset failed";
            return false;
        }
        outbox_.cancel(stream_id);
        return true;
    }

    bool SingleServer::has_received_stream_data() const noexcept
    {
        return inbox_.has_data();
    }
    int64_t SingleServer::received_stream_id() const noexcept
    {
        return inbox_.last_stream_id();
    }
    const std::vector<uint8_t> &SingleServer::received_stream_data() const noexcept
    {
        return inbox_.last_data();
    }
    void SingleServer::clear_received_stream_data() noexcept
    {
        inbox_.clear_legacy();
    }
    std::vector<StreamData> SingleServer::take_received_streams()
    {
        return inbox_.consume(conn_);
    }
    DatagramResult SingleServer::send_datagram(const std::vector<uint8_t> &payload)
    {
        if (!options_.enable_datagrams)
            return DatagramResult::unsupported;
        if (!socket_ || !handshake_completed())
            return DatagramResult::failed;
        return QuicUtils::send_datagram(conn_, path_, *socket_, remote_address_, payload, outbox_);
    }

    std::vector<std::vector<uint8_t>> SingleServer::take_received_datagrams()
    {
        return inbox_.take_datagrams();
    }

    uint16_t SingleServer::local_port() const noexcept
    {
        return local_port_;
    }
    int SingleServer::native_handle() const noexcept
    {
        return socket_ ? socket_->native_handle() : -1;
    }

    void SingleServer::close() noexcept
    {
        if (conn_)
            ngtcp2_conn_del(conn_);
        conn_ = nullptr;
        if (crypto_ctx_)
            ngtcp2_crypto_ossl_ctx_del(crypto_ctx_);
        crypto_ctx_ = nullptr;
        if (ssl_) {
            SSL_set_app_data(ssl_, nullptr);
            SSL_free(ssl_);
        }
        ssl_ = nullptr;
        if (ssl_ctx_)
            SSL_CTX_free(ssl_ctx_);
        ssl_ctx_ = nullptr;
        if (socket_)
            socket_->close();
        socket_.reset();
        inbox_.clear_all();
        outbox_ = {};
        local_port_ = 0;
    }

    ngtcp2_conn *SingleServer::get_conn(ngtcp2_crypto_conn_ref *ref)
    {
        return ref ? static_cast<SingleServer *>(ref->user_data)->conn_ : nullptr;
    }

    int SingleServer::recv_stream(ngtcp2_conn *, uint32_t flags, int64_t stream_id, uint64_t offset, const uint8_t *data, size_t len,
                                  void *user_data, void *)
    {
        auto *self = static_cast<SingleServer *>(user_data);
        QuicUtils::log("server_stream_received", "bytes=" + std::to_string(len));
        self->inbox_.push(stream_id, offset, data, len, flags & NGTCP2_STREAM_DATA_FLAG_FIN);
        return 0;
    }

    int SingleServer::handshake_done(ngtcp2_conn *, void *)
    {
        QuicUtils::log("server_handshake_completed");
        return 0;
    }

    bool SingleServer::create_connection(const yuan::net::UdpDatagram &datagram, std::string *error)
    {
        ngtcp2_pkt_hd header{};
        if (ngtcp2_pkt_decode_hd_long(&header, datagram.payload.data(), datagram.payload.size()) < 0) {
            if (error)
                *error = "invalid QUIC Initial header";
            return false;
        }
        sockaddr_storage remote = QuicUtils::make_sockaddr(datagram.peer);
        local_addr_ = QuicUtils::make_sockaddr(socket_->local_address());
        ngtcp2_path path = QuicUtils::make_path(local_addr_, remote);

        ngtcp2_cid server_scid{};
        server_scid.datalen = QuicUtils::kServerCidLen;
        QuicUtils::rand_cb(server_scid.data, server_scid.datalen, nullptr);

        ngtcp2_settings settings{};
        ngtcp2_settings_default(&settings);
        settings.initial_ts = QuicUtils::now_ns();
        settings.ack_thresh = 10;
        ngtcp2_transport_params params = QuicUtils::default_transport_params();
        if (options_.initial_peer_bidi_streams)
            params.initial_max_streams_bidi = options_.initial_peer_bidi_streams;
        params.original_dcid = header.dcid;
        params.original_dcid_present = 1;

        ngtcp2_callbacks callbacks{};
        callbacks.recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
        callbacks.rand = &QuicUtils::rand_cb;
        callbacks.get_new_connection_id2 = &QuicUtils::new_cid_cb;
        callbacks.get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
        callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
        callbacks.recv_stream_data = &SingleServer::recv_stream;
        QuicUtils::stream_callbacks<SingleServer>(callbacks);
        QuicUtils::configure_datagrams<SingleServer>(options_.enable_datagrams, params, callbacks);
        callbacks.handshake_completed = &SingleServer::handshake_done;
        QuicUtils::configure_crypto_callbacks(callbacks);
        callbacks.update_key = ngtcp2_crypto_update_key_cb;
        callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
        callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;

        const int rv = ngtcp2_conn_server_new(&conn_, &header.scid, &server_scid, &path, header.version, &callbacks,
                                              &settings, &params, nullptr, this);
        if (rv != 0) {
            if (error)
                *error = "ngtcp2_conn_server_new failed";
            return false;
        }

        conn_ref_.get_conn = &SingleServer::get_conn;
        conn_ref_.user_data = this;
        ssl_ = SSL_new(ssl_ctx_);
        if (!ssl_) {
            if (error)
                *error = "QUIC server TLS session creation failed";
            return false;
        }
        SSL_set_accept_state(ssl_);
        SSL_set_app_data(ssl_, &conn_ref_);
        if (ngtcp2_crypto_ossl_ctx_new(&crypto_ctx_, ssl_) != 0 ||
            ngtcp2_crypto_ossl_configure_server_session(ssl_) != 0) {
            if (error)
                *error = "QUIC server TLS callback setup failed";
            return false;
        }
        ngtcp2_conn_set_tls_native_handle(conn_, crypto_ctx_);
        QuicUtils::log("server_connection_created");
        return true;
    }

    // --- MultiServerConnection ---

    MultiServerConnection::MultiServerConnection(uint64_t id, yuan::net::UdpSocket *socket, std::mutex *send_mutex,
                                                 SSL_CTX *ssl_ctx, uint16_t local_port, CidRegisterFn register_cid)
        : id_(id), socket_(socket), send_mutex_(send_mutex), ssl_ctx_(ssl_ctx), local_port_(local_port),
          register_cid_(std::move(register_cid))
    {
    }

    MultiServerConnection::~MultiServerConnection()
    {
        close();
    }

    bool MultiServerConnection::initialize(const ngtcp2_pkt_hd &initial_header, const yuan::net::InetAddress &peer,
                                           ngtcp2_cid &server_scid_out, const ServerOptions &options, std::string *error)
    {
        std::lock_guard lock(mutex_);
        datagrams_enabled_ = options.enable_datagrams;
        remote_address_ = peer;
        local_addr_ = QuicUtils::make_sockaddr(socket_->local_address());
        remote_addr_ = QuicUtils::make_sockaddr(peer);
        path_ = QuicUtils::make_path(local_addr_, remote_addr_, this);

        server_scid_out = {};
        server_scid_out.datalen = QuicUtils::kServerCidLen;
        QuicUtils::rand_cb(server_scid_out.data, server_scid_out.datalen, nullptr);

        ngtcp2_settings settings{};
        ngtcp2_settings_default(&settings);
        settings.initial_ts = QuicUtils::now_ns();
        settings.ack_thresh = 10;
        ngtcp2_transport_params params = QuicUtils::default_transport_params();
        params.original_dcid = initial_header.dcid;
        if (options.p2p_mode) {
            params.initial_max_streams_bidi = 1024;
            params.max_idle_timeout = QuicUtils::p2p_idle_timeout;
        }
        if (options.initial_peer_bidi_streams)
            params.initial_max_streams_bidi = options.initial_peer_bidi_streams;
        params.original_dcid_present = 1;

        ngtcp2_callbacks callbacks{};
        callbacks.recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
        callbacks.rand = &QuicUtils::rand_cb;
        callbacks.get_new_connection_id2 = &MultiServerConnection::new_cid_cb;
        callbacks.get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
        callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
        callbacks.recv_stream_data = &MultiServerConnection::recv_stream;
        QuicUtils::stream_callbacks<MultiServerConnection>(callbacks);
        QuicUtils::configure_datagrams<MultiServerConnection>(datagrams_enabled_, params, callbacks);
        callbacks.handshake_completed = &MultiServerConnection::handshake_done;
        QuicUtils::configure_crypto_callbacks(callbacks);
        callbacks.update_key = ngtcp2_crypto_update_key_cb;
        callbacks.delete_crypto_aead_ctx = ngtcp2_crypto_delete_crypto_aead_ctx_cb;
        callbacks.delete_crypto_cipher_ctx = ngtcp2_crypto_delete_crypto_cipher_ctx_cb;

        const int rv = ngtcp2_conn_server_new(&conn_, &initial_header.scid, &server_scid_out, &path_,
                                              initial_header.version, &callbacks, &settings, &params, nullptr, this);
        if (rv != 0 || !conn_) {
            if (error)
                *error = "ngtcp2_conn_server_new failed";
            return false;
        }

        conn_ref_.get_conn = &MultiServerConnection::get_conn;
        conn_ref_.user_data = this;
        ssl_ = SSL_new(ssl_ctx_);
        if (!ssl_) {
            if (error)
                *error = "QUIC server SSL creation failed";
            return false;
        }
        SSL_set_accept_state(ssl_);
        SSL_set_app_data(ssl_, &conn_ref_);
        if (ngtcp2_crypto_ossl_ctx_new(&crypto_ctx_, ssl_) != 0 ||
            ngtcp2_crypto_ossl_configure_server_session(ssl_) != 0) {
            if (error)
                *error = "QUIC server TLS callback setup failed";
            return false;
        }
        ngtcp2_conn_set_tls_native_handle(conn_, crypto_ctx_);
        if (options.p2p_mode)
            ngtcp2_conn_set_keep_alive_timeout(conn_, QuicUtils::p2p_keep_alive);
        QuicUtils::log("endpoint_connection_created", "id=" + std::to_string(id_));
        return true;
    }

    PollResult MultiServerConnection::handle_datagram(const yuan::net::UdpDatagram &datagram, std::string *error)
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !conn_ || !socket_)
            return PollResult::closed;

        remote_address_ = datagram.peer;
        remote_addr_ = QuicUtils::make_sockaddr(datagram.peer);
        path_ = QuicUtils::make_path(local_addr_, remote_addr_, this);

        ngtcp2_pkt_info pi{};
        const int rv = measure<TimingStage::read_packet>([&] {
            return ngtcp2_conn_read_pkt(conn_, &path_, &pi, datagram.payload.data(), datagram.payload.size(), QuicUtils::now_ns());
        }, datagram.payload.size());
        if (rv == NGTCP2_ERR_DRAINING) {
            closed_by_peer_ = true;
            return PollResult::closed;
        }
        if (rv != 0) {
            if (error) {
                *error = std::string("ngtcp2 server read packet failed: ") + ngtcp2_strerror(rv);
                const int tls_error = ngtcp2_conn_get_tls_error2(conn_);
                if (tls_error)
                    *error += " tls=" + std::to_string(tls_error);
                if (const auto openssl_error = ERR_get_error()) {
                    char detail[256]{};
                    ERR_error_string_n(openssl_error, detail, sizeof(detail));
                    *error += " openssl=" + std::string(detail);
                }
                *error += " bytes=" + std::to_string(datagram.payload.size());
                *error += " first=" + std::to_string(datagram.payload.front());
                ngtcp2_pkt_hd header{};
                const auto header_size = ngtcp2_pkt_decode_hd_long(
                    &header, datagram.payload.data(), datagram.payload.size());
                if (header_size >= 0)
                    *error += " long_type=" + std::to_string(static_cast<unsigned>(header.type)) +
                        " dcid_len=" + std::to_string(header.dcid.datalen) +
                        " scid_len=" + std::to_string(header.scid.datalen);
            }
            if (error && ngtcp2_conn_get_tls_alert2(conn_) == SSL_AD_NO_APPLICATION_PROTOCOL)
                *error = "QUIC TLS ALPN mismatch";
            QuicUtils::log("endpoint_read_failed", "id=" + std::to_string(id_) + " err=" + (error ? *error : "") +
                " bytes=" + std::to_string(datagram.payload.size()));
            return PollResult::failed;
        }
        return QuicUtils::flush_poll_response(conn_, &path_, *socket_, datagram.peer, outbox_, nullptr,
                                              true, "server", error, send_mutex_);
    }

    bool MultiServerConnection::closed() const noexcept
    {
        return closed_.load();
    }

    uint64_t MultiServerConnection::connection_id() const noexcept
    {
        return id_;
    }

    PollResult MultiServerConnection::poll(std::vector<uint8_t> &packet, std::string *error)
    {
        packet.clear();
        std::lock_guard lock(mutex_);
        if (closed_by_peer_) {
            if (error)
                *error = "QUIC peer closed the connection";
            return PollResult::closed;
        }
        if (closed_ || !conn_ || !socket_)
            return PollResult::closed;
        return QuicUtils::flush_poll_response(conn_, &path_, *socket_, remote_address_, outbox_, &packet,
                                              true, "server", error, send_mutex_);
    }

    bool MultiServerConnection::channel_binding(std::string_view protocol, ChannelBinding &out) const
    {
        std::lock_guard lock(mutex_);
        return !closed_ && conn_ && ngtcp2_conn_get_handshake_completed2(conn_) &&
               QuicUtils::channel_binding(ssl_, protocol, out);
    }

    bool MultiServerConnection::handshake_completed() const noexcept
    {
        std::lock_guard lock(mutex_);
        return !closed_ && conn_ && ngtcp2_conn_get_handshake_completed2(conn_) != 0;
    }

    bool MultiServerConnection::open_stream(uint64_t &stream_id, std::string *error)
    {
        std::lock_guard lock(mutex_);
        int64_t id = -1;
        if (closed_ || !conn_ || !ngtcp2_conn_get_handshake_completed2(conn_) ||
            ngtcp2_conn_open_bidi_stream(conn_, &id, nullptr) != 0) {
            if (error)
                *error = "QUIC server bidirectional stream open failed";
            return false;
        }
        stream_id = static_cast<uint64_t>(id);
        return true;
    }

    std::size_t MultiServerConnection::write_capacity(uint64_t id) const noexcept
    {
        std::lock_guard lock(mutex_);
        return conn_ ? outbox_.write_capacity(id) : 0;
    }

    bool MultiServerConnection::write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error)
    {
        return write_bytes(stream_id, data, error);
    }

    bool MultiServerConnection::write_bytes(int64_t stream_id, std::span<const uint8_t> data, std::string *error)
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !conn_ || !socket_ || ngtcp2_conn_get_handshake_completed2(conn_) == 0) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        return QuicUtils::send(conn_, &path_, *socket_, remote_address_, outbox_, stream_id, data, false, error, send_mutex_);
    }

    bool MultiServerConnection::half_close_stream(int64_t stream_id, std::string *error)
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !conn_ || !socket_ || ngtcp2_conn_get_handshake_completed2(conn_) == 0) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        return QuicUtils::send(conn_, &path_, *socket_, remote_address_, outbox_, stream_id, {}, true, error, send_mutex_);
    }

    bool MultiServerConnection::reset_stream(int64_t stream_id, uint64_t app_error_code,
                                             std::string *error)
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !conn_ || !socket_ || ngtcp2_conn_get_handshake_completed2(conn_) == 0) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        if (ngtcp2_conn_shutdown_stream(conn_, 0, stream_id, app_error_code) != 0) {
            if (error)
                *error = "QUIC stream reset failed";
            return false;
        }
        outbox_.cancel(stream_id);
        return true;
    }

    std::vector<StreamData> MultiServerConnection::take_received_streams()
    {
        std::lock_guard lock(mutex_);
        return manual_receive_credit_ ? inbox_.take_all() : inbox_.consume(conn_);
    }

    DatagramResult MultiServerConnection::send_datagram(const std::vector<uint8_t> &payload)
    {
        std::lock_guard lock(mutex_);
        if (!datagrams_enabled_)
            return DatagramResult::unsupported;
        if (closed_ || !conn_ || !socket_ || !ngtcp2_conn_get_handshake_completed2(conn_))
            return DatagramResult::failed;
        return QuicUtils::send_datagram(conn_, path_, *socket_, remote_address_, payload, outbox_, send_mutex_);
    }

    std::vector<std::vector<uint8_t>> MultiServerConnection::take_received_datagrams()
    {
        std::lock_guard lock(mutex_);
        return inbox_.take_datagrams();
    }

    void MultiServerConnection::set_manual_receive_credit()
    {
        std::lock_guard lock(mutex_);
        manual_receive_credit_ = true;
    }

    void MultiServerConnection::release_receive_credit(uint64_t id, std::size_t size)
    {
        std::lock_guard lock(mutex_);
        StreamInbox::release_credit(conn_, id, size);
    }

    void MultiServerConnection::notify_shutdown() noexcept
    {
        std::lock_guard lock(mutex_);
        if (!closed_)
            QuicUtils::notify_shutdown(conn_, socket_, remote_address_, send_mutex_);
    }

    uint64_t MultiServerConnection::rtt_ms() const noexcept
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !conn_ || !ngtcp2_conn_get_handshake_completed2(conn_))
            return 0;
        ngtcp2_conn_info cinfo{};
        ngtcp2_conn_get_conn_info2(conn_, &cinfo);
        const auto rtt_ns = cinfo.smoothed_rtt ? cinfo.smoothed_rtt : cinfo.latest_rtt;
        if (!rtt_ns)
            return 0;
        const uint64_t ms = rtt_ns / NGTCP2_MILLISECONDS;
        return ms > 0 ? ms : 1;
    }

    void MultiServerConnection::close() noexcept
    {
        std::lock_guard lock(mutex_);
        if (!closed_)
            QuicUtils::notify_shutdown(conn_, socket_, remote_address_, send_mutex_);
        closed_ = true;
        if (conn_)
            ngtcp2_conn_del(conn_);
        conn_ = nullptr;
        if (crypto_ctx_)
            ngtcp2_crypto_ossl_ctx_del(crypto_ctx_);
        crypto_ctx_ = nullptr;
        if (ssl_) {
            SSL_set_app_data(ssl_, nullptr);
            SSL_free(ssl_);
        }
        ssl_ = nullptr;
        inbox_.clear_all();
        outbox_ = {};
    }

    ngtcp2_conn *MultiServerConnection::get_conn(ngtcp2_crypto_conn_ref *ref)
    {
        return ref ? static_cast<MultiServerConnection *>(ref->user_data)->conn_ : nullptr;
    }

    int MultiServerConnection::recv_stream(ngtcp2_conn *, uint32_t flags, int64_t stream_id, uint64_t offset, const uint8_t *data,
                                           size_t len, void *user_data, void *)
    {
        auto *self = static_cast<MultiServerConnection *>(user_data);
        self->inbox_.push(stream_id, offset, data, len, flags & NGTCP2_STREAM_DATA_FLAG_FIN);
        return 0;
    }

    int MultiServerConnection::handshake_done(ngtcp2_conn *, void *user_data)
    {
        auto *self = static_cast<MultiServerConnection *>(user_data);
        QuicUtils::log("endpoint_handshake_completed", "id=" + std::to_string(self->id_));
        return 0;
    }

    int MultiServerConnection::new_cid_cb(ngtcp2_conn *, ngtcp2_cid *cid, ngtcp2_stateless_reset_token *token,
                                          size_t len, void *user_data)
    {
        if (QuicUtils::new_cid_cb(nullptr, cid, token, len, nullptr) != 0) {
            return NGTCP2_ERR_CALLBACK_FAILURE;
        }
        auto *self = static_cast<MultiServerConnection *>(user_data);
        if (self && self->register_cid_) {
            self->register_cid_(QuicUtils::cid_key(cid->data, cid->datalen), self->id_);
        }
        return 0;
    }

    // --- MultiServerEndpoint ---

    MultiServerEndpoint::~MultiServerEndpoint()
    {
        close();
    }

    bool MultiServerEndpoint::configure(const ServerOptions &options, std::string *error)
    {
        close();
        if (options.alpn.empty() || options.alpn.size() > 255 || (options.p2p_mode && options.alpn != "p2pdev/2")) {
            if (error)
                *error = "invalid QUIC endpoint ALPN";
            return false;
        }
        if (!valid_credentials(options)) {
            if (error)
                *error = "QUIC server certificate and private key are required";
            return false;
        }
        options_ = options;
        return true;
    }

    bool MultiServerEndpoint::attach_udp_socket(yuan::net::UdpSocket *socket, std::string *error)
    {
        if (!socket || !socket->valid() || !socket->local_port()) {
            if (error)
                *error = "invalid external QUIC UDP socket";
            return false;
        }
        if (owned_socket_) {
            if (error)
                *error = "QUIC endpoint already owns a UDP socket";
            return false;
        }
        if (socket_ && !options_.external_receive) {
            if (error)
                *error = "invalid external QUIC UDP socket";
            return false;
        }
        if (socket_ && socket_ != socket) {
            std::unordered_map<uint64_t, std::shared_ptr<MultiServerConnection>> old_conns;
            {
                std::lock_guard lock(map_mutex_);
                old_conns.swap(connections_);
                cid_to_conn_id_.clear();
            }
            for (auto &[_, conn] : old_conns)
                conn->close();
        }
        socket_ = socket;
        local_port_ = socket_->local_port();
        return true;
    }

    bool MultiServerEndpoint::listen(std::string *error)
    {
        if (ssl_ctx_)
            return false;
        if (!socket_) {
            owned_socket_ = std::make_unique<UdpSocket>(InetAddress{"0.0.0.0", options_.port});
            socket_ = owned_socket_.get();
        }
        if ((owned_socket_ && !socket_->bind()) || !socket_->set_nonblocking(true)) {
            if (error)
                *error = "QUIC server endpoint UDP socket setup failed";
            close();
            return false;
        }
        QuicUtils::request_udp_send_buffer(*socket_);
        local_port_ = socket_->local_port();
        OPENSSL_init_ssl(0, nullptr);
        ssl_ctx_ = SSL_CTX_new(TLS_server_method());
        if (!ssl_ctx_ || SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_3_VERSION) != 1 ||
            !use_credentials(ssl_ctx_, options_)) {
            if (error)
                *error = "QUIC server endpoint TLS certificate initialization failed";
            close();
            return false;
        }
        SSL_CTX_set_alpn_select_cb(ssl_ctx_, &select_alpn, &options_.alpn);
        if (options_.p2p_mode)
            SSL_CTX_set_client_hello_cb(ssl_ctx_, require_alpn, nullptr);
        QuicUtils::log("endpoint_listening", "local_port=" + std::to_string(local_port_));
        return true;
    }

    uint16_t MultiServerEndpoint::local_port() const noexcept
    {
        return local_port_;
    }
    int MultiServerEndpoint::native_handle() const noexcept
    {
        return socket_ ? socket_->native_handle() : -1;
    }

    void MultiServerEndpoint::register_cid(const std::string &cid_key, uint64_t conn_id)
    {
        std::lock_guard lock(map_mutex_);
        cid_to_conn_id_[cid_key] = conn_id;
    }

    std::shared_ptr<MultiServerConnection>
    MultiServerEndpoint::find_or_create_connection(const yuan::net::UdpDatagram &datagram, std::string *error)
    {
        ngtcp2_version_cid vc{};
        if (ngtcp2_pkt_decode_version_cid(&vc, datagram.payload.data(), datagram.payload.size(),
                                          QuicUtils::kServerCidLen) != 0) {
            return nullptr;
        }
        const std::string dcid_key = QuicUtils::cid_key(vc.dcid, vc.dcidlen);
        {
            std::lock_guard lock(map_mutex_);
            auto cid_it = cid_to_conn_id_.find(dcid_key);
            if (cid_it != cid_to_conn_id_.end()) {
                auto conn_it = connections_.find(cid_it->second);
                if (conn_it != connections_.end() && !conn_it->second->closed()) {
                    return conn_it->second;
                }
            }
        }

        // Only Initial long-header packets may create a new server connection.
        if (vc.version == 0)
            return nullptr;
        ngtcp2_pkt_hd header{};
        if (ngtcp2_pkt_decode_hd_long(&header, datagram.payload.data(), datagram.payload.size()) < 0 ||
            header.type != NGTCP2_PKT_INITIAL) {
            return nullptr;
        }

        const uint64_t conn_id = next_connection_id_++;
        auto conn = std::make_shared<MultiServerConnection>(
            conn_id, socket_, &send_mutex_, ssl_ctx_, local_port_,
            [this](const std::string &key, uint64_t id) { register_cid(key, id); });
        ngtcp2_cid server_scid{};
        if (!conn->initialize(header, datagram.peer, server_scid, options_, error)) {
            return nullptr;
        }
        {
            std::lock_guard lock(map_mutex_);
            connections_[conn_id] = conn;
            cid_to_conn_id_[dcid_key] = conn_id;
            cid_to_conn_id_[QuicUtils::cid_key(server_scid.data, server_scid.datalen)] = conn_id;
        }
        return conn;
    }

    PollResult MultiServerEndpoint::input_datagram(const UdpDatagram &datagram, std::string *error)
    {
        if (!options_.external_receive || !socket_ || !ssl_ctx_ || datagram.payload.empty())
            return PollResult::failed;
        return process_datagram(datagram, error);
    }

    PollResult MultiServerEndpoint::process_datagram(const UdpDatagram &datagram, std::string *error)
    {
        auto conn = find_or_create_connection(datagram, error);
        if (!conn)
            return PollResult::idle;
        const auto result = conn->handle_datagram(datagram, error);
        if (result == PollResult::failed || result == PollResult::closed)
            conn->close();
        return result;
    }

    PollResult MultiServerEndpoint::poll(std::vector<std::shared_ptr<ServerConnection>> &connections,
                                         std::string *error)
    {
        connections.clear();
        if (!socket_) {
            if (error)
                *error = "QUIC server endpoint socket is not open";
            return PollResult::failed;
        }

        bool any_received = false;
        constexpr int kMaxPacketsPerPoll = 256;
        for (int i = 0; !options_.external_receive && i < kMaxPacketsPerPoll; ++i) {
            const int received = measure<TimingStage::udp_recv>([&] {
                return socket_->receive(receive_datagram_, 64 * 1024);
            });
            if (received < 0)
                break;
            if (received == 0)
                continue; // UDP has no EOF; keep servicing other connections.
            any_received = true;

            std::string conn_error;
            if (process_datagram(receive_datagram_, &conn_error) == PollResult::failed && options_.p2p_mode && error)
                *error = conn_error;
        }

        std::lock_guard lock(map_mutex_);
        const auto retired = std::erase_if(connections_, [&](const auto &entry) {
            if (entry.second->closed())
                return true;
            connections.push_back(entry.second);
            return false;
        });
        // Sweep all aliases once per batch, preserving any reassigned CID.
        if (retired)
            std::erase_if(cid_to_conn_id_, [&](const auto &entry) { return !connections_.contains(entry.second); });
        return any_received ? PollResult::received : PollResult::idle;
    }

    void MultiServerEndpoint::close() noexcept
    {
        std::unordered_map<uint64_t, std::shared_ptr<MultiServerConnection>> conns;
        {
            std::lock_guard lock(map_mutex_);
            conns.swap(connections_);
            cid_to_conn_id_.clear();
        }
        for (auto &[_, conn] : conns) {
            conn->close();
        }
        if (ssl_ctx_)
            SSL_CTX_free(ssl_ctx_);
        ssl_ctx_ = nullptr;
        socket_ = nullptr;
        owned_socket_.reset();
        local_port_ = 0;
    }
#endif

} // namespace yuan::net::quic
