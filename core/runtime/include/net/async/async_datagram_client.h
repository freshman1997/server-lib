#ifndef __YUAN_NET_ASYNC_ASYNC_DATAGRAM_CLIENT_H__
#define __YUAN_NET_ASYNC_ASYNC_DATAGRAM_CLIENT_H__

#include "coroutine/io_awaitable.h"
#include "coroutine/io_result.h"
#include "coroutine/runtime_view.h"
#include "coroutine/task.h"
#include "event/event_loop.h"
#include "net/acceptor/acceptor_factory.h"
#include "net/acceptor/datagram_acceptor.h"
#include "net/connection/connection.h"
#include "net/handler/connection_handler.h"
#include "net/runtime/network_runtime.h"
#include "net/socket/inet_address.h"
#include "net/socket/socket.h"
#include "timer/timer_handle.h"

#include <functional>
#include <memory>
#include <string>

namespace yuan::net
{
    class AsyncDatagramClient
    {
    public:
        AsyncDatagramClient() = default;

        ~AsyncDatagramClient()
        {
            close();
        }

        AsyncDatagramClient(const AsyncDatagramClient &) = delete;
        AsyncDatagramClient &operator=(const AsyncDatagramClient &) = delete;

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

        coroutine::Task<coroutine::ReadResult> receive_async(uint32_t timeout_ms = 0)
        {
            auto rv = runtime_view();
            if (!connection_ || !rv.event_loop()) {
                co_return coroutine::ReadResult::with_status(coroutine::IoStatus::invalid_state);
            }
            co_return co_await coroutine::async_receive_from(rv, connection_, timeout_ms);
        }

        coroutine::DatagramSendResult send(const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (!connection_ || !acceptor_) {
                return { 0, coroutine::IoStatus::invalid_state };
            }
            return send_to(connection_->get_remote_address(), buffer);
        }

        coroutine::DatagramSendResult send_to(const InetAddress &addr, const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (!acceptor_) {
                return { 0, coroutine::IoStatus::invalid_state };
            }
            const int sent = acceptor_->send_datagram(addr, buffer);
            if (sent < 0) {
                return { 0, coroutine::IoStatus::connection_error };
            }
            return { sent, coroutine::IoStatus::success };
        }

        coroutine::Task<coroutine::ReadResult> send_and_receive_async(
            const ::yuan::buffer::ByteBuffer &send_buf,
            uint32_t timeout_ms = 0)
        {
            auto send_result = send(send_buf);
            if (send_result.status != coroutine::IoStatus::success) {
                co_return coroutine::ReadResult::with_status(send_result.status);
            }
            co_return co_await receive_async(timeout_ms);
        }

        bool is_connected() const noexcept
        {
            return connection_ != nullptr;
        }

        ConnectionPtr connection() const noexcept
        {
            return connection_;
        }

        NonOwningPtr<NetworkRuntime> runtime() const noexcept
        {
            return runtime_;
        }

        coroutine::RuntimeView runtime_view() const noexcept
        {
            return runtime_ ? runtime_->runtime_view() : external_runtime_;
        }

        timer::TimerHandle schedule(uint32_t delay_ms, std::function<void()> callback)
        {
            return runtime_view().schedule(delay_ms, std::move(callback));
        }

        timer::TimerHandle schedule_periodic(uint32_t delay_ms, uint32_t interval_ms,
                                             std::function<void()> callback, int repeat = 0)
        {
            return runtime_view().schedule_periodic(delay_ms, interval_ms, std::move(callback), repeat);
        }

        void cancel_timer(const timer::TimerHandle &timer)
        {
            coroutine::RuntimeView::cancel_timer(timer);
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
