#ifndef __YUAN_NET_UDP_CONNECTION_H__
#define __YUAN_NET_UDP_CONNECTION_H__

#include "base/buffer/byte_buffer.h"
#include "net/connection/connection.h"
#include "net/socket/inet_address.h"
#include "timer/timer_handle.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>

namespace yuan::net
{
    class UdpInstance;
    class UdpAdapter;

    struct UdpConnectionOptions
    {
        std::size_t max_datagram_size = 1472;
        std::size_t max_pending_output_bytes = 256 * 1024;
        std::size_t max_pending_output_datagrams = 1024;
        std::uint32_t idle_check_interval_ms = 10000;
        std::uint32_t idle_timeout_checks = 2;
    };

    struct UdpConnectionMetrics
    {
        std::uint64_t datagrams_read = 0;
        std::uint64_t bytes_read = 0;
        std::uint64_t datagrams_written = 0;
        std::uint64_t bytes_written = 0;
        std::uint64_t datagrams_dropped = 0;
        std::uint64_t bytes_dropped = 0;
        std::uint64_t send_errors = 0;
        std::uint64_t receive_errors = 0;
        std::uint64_t active_connections = 0;
        std::uint64_t created_connections = 0;
        std::uint64_t closed_connections = 0;
    };

    class UdpConnection final : public Connection
    {
    public:
        explicit UdpConnection(const InetAddress &addr);
        UdpConnection(const InetAddress &addr, std::unique_ptr<UdpAdapter> adapter);
        ~UdpConnection() override;

        ConnectionState get_connection_state() const override;
        bool is_connected() const override;
        const InetAddress &get_remote_address() const override;
        const InetAddress &get_local_address() const override;

        const InetAddress &peer_address() const noexcept
        {
            return remote_address_;
        }

        void attach_instance(UdpInstance *instance);
        void set_state(ConnectionState state);
        UdpInstance *datagram_instance() const noexcept
        {
            return instance_;
        }

        void deliver_datagram(::yuan::buffer::ByteBuffer packet);
        void on_endpoint_writable();

        void write(const ::yuan::buffer::ByteBuffer &buffer) override;
        void write_owned(::yuan::buffer::ByteBuffer buffer) override;
        void write_and_flush(const ::yuan::buffer::ByteBuffer &buffer) override;
        void write_owned_and_flush(::yuan::buffer::ByteBuffer buffer) override;

        [[nodiscard]] std::size_t pending_output_bytes() const noexcept { return pending_output_bytes_; }
        [[nodiscard]] std::size_t pending_output_datagrams() const noexcept;
        [[nodiscard]] bool output_over_limit() const noexcept { return output_over_limit_; }

        void flush() override;
        void abort() override;
        void close() override;

        void set_connection_handler(std::shared_ptr<ConnectionHandler> handler) override;
        std::shared_ptr<ConnectionHandler> connection_handler() const override
        {
            return connection_handler_;
        }
        bool has_connection_handler() const override
        {
            return static_cast<bool>(connection_handler_);
        }

        void set_ssl_handler(std::shared_ptr<SSLHandler> sslHandler) override;

    private:
        void do_close();
        void on_idle_check();
        void mark_active() noexcept;
        bool encode_with_adapter(const ::yuan::buffer::ByteBuffer &buffer);
        void drain_adapter_pending();
        bool enqueue_datagram(::yuan::buffer::ByteBuffer buffer);
        bool can_enqueue(std::size_t bytes) const noexcept;
        void account_drop(std::size_t bytes);
        void account_send(std::size_t bytes);
        void account_send_error();

        bool active_ = true;
        bool closed_ = false;
        bool is_closing_ = false;
        ConnectionState state_ = ConnectionState::connecting;
        std::uint32_t idle_checks_ = 0;
        InetAddress remote_address_;
        InetAddress local_address_;
        std::unique_ptr<UdpAdapter> adapter_;
        std::shared_ptr<ConnectionHandler> connection_handler_;
        UdpInstance *instance_ = nullptr;
        timer::TimerHandle alive_timer_;
        bool cleanup_done_ = false;
        bool close_notified_ = false;
        std::deque<::yuan::buffer::ByteBuffer> send_queue_;
        std::deque<::yuan::buffer::ByteBuffer> adapter_pending_queue_;
        std::size_t pending_output_bytes_ = 0;
        bool output_over_limit_ = false;
    };
} // namespace yuan::net

#endif
