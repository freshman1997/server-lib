#pragma once

#include "quic_transport.h"
#include <ngtcp2/ngtcp2.h>
#include <utility>

namespace yuan::net::quic
{
    class StreamInbox
    {
    public:
        // Only the legacy Server and client expose a flattened byte view.
        enum class Mode { with_legacy_view, events_only };
        explicit StreamInbox(Mode mode = Mode::with_legacy_view) : mode_(mode) {}

        void push(int64_t id, uint64_t offset, const uint8_t *data, std::size_t len, bool fin)
        {
            StreamData event{id, {}, fin};
            event.offset = offset;
            if (len)
                event.data.assign(data, data + len);
            if (mode_ == Mode::with_legacy_view) {
                last_stream_id_ = id;
                last_data_.insert(last_data_.end(), event.data.begin(), event.data.end());
            }
            queue_.push_back(std::move(event));
        }

        void reset(int64_t id, uint64_t code) { queue_.push_back({id, {}, false, true, code}); }

        void push_datagram(const uint8_t *data, std::size_t size)
        {
            if (datagrams_.size() >= 128 || size > kMaxDatagramPayload)
                return;
            auto &payload = datagrams_.emplace_back();
            if (size)
                payload.assign(data, data + size);
        }

        std::vector<std::vector<uint8_t>> take_datagrams() { return std::exchange(datagrams_, {}); }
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
            clear_legacy();
            return std::exchange(queue_, {});
        }

        static void release_credit(ngtcp2_conn *conn, int64_t id, std::size_t size)
        {
            if (!conn || !size)
                return;
            ngtcp2_conn_extend_max_stream_offset(conn, id, size);
            ngtcp2_conn_extend_max_offset(conn, size);
        }

        std::vector<StreamData> consume(ngtcp2_conn *conn)
        {
            auto events = take_all();
            for (const auto &event : events)
                release_credit(conn, event.stream_id, event.data.size());
            return events;
        }

        void clear_all() noexcept
        {
            clear_legacy();
            queue_.clear();
            datagrams_.clear();
        }

    private:
        Mode mode_;
        int64_t last_stream_id_ = -1;
        std::vector<uint8_t> last_data_;
        std::vector<StreamData> queue_;
        std::vector<std::vector<uint8_t>> datagrams_;
    };
}
