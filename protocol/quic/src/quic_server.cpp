#include "quic_internal.h"

namespace yuan::net::quic
{

#if YUAN_QUIC_BACKEND_READY
    SingleServer::~SingleServer()
    {
        close();
    }

    bool SingleServer::configure(const ServerOptions &options, std::string *error)
    {
        close();
        if (options.certificate_file.empty() || options.private_key_file.empty()) {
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
        local_port_ = socket_->local_port();
        OPENSSL_init_ssl(0, nullptr);
        ssl_ctx_ = SSL_CTX_new(TLS_server_method());
        if (!ssl_ctx_ || SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_3_VERSION) != 1 ||
            SSL_CTX_use_certificate_file(ssl_ctx_, options_.certificate_file.c_str(), SSL_FILETYPE_PEM) != 1 ||
            SSL_CTX_use_PrivateKey_file(ssl_ctx_, options_.private_key_file.c_str(), SSL_FILETYPE_PEM) != 1 ||
            SSL_CTX_check_private_key(ssl_ctx_) != 1) {
            if (error)
                *error = "QUIC server TLS certificate initialization failed";
            close();
            return false;
        }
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
        const int received = socket_->receive(datagram, 64 * 1024);
        if (received < 0)
            return PollResult::idle;
        if (received == 0)
            return PollResult::closed;
        if (!conn_ && !create_connection(datagram, error))
            return PollResult::failed;

        remote_addr_ =
            QuicUtils::make_ipv4_addr(datagram.peer.get_ip(), static_cast<uint16_t>(datagram.peer.get_port()));
        path_ = QuicUtils::make_path(local_addr_, remote_addr_, this);
        remote_address_ = datagram.peer;

        ngtcp2_pkt_info pi{};
        const int rv = ngtcp2_conn_read_pkt(conn_, &path_, &pi, datagram.payload.data(), datagram.payload.size(),
                                            QuicUtils::now_ns());
        if (rv != 0) {
            if (error) {
                *error = std::string("ngtcp2 server read packet failed: ") + ngtcp2_strerror(rv);
            }
            QuicUtils::log("server_read_failed", error ? *error : "");
            return PollResult::failed;
        }
        return QuicUtils::flush_poll_response(conn_, &path_, *socket_, datagram.peer, pending_stream_id_,
                                              pending_write_, packet, true, "server", error);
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
        pending_stream_id_ = stream_id;
        pending_write_ = data;
        return QuicUtils::write_stream_packet(conn_, &path_, *socket_, remote_address_, pending_stream_id_,
                                              pending_write_, error);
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
        return inbox_.take_all();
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
        if (ssl_)
            SSL_free(ssl_);
        ssl_ = nullptr;
        if (ssl_ctx_)
            SSL_CTX_free(ssl_ctx_);
        ssl_ctx_ = nullptr;
        if (socket_)
            socket_->close();
        socket_.reset();
        inbox_.clear_all();
        local_port_ = 0;
    }

    ngtcp2_conn *SingleServer::get_conn(ngtcp2_crypto_conn_ref *ref)
    {
        return ref ? static_cast<SingleServer *>(ref->user_data)->conn_ : nullptr;
    }

    int SingleServer::recv_stream(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t, const uint8_t *data, size_t len,
                                  void *user_data, void *)
    {
        auto *self = static_cast<SingleServer *>(user_data);
        QuicUtils::log("server_stream_received", "bytes=" + std::to_string(len));
        self->inbox_.push(stream_id, data, len);
        return 0;
    }

    int SingleServer::handshake_done(ngtcp2_conn *, void *user_data)
    {
        QuicUtils::log("server_handshake_completed");
        static_cast<SingleServer *>(user_data)->handshake_seen_ = true;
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
        sockaddr_in remote =
            QuicUtils::make_ipv4_addr(datagram.peer.get_ip(), static_cast<uint16_t>(datagram.peer.get_port()));
        local_addr_ = QuicUtils::make_loopback_addr(local_port_);
        ngtcp2_path path = QuicUtils::make_path(local_addr_, remote);

        ngtcp2_cid server_scid{};
        server_scid.datalen = QuicUtils::kServerCidLen;
        QuicUtils::rand_cb(server_scid.data, server_scid.datalen, nullptr);

        ngtcp2_settings settings{};
        ngtcp2_settings_default(&settings);
        settings.initial_ts = 0;
        ngtcp2_transport_params params = QuicUtils::default_transport_params();
        params.original_dcid = header.dcid;
        params.original_dcid_present = 1;

        ngtcp2_callbacks callbacks{};
        callbacks.recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
        callbacks.rand = &QuicUtils::rand_cb;
        callbacks.get_new_connection_id2 = &QuicUtils::new_cid_cb;
        callbacks.get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
        callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
        callbacks.recv_stream_data = &SingleServer::recv_stream;
        callbacks.handshake_completed = &SingleServer::handshake_done;
        callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
        callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
        callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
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
        if (ssl_)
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
                                           ngtcp2_cid &server_scid_out, std::string *error)
    {
        std::lock_guard lock(mutex_);
        remote_address_ = peer;
        local_addr_ = QuicUtils::make_loopback_addr(local_port_);
        remote_addr_ = QuicUtils::make_ipv4_addr(peer.get_ip(), static_cast<uint16_t>(peer.get_port()));
        path_ = QuicUtils::make_path(local_addr_, remote_addr_, this);

        server_scid_out = {};
        server_scid_out.datalen = QuicUtils::kServerCidLen;
        QuicUtils::rand_cb(server_scid_out.data, server_scid_out.datalen, nullptr);

        ngtcp2_settings settings{};
        ngtcp2_settings_default(&settings);
        settings.initial_ts = 0;
        ngtcp2_transport_params params = QuicUtils::default_transport_params();
        params.original_dcid = initial_header.dcid;
        params.original_dcid_present = 1;

        ngtcp2_callbacks callbacks{};
        callbacks.recv_client_initial = ngtcp2_crypto_recv_client_initial_cb;
        callbacks.rand = &QuicUtils::rand_cb;
        callbacks.get_new_connection_id2 = &MultiServerConnection::new_cid_cb;
        callbacks.get_path_challenge_data2 = ngtcp2_crypto_get_path_challenge_data2_cb;
        callbacks.recv_crypto_data = ngtcp2_crypto_recv_crypto_data_cb;
        callbacks.recv_stream_data = &MultiServerConnection::recv_stream;
        callbacks.handshake_completed = &MultiServerConnection::handshake_done;
        callbacks.encrypt = ngtcp2_crypto_encrypt_cb;
        callbacks.decrypt = ngtcp2_crypto_decrypt_cb;
        callbacks.hp_mask = ngtcp2_crypto_hp_mask_cb;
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
        QuicUtils::log("endpoint_connection_created", "id=" + std::to_string(id_));
        return true;
    }

    PollResult MultiServerConnection::handle_datagram(const yuan::net::UdpDatagram &datagram, std::string *error)
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !conn_ || !socket_)
            return PollResult::closed;

        remote_address_ = datagram.peer;
        remote_addr_ =
            QuicUtils::make_ipv4_addr(datagram.peer.get_ip(), static_cast<uint16_t>(datagram.peer.get_port()));
        path_ = QuicUtils::make_path(local_addr_, remote_addr_, this);

        ngtcp2_pkt_info pi{};
        const int rv = ngtcp2_conn_read_pkt(conn_, &path_, &pi, datagram.payload.data(), datagram.payload.size(),
                                            QuicUtils::now_ns());
        if (rv != 0) {
            if (error) {
                *error = std::string("ngtcp2 server read packet failed: ") + ngtcp2_strerror(rv);
            }
            QuicUtils::log("endpoint_read_failed", "id=" + std::to_string(id_) + " err=" + (error ? *error : ""));
            return PollResult::failed;
        }
        std::vector<uint8_t> packet;
        return QuicUtils::flush_poll_response(conn_, &path_, *socket_, datagram.peer, pending_stream_id_,
                                              pending_write_, packet, true, "server", error, send_mutex_);
    }

    bool MultiServerConnection::closed() const noexcept
    {
        std::lock_guard lock(mutex_);
        return closed_;
    }

    uint64_t MultiServerConnection::connection_id() const noexcept
    {
        return id_;
    }

    PollResult MultiServerConnection::poll(std::vector<uint8_t> &packet, std::string *error)
    {
        packet.clear();
        std::lock_guard lock(mutex_);
        if (closed_ || !conn_ || !socket_)
            return PollResult::closed;
        return QuicUtils::flush_poll_response(conn_, &path_, *socket_, remote_address_, pending_stream_id_,
                                              pending_write_, packet, true, "server", error, send_mutex_);
    }

    bool MultiServerConnection::handshake_completed() const noexcept
    {
        std::lock_guard lock(mutex_);
        return !closed_ && conn_ && ngtcp2_conn_get_handshake_completed2(conn_) != 0;
    }

    bool MultiServerConnection::write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error)
    {
        std::lock_guard lock(mutex_);
        if (closed_ || !conn_ || !socket_ || ngtcp2_conn_get_handshake_completed2(conn_) == 0) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        pending_stream_id_ = stream_id;
        pending_write_.insert(pending_write_.end(), data.begin(), data.end());
        return QuicUtils::write_stream_packet(conn_, &path_, *socket_, remote_address_, pending_stream_id_,
                                              pending_write_, error, send_mutex_);
    }

    std::vector<StreamData> MultiServerConnection::take_received_streams()
    {
        std::lock_guard lock(mutex_);
        return inbox_.take_all();
    }

    void MultiServerConnection::close() noexcept
    {
        std::lock_guard lock(mutex_);
        closed_ = true;
        if (conn_)
            ngtcp2_conn_del(conn_);
        conn_ = nullptr;
        if (crypto_ctx_)
            ngtcp2_crypto_ossl_ctx_del(crypto_ctx_);
        crypto_ctx_ = nullptr;
        if (ssl_)
            SSL_free(ssl_);
        ssl_ = nullptr;
        inbox_.clear_all();
        pending_write_.clear();
    }

    ngtcp2_conn *MultiServerConnection::get_conn(ngtcp2_crypto_conn_ref *ref)
    {
        return ref ? static_cast<MultiServerConnection *>(ref->user_data)->conn_ : nullptr;
    }

    int MultiServerConnection::recv_stream(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t, const uint8_t *data,
                                           size_t len, void *user_data, void *)
    {
        auto *self = static_cast<MultiServerConnection *>(user_data);
        QuicUtils::log("endpoint_stream_received", "id=" + std::to_string(self->id_) + " bytes=" + std::to_string(len));
        self->inbox_.push(stream_id, data, len);
        return 0;
    }

    int MultiServerConnection::handshake_done(ngtcp2_conn *, void *user_data)
    {
        auto *self = static_cast<MultiServerConnection *>(user_data);
        QuicUtils::log("endpoint_handshake_completed", "id=" + std::to_string(self->id_));
        self->handshake_seen_ = true;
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
        if (options.certificate_file.empty() || options.private_key_file.empty()) {
            if (error)
                *error = "QUIC server certificate and private key are required";
            return false;
        }
        options_ = options;
        return true;
    }

    bool MultiServerEndpoint::listen(std::string *error)
    {
        socket_ = std::make_unique<yuan::net::UdpSocket>(yuan::net::InetAddress{"0.0.0.0", options_.port});
        if (!socket_->bind() || !socket_->set_nonblocking(true)) {
            if (error)
                *error = "QUIC server endpoint UDP socket setup failed";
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
            if (error)
                *error = "QUIC server endpoint TLS certificate initialization failed";
            close();
            return false;
        }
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
            conn_id, socket_.get(), &send_mutex_, ssl_ctx_, local_port_,
            [this](const std::string &key, uint64_t id) { register_cid(key, id); });
        ngtcp2_cid server_scid{};
        if (!conn->initialize(header, datagram.peer, server_scid, error)) {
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
        constexpr int kMaxPacketsPerPoll = 64;
        for (int i = 0; i < kMaxPacketsPerPoll; ++i) {
            yuan::net::UdpDatagram datagram;
            const int received = socket_->receive(datagram, 64 * 1024);
            if (received < 0)
                break;
            if (received == 0)
                return PollResult::closed;
            any_received = true;

            std::string conn_error;
            auto conn = find_or_create_connection(datagram, &conn_error);
            if (!conn)
                continue;
            if (conn->handle_datagram(datagram, &conn_error) == PollResult::failed) {
                conn->close();
            }
        }

        std::lock_guard lock(map_mutex_);
        for (auto it = connections_.begin(); it != connections_.end();) {
            if (it->second->closed()) {
                const uint64_t dead_id = it->first;
                it = connections_.erase(it);
                for (auto cid_it = cid_to_conn_id_.begin(); cid_it != cid_to_conn_id_.end();) {
                    if (cid_it->second == dead_id)
                        cid_it = cid_to_conn_id_.erase(cid_it);
                    else
                        ++cid_it;
                }
            } else {
                connections.push_back(it->second);
                ++it;
            }
        }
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
        if (socket_)
            socket_->close();
        socket_.reset();
        local_port_ = 0;
    }
#endif

} // namespace yuan::net::quic
