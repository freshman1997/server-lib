#ifndef __YUAN_NET_TCP_ACCEPTOR_H__
#define __YUAN_NET_TCP_ACCEPTOR_H__

#include "event/event_loop.h"
#include "net/acceptor/stream_acceptor.h"
#include "net/security/ssl_module.h"
#include "net/socket/socket.h"

#include <memory>

namespace yuan::net
{
    class TcpAcceptor final : public StreamAcceptor
    {
    public:
        explicit TcpAcceptor(Socket socket);
        ~TcpAcceptor() override;

        bool listen() override;
        bool listen(int backlog) override;
        void close() override;

        void set_event_loop(EventLoop *loop) override;
        void set_connection_handler(std::shared_ptr<ConnectionHandler> connHandler) override;
        std::shared_ptr<ConnectionHandler> connection_handler() const override
        {
            return conn_handler_;
        }
        void set_ssl_module(std::shared_ptr<SSLModule> module) override;
        InetAddress local_address() const override
        {
            return socket_.local_address();
        }

    private:
        void on_io_event(IoEvent revents);
        void on_read_event();

        Socket socket_;
        FdWatch watch_;
        EventLoop *loop_ = nullptr;
        std::shared_ptr<ConnectionHandler> conn_handler_;
        std::shared_ptr<SSLModule> ssl_module_;
    };
} // namespace yuan::net

#endif
