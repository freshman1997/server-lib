#pragma once

#include "base/buffer/buffer_chain.h"
#include "net/socket/inet_address.h"
#include <ngtcp2/ngtcp2.h>
#include <algorithm>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace yuan::net::quic
{
    // Connection-thread only. ngtcp2 borrows submitted buffers until ACK or stream close.
    class StreamQueue
    {
        struct Stream {
            buffer::BufferChain pending;
            buffer::BufferChain in_flight;
            size_t submitted = 0; // Prefix of pending.front() still borrowed by ngtcp2.
            uint64_t released = 0;
            bool fin = false;
            bool scheduled = false;

            size_t retained() const { return pending.readable_bytes() + in_flight.readable_bytes(); }
        };
        std::unordered_map<int64_t, Stream> streams_;
        std::deque<int64_t> ready_;
        size_t retained_ = 0;

    public:
        struct PendingPacket {
            InetAddress destination;
            std::vector<uint8_t> bytes;
        };

        // Generated packets remain individually addressable. This permits
        // aggregate ngtcp2 generation while retaining one-UDP-datagram
        // semantics on platforms without GSO.
        std::deque<PendingPacket> pending_packets;

        // Connection-thread-only pacing state. The target grows slowly while
        // UDP accepts bursts and is cut immediately when the socket blocks.
        unsigned burst_target = 2;
        unsigned burst_successes = 0;

        unsigned choose_burst(size_t send_quantum, size_t payload) const noexcept
        {
            constexpr unsigned min_burst = 1;
            constexpr unsigned max_burst = 32;
            const auto quantum_burst = payload ? static_cast<unsigned>((send_quantum + payload - 1) / payload) : min_burst;
            const auto congestion_hint = std::clamp(quantum_burst, min_burst, max_burst);
            return std::clamp(std::min(burst_target, congestion_hint), min_burst, max_burst);
        }

        void note_burst_sent() noexcept
        {
            if (++burst_successes >= 4) {
                burst_successes = 0;
                burst_target = std::min<unsigned>(burst_target + 2, 32);
            }
        }

        void note_burst_blocked() noexcept
        {
            burst_successes = 0;
            burst_target = std::max<unsigned>(burst_target / 2, 1);
        }

        size_t write_capacity(int64_t id) const noexcept
        {
            constexpr size_t per_stream = 8 * 1024 * 1024;
            constexpr size_t total_capacity = 32 * 1024 * 1024;
            if (retained_ >= total_capacity)
                return 0;
            const size_t available = total_capacity - retained_;
            const auto it = streams_.find(id);
            if (it == streams_.end())
                return std::min(per_stream, available);
            const auto &stream = it->second;
            if (stream.fin || stream.pending.size() + stream.in_flight.size() >= 4096)
                return 0;
            if (stream.retained() >= per_stream)
                return 0;
            return std::min(per_stream - stream.retained(), available);
        }

        bool enqueue(int64_t id, std::span<const uint8_t> bytes, bool fin, std::string *error)
        {
            const auto it = streams_.find(id);
            const bool closed = it != streams_.end() && it->second.fin;
            if (closed || bytes.size() > write_capacity(id)) {
                if (error)
                    *error = closed ? "QUIC write side closed" : "QUIC send queue full";
                return false;
            }
            if (bytes.empty() && !fin)
                return true;
            auto &stream = streams_[id];
            if (!bytes.empty()) {
                stream.pending.push_back(std::make_unique<buffer::ByteBuffer>(bytes.data(), bytes.size()));
                retained_ += bytes.size();
            }
            stream.fin = fin;
            if (!stream.scheduled) {
                ready_.push_back(id);
                stream.scheduled = true;
            }
            return true;
        }

        void acknowledge(int64_t id, uint64_t end)
        {
            auto it = streams_.find(id);
            if (it == streams_.end())
                return;
            auto &stream = it->second;
            while (const auto *block = stream.in_flight.front()) {
                const auto size = block->readable_bytes();
                if (stream.released + size > end)
                    break;
                retained_ -= size;
                stream.released += size;
                stream.in_flight.pop_front();
            }
        }

        void cancel(int64_t id)
        {
            auto it = streams_.find(id);
            if (it != streams_.end()) {
                it->second.scheduled = false;
                it->second.fin = true;
            }
        }

        void release(int64_t id)
        {
            if (auto it = streams_.find(id); it != streams_.end()) {
                retained_ -= it->second.retained();
                streams_.erase(it);
            }
        }

        ngtcp2_ssize write_packet(ngtcp2_conn *conn, ngtcp2_path *path, uint8_t *out, size_t size,
                                  ngtcp2_tstamp now)
        {
            ngtcp2_pkt_info info{};
            // Try each runnable stream once, then give ACK/control packets a turn.
            for (auto count = ready_.size(); count; --count) {
                const auto id = ready_.front();
                ready_.pop_front();
                auto it = streams_.find(id);
                if (it == streams_.end() || !it->second.scheduled)
                    continue;
                auto &stream = it->second;
                auto *block = stream.pending.front();
                ngtcp2_vec vec{};
                if (block) {
                    vec = {reinterpret_cast<uint8_t *>(block->read_ptr()) + stream.submitted,
                           block->readable_bytes() - stream.submitted};
                }
                // A separate zero-length FIN cannot overtake a partial data write.
                ngtcp2_ssize consumed = -1;
                const auto written = ngtcp2_conn_writev_stream(conn, path, &info, out, size, &consumed,
                    block ? NGTCP2_WRITE_STREAM_FLAG_NONE : NGTCP2_WRITE_STREAM_FLAG_FIN,
                    id, block ? &vec : nullptr, block ? 1 : 0, now);
                if (written == NGTCP2_ERR_STREAM_SHUT_WR || written == NGTCP2_ERR_STREAM_NOT_FOUND) {
                    cancel(id);
                    continue;
                }
                if (written > 0 && consumed >= 0) {
                    if (block) {
                        stream.submitted += static_cast<size_t>(consumed);
                        if (stream.submitted == block->readable_bytes()) {
                            stream.in_flight.push_back(stream.pending.pop_front());
                            stream.submitted = 0;
                        }
                    }
                    stream.scheduled = block && (!stream.pending.empty() || stream.fin);
                }
                if (stream.scheduled)
                    ready_.push_back(id);
                if (written != NGTCP2_ERR_STREAM_DATA_BLOCKED && written != 0)
                    return written;
            }
            return ngtcp2_conn_write_pkt(conn, path, &info, out, size, now);
        }
    };
}
