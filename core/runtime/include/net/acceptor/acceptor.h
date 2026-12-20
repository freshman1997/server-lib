#ifndef __YUAN_NET_ACCEPTOR_H__
#define __YUAN_NET_ACCEPTOR_H__

#include "net/security/ssl_module.h"
#include "net/socket/inet_address.h"

#include <memory>

namespace yuan::net
{
    class EventLoop;
    class Connection;
    class ConnectionHandler;

    class Acceptor
    {
    public:
        virtual ~Acceptor() = default;

        virtual bool listen() = 0;
        virtual bool listen(int backlog)
        {
            (void)backlog;
            return listen();
        }

        virtual void close() = 0;

        virtual void set_event_loop(EventLoop *loop) = 0;

        virtual void set_connection_handler(std::shared_ptr<ConnectionHandler> connHandler) = 0;
        virtual std::shared_ptr<ConnectionHandler> connection_handler() const = 0;

        virtual void set_ssl_module(std::shared_ptr<SSLModule> module) = 0;

        virtual InetAddress local_address() const
        {
            return {};
        }
    };
} // namespace yuan::net

#endif
