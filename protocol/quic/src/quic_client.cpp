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
        if (options.alpn.empty() || options.alpn.size() > 255 || (options.p2p_mode && options.alpn != "p2pdev/2")) {
            if (error)
                *error = "P2P QUIC requires ALPN p2pdev/2";
            return false;
        }
        options_ = options;
        state_ = State::configured;
        return true;
    }

    bool ClientTransport::attach_udp_socket(yuan::net::UdpSocket *socket, std::string *error)
    {
        if (state_ != State::configured || socket_ || !socket || !socket->valid() || !socket->local_port()) {
            if (error)
                *error = "invalid external QUIC UDP socket";
            return false;
        }
        socket_ = socket;
        return true;
    }

    bool ClientTransport::connect(std::string *error)
    {
        QuicUtils::log("connect_start", options_.server_name + ":" + std::to_string(options_.port));
        if (state_ != State::configured || !open_socket(error)) {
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
        QuicUtils::log("backend_unavailable", error ? *error : "");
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
        stream_id = static_cast<uint64_t>(id);
        return true;
#else
        (void)stream_id;
        if (error)
            *error = "QUIC backend unavailable";
        return false;
#endif
    }

    std::size_t ClientTransport::write_capacity(uint64_t id) const noexcept
    {
#if YUAN_QUIC_BACKEND_READY
        return conn_ ? outbox_.write_capacity(id) : 0;
#else
        return 0;
#endif
    }

    bool ClientTransport::write(uint64_t stream_id, const std::vector<uint8_t> &data, std::string *error)
    {
        return write_bytes(stream_id, data, error);
    }

    bool ClientTransport::write_bytes(uint64_t stream_id, std::span<const uint8_t> data, std::string *error)
    {
#if YUAN_QUIC_BACKEND_READY
        if (!conn_ || !handshake_completed()) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        return QuicUtils::send(conn_, &path_, *socket_, remote_address_, outbox_, stream_id, data, false, error);
#else
        (void)stream_id;
        (void)data;
        if (error)
            *error = "QUIC backend unavailable";
        return false;
#endif
    }

    bool ClientTransport::half_close_stream(uint64_t stream_id, std::string *error)
    {
#if YUAN_QUIC_BACKEND_READY
        if (!conn_ || !handshake_completed()) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        return QuicUtils::send(conn_, &path_, *socket_, remote_address_, outbox_, stream_id, {}, true, error);
#else
        (void)stream_id;
        if (error)
            *error = "QUIC backend unavailable";
        return false;
#endif
    }

    bool ClientTransport::reset_stream(uint64_t stream_id, uint64_t app_error_code,
                                       std::string *error)
    {
#if YUAN_QUIC_BACKEND_READY
        if (!conn_ || !handshake_completed()) {
            if (error)
                *error = "QUIC handshake is not complete";
            return false;
        }
        const int result = ngtcp2_conn_shutdown_stream(
            conn_, 0, static_cast<int64_t>(stream_id), app_error_code);
        if (result != 0) {
            if (error)
                *error = "QUIC stream reset failed";
            return false;
        }
        outbox_.cancel(stream_id);
        return true;
#else
        (void)stream_id;
        (void)app_error_code;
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
        // Keep this at least as large as the QUIC endpoint's packet output
        // buffer. Truncating a UDP datagram leaves an authenticated packet
        // undecodable and surfaces as ngtcp2 ERR_CRYPTO under long-flow load.
#if YUAN_QUIC_BACKEND_READY
        constexpr int kMaxPacketsPerPoll = 256;
        InetAddress peer;
        InetAddress last_peer;
        bool any_received = false;
        for (int i = 0; !options_.external_receive && i < kMaxPacketsPerPoll; ++i) {
            const int received = measure<TimingStage::udp_recv>([&] {
                return socket_->receive(receive_buffer_.data(), receive_buffer_.size(), peer);
            });
            if (received <= 0)
                break;
            any_received = true;
            last_peer = peer;
            if (conn_) {
                auto remote = QuicUtils::make_sockaddr(peer);
                ngtcp2_path path = QuicUtils::make_path(local_addr_, remote, this);
                ngtcp2_pkt_info pi{};
                const int read_rv = measure<TimingStage::read_packet>([&] {
                    return ngtcp2_conn_read_pkt(conn_, &path, &pi, receive_buffer_.data(),
                                                static_cast<std::size_t>(received), QuicUtils::now_ns());
                }, static_cast<std::size_t>(received));
                if (read_rv == NGTCP2_ERR_DRAINING) [[unlikely]] {
                    if (error)
                        *error = "QUIC peer closed the connection";
                    return PollResult::closed;
                }
                if (read_rv != 0) [[unlikely]] {
                    const std::span<const uint8_t> payload(receive_buffer_.data(), static_cast<std::size_t>(received));
                    if (error) {
                        *error = std::string("ngtcp2 client read packet failed: ") + ngtcp2_strerror(read_rv);
                        const int tls_error = ngtcp2_conn_get_tls_error2(conn_);
                        if (tls_error)
                            *error += " tls=" + std::to_string(tls_error);
                        if (const auto openssl_error = ERR_get_error()) {
                            char detail[256]{};
                            ERR_error_string_n(openssl_error, detail, sizeof(detail));
                            *error += " openssl=" + std::string(detail);
                        }
                        *error += " bytes=" + std::to_string(payload.size());
                        *error += " first=" + std::to_string(payload.front());
                        ngtcp2_pkt_hd header{};
                        const auto header_size = ngtcp2_pkt_decode_hd_long(
                            &header, payload.data(), payload.size());
                        if (header_size >= 0)
                            *error += " long_type=" + std::to_string(static_cast<unsigned>(header.type)) +
                                " dcid_len=" + std::to_string(header.dcid.datalen) +
                                " scid_len=" + std::to_string(header.scid.datalen);
                    }
                    QuicUtils::log("read_failed", (error ? *error : "") +
                        " bytes=" + std::to_string(payload.size()) +
                        " peer=" + peer.get_ip() + ":" + std::to_string(peer.get_port()));
                    return PollResult::failed;
                }
                if (state_ != State::connected && ngtcp2_conn_get_handshake_completed2(conn_)) [[unlikely]] {
                    if (!handshake_completed()) {
                        if (error)
                            *error = "QUIC TLS ALPN negotiation failed";
                        state_ = State::failed;
                        phase_ = ConnectionPhase::failed;
                        return PollResult::failed;
                    }
                    state_ = State::connected;
                    phase_ = ConnectionPhase::established;
                }
            } else {
                packet.assign(receive_buffer_.data(), receive_buffer_.data() + received);
            }
        }
        if (conn_) {
            auto remote = any_received ? QuicUtils::make_sockaddr(last_peer) : remote_addr_;
            ngtcp2_path path = any_received ? QuicUtils::make_path(local_addr_, remote, this) : path_;
            const auto &target = any_received ? last_peer : remote_address_;
            return QuicUtils::flush_poll_response(conn_, &path, *socket_, target, outbox_, &packet,
                                                  !any_received, "client", error);
        }
        return any_received ? PollResult::received : PollResult::idle;
#else
        InetAddress peer;
        const int received = options_.external_receive ? -1 : measure<TimingStage::udp_recv>([&] {
            return socket_->receive(receive_buffer_.data(), receive_buffer_.size(), peer);
        });
        if (received <= 0)
            return PollResult::idle;
        return process_datagram({receive_buffer_.data(), static_cast<std::size_t>(received)}, peer, &packet, error);
#endif
    }

    PollResult ClientTransport::input_datagram(const UdpDatagram &datagram, std::string *error)
    {
        if (!options_.external_receive || !socket_ || datagram.payload.empty())
            return PollResult::failed;
        if (datagram.peer.get_ip() != remote_address_.get_ip() || datagram.peer.get_port() != options_.port)
            return PollResult::idle;
        return process_datagram(datagram.payload, datagram.peer, nullptr, error);
    }

    PollResult ClientTransport::process_datagram(std::span<const uint8_t> payload, const InetAddress &peer,
                                                 std::vector<uint8_t> *packet, std::string *error)
    {
#if YUAN_QUIC_BACKEND_READY
        if (conn_) {
            auto remote = QuicUtils::make_sockaddr(peer);
            ngtcp2_path path = QuicUtils::make_path(local_addr_, remote, this);
            ngtcp2_pkt_info pi{};
            const int read_rv = measure<TimingStage::read_packet>([&] {
                return ngtcp2_conn_read_pkt(conn_, &path, &pi, payload.data(), payload.size(), QuicUtils::now_ns());
            }, payload.size());
            if (read_rv == NGTCP2_ERR_DRAINING) {
                if (error)
                    *error = "QUIC peer closed the connection";
                return PollResult::closed;
            }
            if (read_rv != 0) {
                if (error) {
                    *error = std::string("ngtcp2 client read packet failed: ") + ngtcp2_strerror(read_rv);
                    const int tls_error = ngtcp2_conn_get_tls_error2(conn_);
                    if (tls_error)
                        *error += " tls=" + std::to_string(tls_error);
                    if (const auto openssl_error = ERR_get_error()) {
                        char detail[256]{};
                        ERR_error_string_n(openssl_error, detail, sizeof(detail));
                        *error += " openssl=" + std::string(detail);
                    }
                    *error += " bytes=" + std::to_string(payload.size());
                    *error += " first=" + std::to_string(payload.front());
                    ngtcp2_pkt_hd header{};
                    const auto header_size = ngtcp2_pkt_decode_hd_long(
                        &header, payload.data(), payload.size());
                    if (header_size >= 0)
                        *error += " long_type=" + std::to_string(static_cast<unsigned>(header.type)) +
                            " dcid_len=" + std::to_string(header.dcid.datalen) +
                            " scid_len=" + std::to_string(header.scid.datalen);
                }
                QuicUtils::log("read_failed", (error ? *error : "") +
                    " bytes=" + std::to_string(payload.size()) +
                    " peer=" + peer.get_ip() + ":" + std::to_string(peer.get_port()));
                return PollResult::failed;
            }
            if (state_ != State::connected && ngtcp2_conn_get_handshake_completed2(conn_)) {
                if (!handshake_completed()) {
                    if (error)
                        *error = "QUIC TLS ALPN negotiation failed";
                    state_ = State::failed;
                    phase_ = ConnectionPhase::failed;
                    return PollResult::failed;
                }
                state_ = State::connected;
                phase_ = ConnectionPhase::established;
            }
            return QuicUtils::flush_poll_response(conn_, &path, *socket_, peer, outbox_, packet,
                                                  false, "client", error);
        }
#endif
        if (packet)
            packet->assign(payload.begin(), payload.end());
        return PollResult::received;
    }

    bool ClientTransport::channel_binding(std::string_view protocol, ChannelBinding &out) const
    {
#if YUAN_QUIC_BACKEND_READY
        return handshake_completed() && QuicUtils::channel_binding(ssl_, protocol, out);
#else
        return false;
#endif
    }

    bool ClientTransport::handshake_completed() const noexcept
    {
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        if (!conn_ || !ngtcp2_conn_get_handshake_completed2(conn_))
            return false;
        const unsigned char *selected = nullptr;
        unsigned int size = 0;
        SSL_get0_alpn_selected(ssl_, &selected, &size);
        if (!size)
            return !options_.p2p_mode;
        return size == options_.alpn.size() && std::memcmp(selected, options_.alpn.data(), size) == 0;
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
        return manual_receive_credit_ ? inbox_.take_all() : inbox_.consume(conn_);
#else
        return {};
#endif
    }

    DatagramResult ClientTransport::send_datagram(const std::vector<uint8_t> &payload)
    {
#if YUAN_QUIC_BACKEND_READY
        if (!options_.enable_datagrams)
            return DatagramResult::unsupported;
        if (!socket_ || !handshake_completed())
            return DatagramResult::failed;
        return QuicUtils::send_datagram(conn_, path_, *socket_, remote_address_, payload, outbox_);
#else
        (void)payload;
        return DatagramResult::unsupported;
#endif
    }

    std::vector<std::vector<uint8_t>> ClientTransport::take_received_datagrams()
    {
#if YUAN_QUIC_BACKEND_READY
        return inbox_.take_datagrams();
#else
        return {};
#endif
    }

    void ClientTransport::release_receive_credit(uint64_t id, std::size_t size)
    {
#if YUAN_QUIC_BACKEND_READY
        StreamInbox::release_credit(conn_, id, size);
#else
        (void)id;
        (void)size;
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
        if (!socket_) {
            if (error)
                *error = "QUIC Initial UDP socket is not open";
            return false;
        }
#if YUAN_QUIC_BACKEND_READY
        const auto status = QuicUtils::send_packet(*socket_, remote_address_, packet.data(), packet.size(),
                                                   "client Initial", error);
        if (status == QuicUtils::PacketSend::failed)
            return false;
        if (status == QuicUtils::PacketSend::blocked)
            outbox_.pending_packets.push_back(StreamQueue::PendingPacket{remote_address_, std::move(packet)});
        else
            ngtcp2_conn_update_pkt_tx_time(conn_, QuicUtils::now_ns());
#endif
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

    uint64_t ClientTransport::rtt_ms() const noexcept
    {
#if YUAN_QUIC_BACKEND_READY
        if (!conn_ || !ngtcp2_conn_get_handshake_completed2(conn_))
            return 0;
        ngtcp2_conn_info cinfo{};
        ngtcp2_conn_get_conn_info2(conn_, &cinfo);
        const auto rtt_ns = cinfo.smoothed_rtt ? cinfo.smoothed_rtt : cinfo.latest_rtt;
        if (!rtt_ns)
            return 0;
        const uint64_t ms = rtt_ns / NGTCP2_MILLISECONDS;
        return ms > 0 ? ms : 1;
#else
        return 0;
#endif
    }

    void ClientTransport::notify_shutdown() noexcept
    {
#if YUAN_QUIC_BACKEND_READY
        QuicUtils::notify_shutdown(conn_, socket_, remote_address_);
#endif
    }

    void ClientTransport::close() noexcept
    {
#if YUAN_QUIC_BACKEND_READY
        QuicUtils::notify_shutdown(conn_, socket_, remote_address_);
#endif
        socket_ = nullptr;
        owned_socket_.reset();
        local_port_ = 0;
        state_ = State::disabled;
        phase_ = ConnectionPhase::idle;
        tls_ready_ = false;
        manual_receive_credit_ = false;
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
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
        inbox_.clear_all();
#if YUAN_QUIC_BACKEND_READY
        outbox_ = {};
#endif
#endif
    }

#if YUAN_QUIC_HAS_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
    ngtcp2_conn *ClientTransport::get_conn(ngtcp2_crypto_conn_ref *ref)
    {
        return ref ? static_cast<ClientTransport *>(ref->user_data)->conn_ : nullptr;
    }

    int ClientTransport::recv_stream_data_cb(ngtcp2_conn *, uint32_t flags, int64_t stream_id, uint64_t offset, const uint8_t *data,
                                             size_t len, void *user_data, void *)
    {
        static_cast<ClientTransport *>(user_data)->inbox_.push(stream_id, offset, data, len, flags & NGTCP2_STREAM_DATA_FLAG_FIN);
        return 0;
    }

    bool ClientTransport::init_ngtcp2_connection(std::string *error)
    {
        ngtcp2_cid dcid{}, scid{};
        dcid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
        scid.datalen = NGTCP2_MIN_INITIAL_DCIDLEN;
        QuicUtils::rand_cb(dcid.data, dcid.datalen, nullptr);
        QuicUtils::rand_cb(scid.data, scid.datalen, nullptr);

        local_addr_ = QuicUtils::make_sockaddr(socket_->local_address());
        const auto host = options_.remote_ipv4.empty()
            ? (options_.server_name == "localhost" ? "127.0.0.1" : options_.server_name) : options_.remote_ipv4;
        if (!QuicUtils::make_sockaddr(host, options_.port, remote_addr_) || host == "0.0.0.0" || host == "::") {
            if (error)
                *error = "QUIC requires a resolved IPv4 or IPv6 endpoint";
            return false;
        }
        remote_address_ = InetAddress{host, options_.port};
        path_ = QuicUtils::make_path(local_addr_, remote_addr_, this);

        ngtcp2_settings settings{};
        ngtcp2_settings_default(&settings);
        settings.initial_ts = QuicUtils::now_ns();
        settings.ack_thresh = 10;
        ngtcp2_transport_params params = QuicUtils::default_transport_params();
        if (options_.p2p_mode) {
            params.initial_max_streams_bidi = 1024;
            params.max_idle_timeout = QuicUtils::p2p_idle_timeout;
        }
        if (options_.initial_peer_bidi_streams)
            params.initial_max_streams_bidi = options_.initial_peer_bidi_streams;
        if (options_.idle_timeout_ms)
            params.max_idle_timeout = options_.idle_timeout_ms * NGTCP2_MILLISECONDS;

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
        QuicUtils::stream_callbacks<ClientTransport>(callbacks);
        QuicUtils::configure_datagrams<ClientTransport>(options_.enable_datagrams, params, callbacks);
        QuicUtils::configure_crypto_callbacks(callbacks);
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
        if (options_.p2p_mode)
            ngtcp2_conn_set_keep_alive_timeout(conn_, QuicUtils::p2p_keep_alive);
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
        std::vector<unsigned char> alpn_wire;
        alpn_wire.push_back(static_cast<unsigned char>(options_.alpn.size()));
        alpn_wire.insert(alpn_wire.end(), options_.alpn.begin(), options_.alpn.end());
        if (SSL_CTX_set_alpn_protos(ssl_ctx_, alpn_wire.data(),
                                    static_cast<unsigned int>(alpn_wire.size())) != 0) {
            if (error)
                *error = "QUIC TLS ALPN setup failed";
            return false;
        }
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
            const bool is_ip = InetAddress::is_valid_ipv4(options_.server_name) ||
                               InetAddress::is_valid_ipv6(options_.server_name);
            if (!is_ip && SSL_set_tlsext_host_name(ssl_, options_.server_name.c_str()) != 1) {
                if (error)
                    *error = "QUIC TLS SNI setup failed";
                return false;
            }
            if (options_.verify_peer && (is_ip
                ? X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl_), options_.server_name.c_str())
                : X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl_), options_.server_name.c_str(), 0)) != 1) {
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
        if (!socket_) {
            const auto &target = options_.remote_ipv4.empty() ? options_.server_name : options_.remote_ipv4;
            const char *bind_host = InetAddress::is_valid_ipv6(target) ? "::" : "0.0.0.0";
            owned_socket_ = std::make_unique<UdpSocket>(InetAddress{bind_host, options_.local_port});
            socket_ = owned_socket_.get();
        }
        if ((owned_socket_ && !socket_->bind()) || !socket_->set_nonblocking(true)) {
            if (error)
                *error = "QUIC UDP socket setup failed";
            close();
            return false;
        }
        QuicUtils::request_udp_send_buffer(*socket_);
        local_port_ = socket_->local_port();
        return true;
    }

} // namespace yuan::net::quic
