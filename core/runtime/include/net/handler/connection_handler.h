#ifndef __YUAN_NET_CONNECTION_HANDLER_H__
#define __YUAN_NET_CONNECTION_HANDLER_H__

#include <memory>

namespace yuan::net
{
    class Connection;

    class ConnectionHandler
    {
    public:
        virtual ~ConnectionHandler() = default;

        virtual void on_connected(Connection &conn) = 0;
        virtual void on_error(Connection &conn) = 0;
        virtual void on_read(Connection &conn) = 0;
        virtual void on_write(Connection &conn) = 0;
        virtual void on_close(Connection &conn) = 0;
        virtual void on_input_shutdown(Connection &conn) { (void)conn; }

        virtual bool is_input_shutdown() const { return false; }
    };

    class NoopConnectionHandler : public ConnectionHandler
    {
    public:
        void on_connected(Connection &) override {}
        void on_error(Connection &) override {}
        void on_read(Connection &) override {}
        void on_write(Connection &) override {}
        void on_close(Connection &) override {}
        void on_input_shutdown(Connection &) override {}
    };

    inline std::shared_ptr<ConnectionHandler> noop_connection_handler()
    {
        static auto instance = std::make_shared<NoopConnectionHandler>();
        return instance;
    }
} // namespace yuan::net

#endif
