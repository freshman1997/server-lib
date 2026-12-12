#pragma once

#include "quic_transport.h"
#include "net/socket/udp_socket.h"
#include "logger.h"

#include <array>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#endif

#ifndef YUAN_QUIC_HAS_NGTCP2
#define YUAN_QUIC_HAS_NGTCP2 0
#endif
#ifndef YUAN_QUIC_HAS_OPENSSL_BACKEND
#define YUAN_QUIC_HAS_OPENSSL_BACKEND 0
#endif
#ifndef YUAN_QUIC_CAN_LINK_NGTCP2
#define YUAN_QUIC_CAN_LINK_NGTCP2 0
#endif

#define YUAN_QUIC_BACKEND_READY (YUAN_QUIC_CAN_LINK_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND)

#if YUAN_QUIC_HAS_NGTCP2
#include <ngtcp2/ngtcp2.h>
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
#include <ngtcp2/ngtcp2_crypto.h>
#include <ngtcp2/ngtcp2_crypto_ossl.h>
#include <openssl/err.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#endif
#endif

namespace yuan::net::quic
{

    class StreamInbox
    {
    public:
        void push(int64_t stream_id, const uint8_t *data, std::size_t len)
        {
            last_stream_id_ = stream_id;
            last_data_.insert(last_data_.end(), data, data + len);
            queue_.push_back(StreamData{stream_id, std::vector<uint8_t>(data, data + len)});
        }

        bool has_data() const noexcept { return !last_data_.empty(); }
        int64_t last_stream_id() const noexcept { return last_stream_id_; }
        const std::vector<uint8_t> &last_data() const noexcept { return last_data_; }

        void clear_legacy() noexcept
        {
            last_data_.clear();
            last_stream_id_ = -1;
        }

        std::vector<StreamData> take_all()
        {
            std::vector<StreamData> result;
            result.swap(queue_);
            return result;
        }

        void clear_all() noexcept
        {
            clear_legacy();
            queue_.clear();
        }

    private:
        int64_t last_stream_id_ = -1;
        std::vector<uint8_t> last_data_;
        std::vector<StreamData> queue_;
    };

    class QuicUtils
    {
    public:
        QuicUtils() = delete;

        static constexpr std::size_t kServerCidLen = 8;

        static void log(const char *event, const std::string &detail = {})
        {
            if (detail.empty()) {
                LOG_INFO("[quic] {}", event);
            } else {
                LOG_INFO("[quic] {} detail={}", event, detail);
            }
        }

        static sockaddr_in make_ipv4_addr(const std::string &ip, uint16_t port)
        {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            inet_pton(AF_INET, ip.c_str(), &addr.sin_addr);
            addr.sin_port = htons(port);
            return addr;
        }

        static sockaddr_in make_loopback_addr(uint16_t port)
        {
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = htons(port);
            return addr;
        }

        static std::string cid_key(const uint8_t *data, std::size_t len)
        {
            return std::string(reinterpret_cast<const char *>(data), len);
        }

#if YUAN_QUIC_HAS_NGTCP2
        static ngtcp2_tstamp now_ns()
        {
            return static_cast<ngtcp2_tstamp>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                  std::chrono::steady_clock::now().time_since_epoch())
                                                  .count());
        }

        static ngtcp2_path make_path(sockaddr_in &local, sockaddr_in &remote, void *user_data = nullptr)
        {
            ngtcp2_path path{};
            path.local.addr = reinterpret_cast<sockaddr *>(&local);
            path.local.addrlen = sizeof(local);
            path.remote.addr = reinterpret_cast<sockaddr *>(&remote);
            path.remote.addrlen = sizeof(remote);
            path.user_data = user_data;
            return path;
        }

        static ngtcp2_transport_params default_transport_params()
        {
            ngtcp2_transport_params params{};
            ngtcp2_transport_params_default(&params);
            params.initial_max_streams_bidi = 64;
            params.initial_max_stream_data_bidi_local = 256 * 1024;
            params.initial_max_stream_data_bidi_remote = 256 * 1024;
            params.initial_max_data = 1024 * 1024;
            return params;
        }

#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        static void rand_cb(uint8_t *dest, size_t len, const ngtcp2_rand_ctx *)
        {
            if (RAND_bytes(dest, static_cast<int>(len)) != 1) {
                std::memset(dest, 0, len);
            }
        }

        static int new_cid_cb(ngtcp2_conn *, ngtcp2_cid *cid, ngtcp2_stateless_reset_token *token, size_t len, void *)
        {
            if (RAND_bytes(cid->data, static_cast<int>(len)) != 1 ||
                RAND_bytes(token->data, sizeof(token->data)) != 1) {
                return NGTCP2_ERR_CALLBACK_FAILURE;
            }
            cid->datalen = len;
            return 0;
        }
#endif
#endif

#if YUAN_QUIC_BACKEND_READY
        static bool write_stream_packet(ngtcp2_conn *conn, ngtcp2_path *path, yuan::net::UdpSocket &socket,
                                        const yuan::net::InetAddress &peer, int64_t stream_id,
                                        std::vector<uint8_t> &pending, std::string *error,
                                        std::mutex *send_mutex = nullptr)
        {
            std::size_t offset = 0;
            std::array<uint8_t, 4096> output{};
            ngtcp2_pkt_info pi{};
            while (offset < pending.size()) {
                ngtcp2_ssize consumed = 0;
                ngtcp2_vec vec{pending.data() + offset, pending.size() - offset};
                const auto written =
                    ngtcp2_conn_writev_stream(conn, path, &pi, output.data(), output.size(), &consumed,
                                              NGTCP2_WRITE_STREAM_FLAG_NONE, stream_id, &vec, 1, now_ns());
                if (written < 0) {
                    if (error) {
                        *error = std::string("QUIC stream write failed: ") + ngtcp2_strerror(static_cast<int>(written));
                    }
                    return false;
                }
                if (written == 0) {
                    break;
                }
                int sent = 0;
                if (send_mutex) {
                    std::lock_guard lock(*send_mutex);
                    sent = socket.send_to(peer, output.data(), static_cast<std::size_t>(written));
                } else {
                    sent = socket.send_to(peer, output.data(), static_cast<std::size_t>(written));
                }
                if (sent != written) {
                    if (error)
                        *error = "QUIC stream packet send failed";
                    return false;
                }
                if (consumed > 0) {
                    offset += static_cast<std::size_t>(consumed);
                } else {
                    break;
                }
            }
            if (offset >= pending.size()) {
                pending.clear();
            } else if (offset > 0) {
                pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(offset));
            }
            return true;
        }

        static PollResult flush_poll_response(ngtcp2_conn *conn, ngtcp2_path *path, yuan::net::UdpSocket &socket,
                                              const yuan::net::InetAddress &peer, int64_t pending_stream_id,
                                              std::vector<uint8_t> &pending_write, std::vector<uint8_t> &packet,
                                              bool idle_when_empty, const char *role, std::string *error,
                                              std::mutex *send_mutex = nullptr)
        {
            std::array<uint8_t, 4096> output{};
            ngtcp2_pkt_info pi{};
            const auto timestamp = now_ns();
            ngtcp2_ssize written = 0;
            if (!pending_write.empty()) {
                ngtcp2_vec vec{pending_write.data(), pending_write.size()};
                ngtcp2_ssize consumed = 0;
                written =
                    ngtcp2_conn_writev_stream(conn, path, &pi, output.data(), output.size(), &consumed,
                                              NGTCP2_WRITE_STREAM_FLAG_NONE, pending_stream_id, &vec, 1, timestamp);
                if (written >= 0 && consumed > 0) {
                    pending_write.erase(pending_write.begin(), pending_write.begin() + consumed);
                }
            } else {
                written = ngtcp2_conn_write_pkt(conn, path, &pi, output.data(), output.size(), timestamp);
            }
            if (written < 0) {
                if (error)
                    *error = std::string("ngtcp2 ") + role + " write packet failed";
                return PollResult::failed;
            }
            if (written > 0) {
                int sent = 0;
                if (send_mutex) {
                    std::lock_guard lock(*send_mutex);
                    sent = socket.send_to(peer, output.data(), static_cast<std::size_t>(written));
                } else {
                    sent = socket.send_to(peer, output.data(), static_cast<std::size_t>(written));
                }
                if (sent != written) {
                    if (error)
                        *error = std::string("QUIC ") + role + " response send failed";
                    return PollResult::failed;
                }
                packet.assign(output.begin(), output.begin() + written);
                return PollResult::received;
            }
            return idle_when_empty ? PollResult::idle : PollResult::received;
        }
#endif
    };

    class ClientTransport final : public Transport
    {
    public:
        ~ClientTransport() override;

        bool configure(const Options &options, std::string *error) override;
        bool connect(std::string *error) override;
        bool open_stream(uint64_t &stream_id, std::string *error) override;
        bool write(uint64_t stream_id, const std::vector<uint8_t> &data, std::string *error) override;
        State state() const noexcept override;
        Backend backend() const noexcept override;
        PollResult poll(std::vector<uint8_t> &packet, std::string *error) override;
        bool handshake_completed() const noexcept override;
        bool has_received_stream_data() const noexcept override;
        int64_t received_stream_id() const noexcept override;
        const std::vector<uint8_t> &received_stream_data() const noexcept override;
        void clear_received_stream_data() noexcept override;
        std::vector<StreamData> take_received_streams() override;
        bool build_initial_packet(std::vector<uint8_t> &packet, std::string *error) override;
        bool send_initial_packet(std::string *error) override;
        uint16_t local_port() const noexcept override;
        int native_handle() const noexcept override;
        ConnectionPhase connection_phase() const noexcept override;
        bool tls_session_ready() const noexcept override;
        void close() noexcept override;

    private:
        bool init_tls_session(std::string *error);
        bool open_socket(std::string *error);
#if YUAN_QUIC_HAS_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        static ngtcp2_conn *get_conn(ngtcp2_crypto_conn_ref *ref);
        static int recv_stream_data_cb(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t, const uint8_t *data,
                                       size_t len, void *user_data, void *);
        bool init_ngtcp2_connection(std::string *error);
#endif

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
        StreamInbox inbox_;
#endif
    };

#if YUAN_QUIC_BACKEND_READY
    class SingleServer final : public Server
    {
    public:
        ~SingleServer() override;

        bool configure(const ServerOptions &options, std::string *error) override;
        bool listen(std::string *error) override;
        PollResult poll(std::vector<uint8_t> &packet, std::string *error) override;
        bool handshake_completed() const noexcept override;
        bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error) override;
        bool has_received_stream_data() const noexcept override;
        int64_t received_stream_id() const noexcept override;
        const std::vector<uint8_t> &received_stream_data() const noexcept override;
        void clear_received_stream_data() noexcept override;
        std::vector<StreamData> take_received_streams() override;
        uint16_t local_port() const noexcept override;
        int native_handle() const noexcept override;
        void close() noexcept override;

    private:
        static ngtcp2_conn *get_conn(ngtcp2_crypto_conn_ref *ref);
        static int recv_stream(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t, const uint8_t *data, size_t len,
                               void *user_data, void *);
        static int handshake_done(ngtcp2_conn *, void *user_data);
        bool create_connection(const yuan::net::UdpDatagram &datagram, std::string *error);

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
        StreamInbox inbox_;
        bool handshake_seen_ = false;
    };

    class MultiServerConnection final : public ServerConnection
    {
    public:
        using CidRegisterFn = std::function<void(const std::string &, uint64_t)>;

        MultiServerConnection(uint64_t id, yuan::net::UdpSocket *socket, std::mutex *send_mutex, SSL_CTX *ssl_ctx,
                              uint16_t local_port, CidRegisterFn register_cid);
        ~MultiServerConnection() override;

        bool initialize(const ngtcp2_pkt_hd &initial_header, const yuan::net::InetAddress &peer,
                        ngtcp2_cid &server_scid_out, std::string *error);
        PollResult handle_datagram(const yuan::net::UdpDatagram &datagram, std::string *error);
        bool closed() const noexcept;

        uint64_t connection_id() const noexcept override;
        PollResult poll(std::vector<uint8_t> &packet, std::string *error) override;
        bool handshake_completed() const noexcept override;
        bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error) override;
        std::vector<StreamData> take_received_streams() override;
        void close() noexcept override;

    private:
        static ngtcp2_conn *get_conn(ngtcp2_crypto_conn_ref *ref);
        static int recv_stream(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t, const uint8_t *data, size_t len,
                               void *user_data, void *);
        static int handshake_done(ngtcp2_conn *, void *user_data);
        static int new_cid_cb(ngtcp2_conn *conn, ngtcp2_cid *cid, ngtcp2_stateless_reset_token *token, size_t len,
                              void *user_data);

        uint64_t id_ = 0;
        yuan::net::UdpSocket *socket_ = nullptr;
        std::mutex *send_mutex_ = nullptr;
        SSL_CTX *ssl_ctx_ = nullptr;
        uint16_t local_port_ = 0;
        CidRegisterFn register_cid_;
        mutable std::mutex mutex_;
        bool closed_ = false;
        sockaddr_in local_addr_{};
        sockaddr_in remote_addr_{};
        ngtcp2_path path_{};
        yuan::net::InetAddress remote_address_;
        SSL *ssl_ = nullptr;
        ngtcp2_crypto_ossl_ctx *crypto_ctx_ = nullptr;
        ngtcp2_conn *conn_ = nullptr;
        ngtcp2_crypto_conn_ref conn_ref_{};
        int64_t pending_stream_id_ = -1;
        std::vector<uint8_t> pending_write_;
        StreamInbox inbox_;
        bool handshake_seen_ = false;
    };

    class MultiServerEndpoint final : public ServerEndpoint
    {
    public:
        ~MultiServerEndpoint() override;

        bool configure(const ServerOptions &options, std::string *error) override;
        bool listen(std::string *error) override;
        uint16_t local_port() const noexcept override;
        int native_handle() const noexcept override;
        PollResult poll(std::vector<std::shared_ptr<ServerConnection>> &connections, std::string *error) override;
        void close() noexcept override;

    private:
        void register_cid(const std::string &cid_key, uint64_t conn_id);
        std::shared_ptr<MultiServerConnection> find_or_create_connection(const yuan::net::UdpDatagram &datagram,
                                                                         std::string *error);

        ServerOptions options_;
        std::unique_ptr<yuan::net::UdpSocket> socket_;
        std::mutex send_mutex_;
        uint16_t local_port_ = 0;
        SSL_CTX *ssl_ctx_ = nullptr;
        uint64_t next_connection_id_ = 1;
        std::mutex map_mutex_;
        std::unordered_map<uint64_t, std::shared_ptr<MultiServerConnection>> connections_;
        std::unordered_map<std::string, uint64_t> cid_to_conn_id_;
    };
#endif

} // namespace yuan::net::quic
