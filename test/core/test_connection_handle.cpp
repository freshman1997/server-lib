#include "coroutine/io_awaitable.h"
#include "coroutine/runtime_view.h"
#include "net/connection/connection.h"
#include "net/handler/connection_handler.h"
#include "net/socket/inet_address.h"

#include <iostream>
#include <memory>

namespace
{
    class FakeConnection final : public yuan::net::Connection
    {
    public:
        yuan::net::ConnectionState get_connection_state() const override
        {
            return yuan::net::ConnectionState::connected;
        }

        bool is_connected() const override
        {
            return true;
        }

        const yuan::net::InetAddress &get_remote_address() const override
        {
            return addr_;
        }

        const yuan::net::InetAddress &get_local_address() const override
        {
            return addr_;
        }

        void write(const ::yuan::buffer::ByteBuffer &) override {}
        void write_and_flush(const ::yuan::buffer::ByteBuffer &) override {}
        void flush() override {}
        void abort() override {}
        void close() override {}

        void set_connection_handler(std::shared_ptr<yuan::net::ConnectionHandler> handler) override
        {
            handler_ = std::move(handler);
        }

        std::shared_ptr<yuan::net::ConnectionHandler> connection_handler() const override
        {
            return handler_;
        }

        void set_ssl_handler(std::shared_ptr<yuan::net::SSLHandler>) override {}

    private:
        yuan::net::InetAddress addr_{"127.0.0.1", 8080};
        std::shared_ptr<yuan::net::ConnectionHandler> handler_;
    };
}

int main()
{
    yuan::net::ConnectionPtr conn = std::make_shared<FakeConnection>();
    if (!conn || !conn->is_connected()) {
        std::cerr << "ConnectionPtr should represent a valid connected connection\n";
        return 1;
    }

    yuan::coroutine::RuntimeView runtime{};
    yuan::buffer::ByteBuffer buf;
    auto read_awaiter = yuan::coroutine::async_read(runtime, conn, 1);
    auto write_awaiter = yuan::coroutine::async_write(runtime, conn, buf, 1);
    auto flush_awaiter = yuan::coroutine::async_flush(runtime, conn, 1);
    auto close_awaiter = yuan::coroutine::async_close(runtime, conn);
    (void)read_awaiter;
    (void)write_awaiter;
    (void)flush_awaiter;
    (void)close_awaiter;

    std::cout << "connection handle test passed\n";
    return 0;
}
