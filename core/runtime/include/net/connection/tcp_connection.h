#ifndef __YUAN_NET_TCP_CONNECTION_H__
#define __YUAN_NET_TCP_CONNECTION_H__

#include "event/event_loop.h"
#include "net/connection/connection.h"
#include "net/socket/inet_address.h"
#include "net/socket/socket.h"

#include <memory>
#include <string>

namespace yuan::net
{
    class TcpConnection final : public Connection
    {
    public:
        TcpConnection(std::string ip, int port, int fd);
        explicit TcpConnection(Socket socket);
        ~TcpConnection() override;

        ConnectionState get_connection_state() const override;
        bool is_connected() const override;
        const InetAddress &get_remote_address() const override;
        const InetAddress &get_local_address() const override;
        int native_fd() const noexcept override;

        IoEvent watched_events() const noexcept
        {
            return watched_events_;
        }

        void set_event_loop(EventLoop *loop) override;

        void write(const ::yuan::buffer::ByteBuffer &buffer) override;
        void write_owned(::yuan::buffer::ByteBuffer buffer) override;
        void write_and_flush(const ::yuan::buffer::ByteBuffer &buffer) override;
        void write_owned_and_flush(::yuan::buffer::ByteBuffer buffer) override;
        void write_raw_and_flush(std::string_view data) override;

        void flush() override;
        void abort() override;
        void close() override;
        bool shutdown_write() override;
        bool input_shutdown() const override;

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
        std::shared_ptr<SSLHandler> get_ssl_handler() const override
        {
            return ssl_handler_;
        }
        bool is_ssl_handshaking() const override
        {
            return ssl_handshaking_;
        }
        void set_ssl_handshaking(bool handshaking) override
        {
            ssl_handshaking_ = handshaking;
        }
        void set_ssl_handshake_callback(SslHandshakeCallback callback) override
        {
            ssl_handshake_callback_ = std::move(callback);
        }
        void enable_ssl_handshake_events() override;

    private:
        void init();
        void on_io_event(IoEvent revents);
        void on_read_event();
        void on_write_event();
        void do_close();
        bool finish_output_drained();
        void update_ssl_handshake_interest(SSLHandler &ssl);
        void set_watch_events(IoEvent events);
        void enable_watch_event(IoEvent event);
        void disable_watch_event(IoEvent event);

        ConnectionState state_ = ConnectionState::connecting;
        Socket socket_;
        InetAddress local_address_;
        FdWatch watch_;
        IoEvent watched_events_ = IoEvent::none;
        EventLoop *loop_ = nullptr;
        std::shared_ptr<ConnectionHandler> connection_handler_;
        std::shared_ptr<SSLHandler> ssl_handler_;
        bool is_closing_ = false;
        bool cleanup_done_ = false;
        bool close_notified_ = false;
        bool ssl_handshaking_ = false;
        bool input_shutdown_ = false;
        bool output_shutdown_ = false;
        bool pending_output_shutdown_ = false;
        SslHandshakeCallback ssl_handshake_callback_;
    };
} // namespace yuan::net

#endif
