#ifndef __YUAN_NET_SESSION_DATAGRAM_CLIENT_SESSION_H__
#define __YUAN_NET_SESSION_DATAGRAM_CLIENT_SESSION_H__

#include "coroutine/io_awaitable.h"
#include "coroutine/runtime_view.h"
#include "coroutine/task.h"
#include "event/event_loop.h"
#include "net/acceptor/acceptor_factory.h"
#include "net/acceptor/datagram_acceptor.h"
#include "net/connection/connection.h"
#include "net/handler/connection_handler.h"
#include "net/runtime/network_runtime.h"
#include "net/session/connection_context.h"
#include "net/socket/inet_address.h"
#include "net/socket/socket.h"
#include "timer/timer_handle.h"

#include <functional>
#include <memory>
#include <string>

namespace yuan::net
{
    class DatagramClientSession
    {
    public:
        DatagramClientSession() = default;

        ~DatagramClientSession()
        {
            close();
        }

        DatagramClientSession(const DatagramClientSession &) = delete;
        DatagramClientSession &operator=(const DatagramClientSession &) = delete;

        bool connect(const std::string &host, uint16_t port, NetworkRuntime &runtime)
        {
            runtime_ = &runtime;
            return setup(host, port);
        }

        bool connect(const std::string &host, uint16_t port, coroutine::RuntimeView runtime)
        {
            external_runtime_ = runtime;
            return setup(host, port);
        }

        void close()
        {
            connection_.reset();
            if (acceptor_) {
                acceptor_->close();
                acceptor_.reset();
            }
        }

        NonOwningPtr<NetworkRuntime> runtime() const noexcept
        {
            return runtime_;
        }

        coroutine::RuntimeView runtime_view() const noexcept
        {
            return runtime_ ? runtime_->runtime_view() : external_runtime_;
        }

        ConnectionContext context() const noexcept
        {
            return ConnectionContext(connection_);
        }

        timer::TimerHandle schedule(uint32_t delay_ms, std::function<void()> callback)
        {
            return runtime_view().schedule(delay_ms, std::move(callback));
        }

        void cancel_timer(const timer::TimerHandle &timer)
        {
            coroutine::RuntimeView::cancel_timer(timer);
        }

        void dispatch(std::function<void()> callback)
        {
            if (runtime_) {
                runtime_->dispatch(std::move(callback));
            } else if (auto loop = external_runtime_.event_loop()) {
                loop->queue_in_loop(std::move(callback));
            }
        }

        bool is_connected() const noexcept
        {
            return connection_ != nullptr;
        }

        void send(const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (connection_ && acceptor_) {
                (void)acceptor_->send_datagram(connection_->get_remote_address(), buffer);
            }
        }

        void send_to(const InetAddress &addr, const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (acceptor_) {
                (void)acceptor_->send_datagram(addr, buffer);
            }
        }

        coroutine::Task<::yuan::buffer::ByteBuffer> receive_async(uint32_t timeout_ms = 0)
        {
            auto rv = runtime_view();
            if (!connection_ || !rv.event_loop()) {
                co_return ::yuan::buffer::ByteBuffer{};
            }
            auto res = co_await coroutine::async_receive_from(rv, connection_, timeout_ms);
            if (res.status != coroutine::IoStatus::success) {
                co_return ::yuan::buffer::ByteBuffer{};
            }
            co_return std::move(res.data);
        }

        coroutine::Task<bool> send_and_receive_async(
            const ::yuan::buffer::ByteBuffer &send_buf,
            ::yuan::buffer::ByteBuffer &recv_buf,
            uint32_t timeout_ms = 0)
        {
            auto rv = runtime_view();
            if (!connection_ || !rv.event_loop()) {
                co_return false;
            }
            send(send_buf);
            auto res = co_await coroutine::async_receive_from(rv, connection_, timeout_ms);
            if (res.status != coroutine::IoStatus::success) {
                co_return false;
            }
            recv_buf = std::move(res.data);
            co_return true;
        }

    private:
        bool setup(const std::string &host, uint16_t port)
        {
            Socket sock(host, port, true);
            if (!sock.valid()) {
                return false;
            }
            const InetAddress remote_address = sock.address();

            auto rv = runtime_view();
            auto loop = rv.event_loop();
            if (!loop) {
                return false;
            }

            acceptor_ = create_datagram_acceptor(std::move(sock), rv);
            if (!acceptor_ || !acceptor_->listen()) {
                acceptor_.reset();
                return false;
            }

            auto handler = noop_connection_handler();
            acceptor_->set_connection_handler(handler);
            acceptor_->set_event_loop(&*loop);
            connection_ = acceptor_->connect_peer(remote_address, handler);
            if (!connection_) {
                acceptor_->close();
                acceptor_.reset();
                return false;
            }
            return true;
        }

        NetworkRuntime *runtime_ = nullptr;
        coroutine::RuntimeView external_runtime_{};
        ConnectionPtr connection_;
        std::unique_ptr<DatagramAcceptor> acceptor_;
    };
} // namespace yuan::net

#endif
