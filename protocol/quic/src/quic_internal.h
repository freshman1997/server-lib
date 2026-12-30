#pragma once

#include "quic_transport.h"
#include "quic_timing.h"
#include "net/socket/socket_ops.h"
#include "net/socket/udp_socket.h"
#include "logger.h"
#include "base/platform.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <ws2tcpip.h>
#include <wincrypt.h>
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

#if YUAN_QUIC_BACKEND_READY
#include "quic_stream_inbox.h"
#include "quic_stream_queue.h"
#endif

namespace yuan::net::quic
{

    class QuicUtils
    {
    public:
        QuicUtils() = delete;

        static constexpr std::size_t kServerCidLen = 8;

        static void request_udp_send_buffer(const UdpSocket &socket)
        {
            // Absorb high-BDP bursts; the OS can cap the size below this request.
            if (!socket::set_send_buffer_size(socket.native_handle(), 4 * 1024 * 1024)) {
                const int error = platform::GetLastNativeError();
                LOG_DEBUG("[quic] could not enlarge UDP send buffer: error={} ({})",
                          error, platform::DescribeNativeError(error));
            }
            if (!socket::set_recv_buffer_size(socket.native_handle(), 4 * 1024 * 1024)) {
                const int error = platform::GetLastNativeError();
                LOG_DEBUG("[quic] could not enlarge UDP recv buffer: error={} ({})",
                          error, platform::DescribeNativeError(error));
            }
        }

        static void log(const char *event, const std::string &detail = {})
        {
            if (detail.empty()) {
                LOG_INFO("[quic] {}", event);
            } else {
                LOG_INFO("[quic] {} detail={}", event, detail);
            }
        }

        static socklen_t sockaddr_len(const sockaddr_storage &addr) noexcept
        {
            return addr.ss_family == AF_INET6 ? static_cast<socklen_t>(sizeof(sockaddr_in6))
                                              : static_cast<socklen_t>(sizeof(sockaddr_in));
        }

        static bool make_sockaddr(const std::string &ip, uint16_t port, sockaddr_storage &out) noexcept
        {
            std::memset(&out, 0, sizeof(out));
            if (InetAddress::is_valid_ipv6(ip)) {
                auto *addr6 = reinterpret_cast<sockaddr_in6 *>(&out);
                addr6->sin6_family = AF_INET6;
                addr6->sin6_port = htons(port);
                return inet_pton(AF_INET6, ip.c_str(), &addr6->sin6_addr) == 1;
            }
            if (InetAddress::is_valid_ipv4(ip)) {
                auto *addr4 = reinterpret_cast<sockaddr_in *>(&out);
                addr4->sin_family = AF_INET;
                addr4->sin_port = htons(port);
                return inet_pton(AF_INET, ip.c_str(), &addr4->sin_addr) == 1;
            }
            return false;
        }

        static sockaddr_storage make_sockaddr(const InetAddress &addr) noexcept
        {
            return addr.to_sockaddr();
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
        static ngtcp2_tstamp now_ns() noexcept
        {
            static std::atomic<ngtcp2_tstamp> high_water{0};
            const auto raw = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
            const ngtcp2_tstamp candidate = raw > 0 ? static_cast<ngtcp2_tstamp>(raw) : 1;
            ngtcp2_tstamp prev = high_water.load(std::memory_order_relaxed);
            while (candidate > prev &&
                   !high_water.compare_exchange_weak(prev, candidate, std::memory_order_relaxed)) {
            }
            return candidate > prev ? candidate : prev;
        }

        static ngtcp2_path make_path(sockaddr_storage &local, sockaddr_storage &remote, void *user_data = nullptr)
        {
            ngtcp2_path path{};
            path.local.addr = reinterpret_cast<sockaddr *>(&local);
            path.local.addrlen = sockaddr_len(local);
            path.remote.addr = reinterpret_cast<sockaddr *>(&remote);
            path.remote.addrlen = sockaddr_len(remote);
            path.user_data = user_data;
            return path;
        }

        static ngtcp2_transport_params default_transport_params()
        {
            ngtcp2_transport_params params{};
            ngtcp2_transport_params_default(&params);
            params.initial_max_streams_bidi = 64;
            // The node forwards long-lived TCP streams. Keep the receive
            // windows above a typical WAN bandwidth-delay product; the
            // product-level write queues still provide the memory bound.
            params.initial_max_stream_data_bidi_local = 8 * 1024 * 1024;
            params.initial_max_stream_data_bidi_remote = 8 * 1024 * 1024;
            params.initial_max_data = 64 * 1024 * 1024;
            return params;
        }

        // An idle direct path remains usable through NAT while the peer is
        // reachable, and detects hard peer crashes/exits promptly.
        static constexpr auto p2p_idle_timeout = 6 * NGTCP2_SECONDS;
        static constexpr auto p2p_keep_alive = 1500 * NGTCP2_MILLISECONDS;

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
        inline static thread_local StreamQueue *aggregate_queue = nullptr;
        static bool channel_binding(SSL *ssl, std::string_view protocol, ChannelBinding &out)
        {
            const unsigned char *selected = nullptr;
            unsigned int size = 0;
            SSL_get0_alpn_selected(ssl, &selected, &size);
            if (!size || size != protocol.size() || std::memcmp(selected, protocol.data(), size) != 0)
                return false;
            // RFC 9266 tls-exporter: 32 bytes, empty context, never early data.
            constexpr char label[] = "EXPORTER-Channel-Binding";
            return SSL_export_keying_material(ssl, out.data(), out.size(), label, sizeof(label) - 1,
                                              nullptr, 0, 1) == 1;
        }



        template<class Owner>
        static void stream_callbacks(ngtcp2_callbacks &callbacks)
        {
            callbacks.acked_stream_data_offset = [](ngtcp2_conn *, int64_t id, uint64_t offset,
                                                     uint64_t len, void *user, void *) {
                static_cast<Owner *>(user)->outbox_.acknowledge(id, offset + len);
                return 0;
            };
            callbacks.stream_close = [](ngtcp2_conn *conn, uint32_t, int64_t id, uint64_t, void *user, void *) {
                static_cast<Owner *>(user)->outbox_.release(id);
                if (!(id & 2) && !ngtcp2_conn_is_local_stream2(conn, id))
                    ngtcp2_conn_extend_max_streams_bidi(conn, 1);
                return 0;
            };
            callbacks.stream_reset = [](ngtcp2_conn *, int64_t id, uint64_t, uint64_t code, void *user, void *) {
                auto *owner = static_cast<Owner *>(user);
                owner->outbox_.cancel(id);
                owner->inbox_.reset(id, code);
                return 0;
            };
        }

        template<class Owner>
        static void configure_datagrams(bool enabled, ngtcp2_transport_params &params, ngtcp2_callbacks &callbacks)
        {
            if (!enabled)
                return;
            // Includes the frame type and length, not just payload bytes.
            params.max_datagram_frame_size = kMaxDatagramPayload + 3;
            callbacks.recv_datagram = [](ngtcp2_conn *, uint32_t flags, const uint8_t *data, size_t size, void *user) {
                if (!(flags & NGTCP2_DATAGRAM_FLAG_0RTT))
                    static_cast<Owner *>(user)->inbox_.push_datagram(data, size);
                return 0;
            };
        }

        enum class PacketSend { sent, blocked, dropped, failed };

        static void configure_crypto_callbacks(ngtcp2_callbacks &callbacks)
        {
            callbacks.encrypt = [](uint8_t *dest, const ngtcp2_crypto_aead *aead,
                                   const ngtcp2_crypto_aead_ctx *ctx, const uint8_t *data, size_t size,
                                   const uint8_t *nonce, size_t nonce_size, const uint8_t *aad, size_t aad_size) {
                return measure<TimingStage::encrypt>([&] {
                    return ngtcp2_crypto_encrypt_cb(dest, aead, ctx, data, size, nonce, nonce_size, aad, aad_size);
                }, size);
            };
            callbacks.decrypt = [](uint8_t *dest, const ngtcp2_crypto_aead *aead,
                                   const ngtcp2_crypto_aead_ctx *ctx, const uint8_t *data, size_t size,
                                   const uint8_t *nonce, size_t nonce_size, const uint8_t *aad, size_t aad_size) {
                return measure<TimingStage::decrypt>([&] {
                    return ngtcp2_crypto_decrypt_cb(dest, aead, ctx, data, size, nonce, nonce_size, aad, aad_size);
                }, size);
            };
            callbacks.hp_mask = [](uint8_t *dest, const ngtcp2_crypto_cipher *hp,
                                   const ngtcp2_crypto_cipher_ctx *ctx, const uint8_t *sample) {
                return measure<TimingStage::header_mask>([&] { return ngtcp2_crypto_hp_mask_cb(dest, hp, ctx, sample); });
            };
        }

        static void notify_shutdown(ngtcp2_conn *conn, UdpSocket *socket, const InetAddress &peer,
                                    std::mutex *send_mutex = nullptr) noexcept
        {
            if (!conn || !socket || !ngtcp2_conn_get_handshake_completed2(conn) ||
                ngtcp2_conn_in_closing_period2(conn) || ngtcp2_conn_in_draining_period2(conn))
                return;

            ngtcp2_ccerr reason;
            ngtcp2_ccerr_default(&reason);
            ngtcp2_ccerr_set_application_error(&reason, 0, nullptr, 0);
            std::array<uint8_t, 1500> packet{};
            const auto written = ngtcp2_conn_write_connection_close(conn, nullptr, nullptr, packet.data(),
                                                                      packet.size(), &reason, now_ns());
            if (written <= 0)
                return;
            std::unique_lock<std::mutex> lock;
            if (send_mutex)
                lock = std::unique_lock(*send_mutex);
            socket->send_to(peer, packet.data(), static_cast<std::size_t>(written));
            socket->send_to(peer, packet.data(), static_cast<std::size_t>(written));
        }

        static PacketSend send_packet(UdpSocket &socket, const InetAddress &peer, const uint8_t *data,
                                      std::size_t size, const char *role, std::string *error,
                                      std::mutex *send_mutex = nullptr, bool log_block = true)
        {
            std::unique_lock<std::mutex> lock;
            if (send_mutex)
                lock = std::unique_lock(*send_mutex);
            int sent;
            int code;
            do {
                sent = measure<TimingStage::udp_send>([&] {
                    const int result = socket.send_to(peer, data, size);
                    code = result < 0 ? platform::GetLastNativeError() : 0;
                    return result;
                });
            } while (platform::ClassifyNativeError(code) == platform::NativeError::interrupted);
            if (lock.owns_lock())
                lock.unlock();

            if (sent >= 0 && static_cast<std::size_t>(sent) == size) [[likely]]
                return PacketSend::sent;

            const auto kind = platform::ClassifyNativeError(code);
            if (kind == platform::NativeError::would_block || kind == platform::NativeError::no_buffer_space) [[likely]] {
                if (log_block)
                    LOG_DEBUG("[quic] {} UDP send blocked: error={} ({}) bytes={}",
                              role, code, platform::DescribeNativeError(code), size);
                return PacketSend::blocked;
            }
            if (kind == platform::NativeError::message_too_large) {
                // Retrying the same oversized packet cannot work. Let ngtcp2
                // recover its frames or fall back from a failed MTU probe.
                LOG_DEBUG("[quic] {} UDP packet dropped: error={} ({}) bytes={}",
                          role, code, platform::DescribeNativeError(code), size);
                return PacketSend::dropped;
            }
            if (error) {
                *error = std::string("QUIC ") + role + " UDP send failed: " +
                    (sent < 0 ? std::to_string(code) + " (" + platform::DescribeNativeError(code) + ")" : "short send") +
                    " bytes=" + std::to_string(size);
            }
            return PacketSend::failed;
        }

        static ngtcp2_ssize write_aggregate_packet(ngtcp2_conn *conn, ngtcp2_path *path,
                                                    ngtcp2_pkt_info *info, uint8_t *dest, size_t size,
                                                    ngtcp2_tstamp timestamp, void *user_data)
        {
            (void)user_data;
            auto *queue = aggregate_queue;
            if (!queue)
                return NGTCP2_ERR_CALLBACK_FAILURE;
            return queue->write_packet(conn, path, dest, size, timestamp);
        }


        static DatagramResult send_datagram(ngtcp2_conn *conn, ngtcp2_path &path, UdpSocket &socket,
                                             const InetAddress &peer, const std::vector<uint8_t> &payload,
                                             const StreamQueue &queue, std::mutex *send_mutex = nullptr)
        {
            const auto *remote = ngtcp2_conn_get_remote_transport_params2(conn);
            if (!remote || !remote->max_datagram_frame_size)
                return DatagramResult::unsupported;
            if (payload.size() > kMaxDatagramPayload ||
                payload.size() + 1 + (payload.size() < 64 ? 1 : 2) > remote->max_datagram_frame_size)
                return DatagramResult::too_large;
            if (!queue.pending_packets.empty())
                return DatagramResult::blocked;

            std::array<uint8_t, 4096> output{};
            ngtcp2_pkt_info info{};
            uint8_t empty = 0;
            ngtcp2_vec vec{payload.empty() ? &empty : const_cast<uint8_t *>(payload.data()), payload.size()};
            int accepted = 0;
            const auto now = now_ns();
            const auto written = measure<TimingStage::write_packet>([&] {
                return ngtcp2_conn_writev_datagram(conn, &path, &info, output.data(), output.size(),
                    &accepted, NGTCP2_WRITE_DATAGRAM_FLAG_NONE, 0, &vec, 1, now);
            });
            if (written == NGTCP2_ERR_INVALID_ARGUMENT)
                return DatagramResult::too_large;
            if (written == NGTCP2_ERR_INVALID_STATE)
                return DatagramResult::unsupported;
            if (written < 0)
                return DatagramResult::failed;
            if (written == 0)
                return DatagramResult::blocked;

            const auto status = send_packet(socket, peer, output.data(), static_cast<std::size_t>(written),
                                            "DATAGRAM", nullptr, send_mutex);
            ngtcp2_conn_update_pkt_tx_time(conn, now);
            if (status == PacketSend::failed)
                return DatagramResult::failed;
            if (status != PacketSend::sent)
                return DatagramResult::blocked;
            return accepted ? DatagramResult::sent : DatagramResult::blocked;
        }

        static bool send(ngtcp2_conn *conn, ngtcp2_path *path, UdpSocket &socket, const InetAddress &peer,
                         StreamQueue &queue, int64_t id, std::span<const uint8_t> bytes, bool fin,
                         std::string *error, std::mutex *mutex = nullptr)
        {
            if (!queue.enqueue(id, bytes, fin, error))
                return false;
            return flush_poll_response(conn, path, socket, peer, queue, nullptr, true, "send", error, mutex)
                   != PollResult::failed;
        }

        static PollResult flush_poll_response(ngtcp2_conn *conn, ngtcp2_path *path, yuan::net::UdpSocket &socket,
                                              const yuan::net::InetAddress &peer, StreamQueue &queue,
                                              std::vector<uint8_t> *packet,
                                              bool idle_when_empty, const char *role, std::string *error,
                                              std::mutex *send_mutex = nullptr)
        {
            const auto timestamp = now_ns();
            if (ngtcp2_conn_get_expiry2(conn) <= timestamp) [[unlikely]] {
                const int expiry = ngtcp2_conn_handle_expiry(conn, timestamp);
                if (expiry != 0) [[unlikely]] {
                    if (error)
                        *error = std::string("QUIC connection expired: ") + ngtcp2_strerror(expiry);
                    return PollResult::failed;
                }
            }
            if (!queue.pending_packets.empty()) [[unlikely]] {
                const auto pending_burst = std::clamp(queue.burst_target, 1u, 16u);
                bool sent_any = false;
                for (unsigned i = 0; i < pending_burst && !queue.pending_packets.empty(); ++i) {
                    auto &pending = queue.pending_packets.front();
                    const auto status = send_packet(socket, pending.destination, pending.bytes.data(),
                                                    pending.bytes.size(), role, error, send_mutex, false);
                    if (status == PacketSend::blocked)
                    {
                        queue.note_burst_blocked();
                        return sent_any ? PollResult::received : PollResult::idle;
                    }
                    if (status == PacketSend::failed)
                        return PollResult::failed;
                    if (status == PacketSend::sent && packet && !sent_any)
                        *packet = std::move(pending.bytes);
                    queue.pending_packets.pop_front();
                    sent_any = sent_any || status == PacketSend::sent;
                    if (status == PacketSend::sent)
                        queue.note_burst_sent();
                    ngtcp2_conn_update_pkt_tx_time(conn, timestamp);
                }
                return sent_any ? PollResult::received : PollResult::idle;
            }

            // Generate a bounded burst in one ngtcp2 call. The output is
            // still split into independent UDP datagrams below, so this path
            // is safe before a native GSO sender is available.
            const auto payload = ngtcp2_conn_get_path_max_tx_udp_payload_size2(conn);
            const auto aggregate_packets = queue.choose_burst(ngtcp2_conn_get_send_quantum2(conn), payload);
            const auto output_size = std::min<std::size_t>(64 * 1024, std::max<std::size_t>(4096, payload * aggregate_packets));
            // Avoid zero-initializing 64 KiB on every poll; ngtcp2 only populates
            // [0, written) and callers only read within that range.
            std::array<uint8_t, 64 * 1024> output;
            size_t segment_size = 0;
            auto *previous_queue = aggregate_queue;
            aggregate_queue = &queue;
            const auto written = measure<TimingStage::write_packet>([&] {
                ngtcp2_pkt_info info{};
                return ngtcp2_conn_write_aggregate_pkt2(conn, path, &info, output.data(), output_size,
                    &segment_size, &QuicUtils::write_aggregate_packet, aggregate_packets, timestamp);
            });
            aggregate_queue = previous_queue;
            if (written < 0) [[unlikely]] {
                if (error)
                    *error = std::string("ngtcp2 ") + role + " write packet failed: " +
                        ngtcp2_strerror(static_cast<int>(written));
                return PollResult::failed;
            }
            if (written > 0) {
                const auto total = static_cast<std::size_t>(written);
                const auto stride = segment_size ? segment_size : total;
                if (stride < total && socket.gso_enabled()) {
                    std::unique_lock<std::mutex> lock;
                    if (send_mutex)
                        lock = std::unique_lock(*send_mutex);
                    int sent;
                    int code;
                    do {
                        sent = measure<TimingStage::udp_send>([&] {
                            const int result = socket.send_to_gso(peer, output.data(), total, stride);
                            code = result < 0 ? platform::GetLastNativeError() : 0;
                            return result;
                        });
                    } while (platform::ClassifyNativeError(code) == platform::NativeError::interrupted);
                    if (lock.owns_lock())
                        lock.unlock();

                    if (sent >= 0 && static_cast<std::size_t>(sent) == total) {
                        queue.note_burst_sent();
                        ngtcp2_conn_update_pkt_tx_time(conn, timestamp);
                        if (packet)
                            packet->assign(output.begin(), output.begin() + std::min(stride, total));
                        return PollResult::received;
                    }
                    const auto kind = platform::ClassifyNativeError(code);
                    if (kind == platform::NativeError::would_block || kind == platform::NativeError::no_buffer_space) {
                        queue.note_burst_blocked();
                        std::size_t offset = 0;
                        while (offset < total) {
                            const auto remaining = std::min(stride, total - offset);
                            queue.pending_packets.push_back(StreamQueue::PendingPacket{
                                peer, {output.begin() + offset, output.begin() + offset + remaining}});
                            offset += remaining;
                        }
                        ngtcp2_conn_update_pkt_tx_time(conn, timestamp);
                        return PollResult::received;
                    }
                    LOG_DEBUG("[quic] {} UDP GSO unavailable, falling back to per-packet send: error={} ({}) bytes={} stride={}",
                              role, code, platform::DescribeNativeError(code), total, stride);
                    socket.disable_gso();
                }
                std::size_t offset = 0;
                bool sent_any = false;
                while (offset < total) {
                    const auto count = std::min(stride, total - offset);
                    const auto status = send_packet(socket, peer, output.data() + offset, count,
                                                    role, error, send_mutex, offset == 0);
                    if (status == PacketSend::failed)
                        return PollResult::failed;
                    if (status == PacketSend::blocked) {
                        queue.note_burst_blocked();
                        while (offset < total) {
                            const auto remaining = std::min(stride, total - offset);
                            queue.pending_packets.push_back(StreamQueue::PendingPacket{
                                peer, {output.begin() + offset, output.begin() + offset + remaining}});
                            offset += remaining;
                        }
                        break;
                    }
                    if (status == PacketSend::dropped) {
                        if (!sent_any)
                            return PollResult::idle;
                        break;
                    }
                    sent_any = true;
                    queue.note_burst_sent();
                    offset += count;
                }
                ngtcp2_conn_update_pkt_tx_time(conn, timestamp);
                if (packet)
                    packet->assign(output.begin(), output.begin() + std::min(stride, total));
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
        void notify_shutdown() noexcept override;
        DatagramResult send_datagram(const std::vector<uint8_t> &payload) override;
        std::vector<std::vector<uint8_t>> take_received_datagrams() override;
        std::size_t write_capacity(uint64_t id) const noexcept override;
        void set_manual_receive_credit() override
        {
            manual_receive_credit_ = true;
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
            inbox_.set_events_only();
#endif
        }
        void release_receive_credit(uint64_t id, std::size_t size) override;
        PollResult input_datagram(const UdpDatagram &datagram, std::string *error) override;
        bool channel_binding(std::string_view protocol, ChannelBinding &out) const override;

        bool configure(const Options &options, std::string *error) override;
        bool attach_udp_socket(yuan::net::UdpSocket *socket, std::string *error) override;
        bool connect(std::string *error) override;
        bool open_stream(uint64_t &stream_id, std::string *error) override;
        bool write(uint64_t stream_id, const std::vector<uint8_t> &data, std::string *error) override;
        bool write_bytes(uint64_t stream_id, std::span<const uint8_t> data, std::string *error) override;
        bool half_close_stream(uint64_t stream_id, std::string *error) override;
        bool reset_stream(uint64_t stream_id, uint64_t app_error_code, std::string *error) override;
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
        uint64_t rtt_ms() const noexcept override;
        void close() noexcept override;

    private:
        bool init_tls_session(std::string *error);
        bool open_socket(std::string *error);
        PollResult process_datagram(std::span<const uint8_t> payload, const InetAddress &peer,
                                    std::vector<uint8_t> *packet, std::string *error);
#if YUAN_QUIC_HAS_NGTCP2 && YUAN_QUIC_HAS_OPENSSL_BACKEND
        static ngtcp2_conn *get_conn(ngtcp2_crypto_conn_ref *ref);
        static int recv_stream_data_cb(ngtcp2_conn *, uint32_t, int64_t stream_id, uint64_t, const uint8_t *data,
                                       size_t len, void *user_data, void *);
        bool init_ngtcp2_connection(std::string *error);
#endif

        Options options_;
        bool manual_receive_credit_ = false;
        State state_ = State::disabled;
        std::unique_ptr<UdpSocket> owned_socket_;
        UdpSocket *socket_ = nullptr;
        // Keep space for a full UDP datagram without allocating or clearing it per poll.
        std::array<uint8_t, 64 * 1024> receive_buffer_;
        uint16_t local_port_ = 0;
        ConnectionPhase phase_ = ConnectionPhase::idle;
        bool tls_ready_ = false;
        sockaddr_storage local_addr_{};
        sockaddr_storage remote_addr_{};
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
        friend class QuicUtils;
#if YUAN_QUIC_BACKEND_READY
        StreamQueue outbox_;
#endif
        StreamInbox inbox_;
#endif
    };

#if YUAN_QUIC_BACKEND_READY
    class SingleServer final : public Server
    {
    public:
        ~SingleServer() override;
        DatagramResult send_datagram(const std::vector<uint8_t> &payload) override;
        std::vector<std::vector<uint8_t>> take_received_datagrams() override;

        bool configure(const ServerOptions &options, std::string *error) override;
        bool listen(std::string *error) override;
        PollResult poll(std::vector<uint8_t> &packet, std::string *error) override;
        bool handshake_completed() const noexcept override;
        bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error) override;
        bool half_close_stream(int64_t stream_id, std::string *error) override;
        bool reset_stream(int64_t stream_id, uint64_t app_error_code, std::string *error) override;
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
        sockaddr_storage local_addr_{};
        sockaddr_storage remote_addr_{};
        ngtcp2_path path_{};
        yuan::net::InetAddress remote_address_;
        SSL_CTX *ssl_ctx_ = nullptr;
        SSL *ssl_ = nullptr;
        ngtcp2_crypto_ossl_ctx *crypto_ctx_ = nullptr;
        ngtcp2_conn *conn_ = nullptr;
        ngtcp2_crypto_conn_ref conn_ref_{};
        friend class QuicUtils;
        StreamQueue outbox_;
        StreamInbox inbox_;
    };

    class MultiServerConnection final : public ServerConnection
    {
    public:
        using CidRegisterFn = std::function<void(const std::string &, uint64_t)>;

        MultiServerConnection(uint64_t id, yuan::net::UdpSocket *socket, std::mutex *send_mutex, SSL_CTX *ssl_ctx,
                              uint16_t local_port, CidRegisterFn register_cid);
        ~MultiServerConnection() override;
        void notify_shutdown() noexcept override;
        DatagramResult send_datagram(const std::vector<uint8_t> &payload) override;
        std::vector<std::vector<uint8_t>> take_received_datagrams() override;
        std::size_t write_capacity(uint64_t id) const noexcept override;
        void set_manual_receive_credit() override;
        void release_receive_credit(uint64_t id, std::size_t size) override;
        bool channel_binding(std::string_view protocol, ChannelBinding &out) const override;

        bool initialize(const ngtcp2_pkt_hd &initial_header, const yuan::net::InetAddress &peer,
                        ngtcp2_cid &server_scid_out, const ServerOptions &options, std::string *error);
        PollResult handle_datagram(const yuan::net::UdpDatagram &datagram, std::string *error);
        bool closed() const noexcept;

        uint64_t connection_id() const noexcept override;
        bool open_stream(uint64_t &stream_id, std::string *error) override;
        PollResult poll(std::vector<uint8_t> &packet, std::string *error) override;
        bool handshake_completed() const noexcept override;
        bool write(int64_t stream_id, const std::vector<uint8_t> &data, std::string *error) override;
        bool write_bytes(int64_t stream_id, std::span<const uint8_t> data, std::string *error) override;
        bool half_close_stream(int64_t stream_id, std::string *error) override;
        bool reset_stream(int64_t stream_id, uint64_t app_error_code, std::string *error) override;
        std::vector<StreamData> take_received_streams() override;
        uint64_t rtt_ms() const noexcept override;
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
        // Endpoint lookups hold map_mutex_; CID callbacks take it under mutex_.
        // Publish closure without requiring the reverse lock order.
        std::atomic<bool> closed_{false};
        bool closed_by_peer_ = false;
        bool manual_receive_credit_ = false;
        bool datagrams_enabled_ = false;
        sockaddr_storage local_addr_{};
        sockaddr_storage remote_addr_{};
        ngtcp2_path path_{};
        yuan::net::InetAddress remote_address_;
        SSL *ssl_ = nullptr;
        ngtcp2_crypto_ossl_ctx *crypto_ctx_ = nullptr;
        ngtcp2_conn *conn_ = nullptr;
        ngtcp2_crypto_conn_ref conn_ref_{};
        friend class QuicUtils;
        StreamQueue outbox_;
        StreamInbox inbox_{StreamInbox::Mode::events_only};
    };

    class MultiServerEndpoint final : public ServerEndpoint
    {
    public:
        ~MultiServerEndpoint() override;
        PollResult input_datagram(const UdpDatagram &datagram, std::string *error) override;

        bool configure(const ServerOptions &options, std::string *error) override;
        bool attach_udp_socket(yuan::net::UdpSocket *socket, std::string *error) override;
        bool listen(std::string *error) override;
        uint16_t local_port() const noexcept override;
        int native_handle() const noexcept override;
        PollResult poll(std::vector<std::shared_ptr<ServerConnection>> &connections, std::string *error) override;
        void close() noexcept override;

    private:
        void register_cid(const std::string &cid_key, uint64_t conn_id);
        PollResult process_datagram(const UdpDatagram &datagram, std::string *error);
        std::shared_ptr<MultiServerConnection> find_or_create_connection(const yuan::net::UdpDatagram &datagram,
                                                                         std::string *error);

        ServerOptions options_;
        std::unique_ptr<UdpSocket> owned_socket_;
        UdpSocket *socket_ = nullptr;
        UdpDatagram receive_datagram_;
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
