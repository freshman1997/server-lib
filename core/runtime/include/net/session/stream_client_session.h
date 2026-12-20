#ifndef __YUAN_NET_SESSION_STREAM_CLIENT_SESSION_H__
#define __YUAN_NET_SESSION_STREAM_CLIENT_SESSION_H__

#include "coroutine/io_awaitable.h"
#include "coroutine/runtime_view.h"
#include "coroutine/task.h"
#include "event/event_loop.h"
#include "net/connection/connection.h"
#include "net/handler/connection_handler.h"
#include "net/runtime/network_runtime.h"
#include "net/session/connection_context.h"
#include "timer/timer_handle.h"

#include <functional>
#include <memory>
#include <string>

namespace yuan::net
{
    class StreamClientSession
    {
    public:
        using ReadCallback = std::function<void(ConnectionContext &)>;
        using ConnectedCallback = std::function<void(ConnectionContext &)>;
        using CloseCallback = std::function<void(ConnectionContext &)>;
        using ErrorCallback = std::function<void(ConnectionContext &)>;

        StreamClientSession() = default;

        ~StreamClientSession()
        {
            close();
        }

        StreamClientSession(const StreamClientSession &) = delete;
        StreamClientSession &operator=(const StreamClientSession &) = delete;

        bool is_connected() const noexcept
        {
            return connection_ && connection_->is_connected();
        }

        ConnectionContext context() const noexcept
        {
            return ConnectionContext(connection_);
        }

        NonOwningPtr<NetworkRuntime> runtime() const noexcept
        {
            return runtime_;
        }

        coroutine::RuntimeView runtime_view() const noexcept
        {
            return coroutine::RuntimeView(event_loop_, timer_manager_);
        }

        timer::TimerHandle schedule(uint32_t delay_ms, std::function<void()> callback)
        {
            return runtime_ ? runtime_->schedule(delay_ms, std::move(callback)) : timer::TimerHandle{};
        }

        void cancel_timer(const timer::TimerHandle &timer)
        {
            if (runtime_) {
                runtime_->cancel_timer(timer);
            }
        }

        void dispatch(std::function<void()> callback)
        {
            if (runtime_) {
                runtime_->dispatch(std::move(callback));
            }
        }

        void set_read_callback(ReadCallback cb) { state_->read_cb = std::move(cb); }
        void set_connected_callback(ConnectedCallback cb) { state_->connected_cb = std::move(cb); }
        void set_close_callback(CloseCallback cb) { state_->close_cb = std::move(cb); }
        void set_error_callback(ErrorCallback cb) { state_->error_cb = std::move(cb); }

        void bind_connection(ConnectionPtr conn, NetworkRuntime &runtime)
        {
            if (!conn) {
                return;
            }
            state_->closed = false;
            connection_ = std::move(conn);
            runtime_ = &runtime;
            event_loop_ = &runtime.event_loop();
            timer_manager_ = &runtime.timer_manager();
            connection_->set_connection_handler(dispatch_handler_);
            connection_->set_event_loop(event_loop_);
        }

        coroutine::Task<bool> connect_async(NetworkRuntime &runtime, const std::string &host, uint16_t port, uint32_t timeout_ms = 0)
        {
            auto result = co_await coroutine::async_connect(runtime.runtime_view(), host, port, timeout_ms);
            if (result.result != coroutine::ConnectResult::success || !result.connection) {
                co_return false;
            }
            bind_connection(std::move(result.connection), runtime);
            co_return true;
        }

        void write(const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (connection_) {
                connection_->write(buffer);
            }
        }

        void write_owned(::yuan::buffer::ByteBuffer buffer)
        {
            if (connection_) {
                connection_->write_owned(std::move(buffer));
            }
        }

        void write_and_flush(const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (connection_) {
                connection_->write_and_flush(buffer);
            }
        }

        void write_owned_and_flush(::yuan::buffer::ByteBuffer buffer)
        {
            if (connection_) {
                connection_->write_owned_and_flush(std::move(buffer));
            }
        }

        void flush()
        {
            if (connection_) {
                connection_->flush();
            }
        }

        void close()
        {
            if (state_) {
                state_->closed = true;
            }
            if (connection_) {
                connection_->close();
                connection_.reset();
            }
        }

    private:
        struct State
        {
            ReadCallback read_cb;
            ConnectedCallback connected_cb;
            CloseCallback close_cb;
            ErrorCallback error_cb;
            bool closed = false;
        };

        class DispatchHandler final : public ConnectionHandler
        {
        public:
            explicit DispatchHandler(std::weak_ptr<State> state)
                : state_(std::move(state))
            {
            }

            void on_connected(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->connected_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->connected_cb(ctx);
                }
            }

            void on_read(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->read_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->read_cb(ctx);
                }
            }

            void on_write(Connection &) override {}

            void on_close(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->close_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->close_cb(ctx);
                }
            }

            void on_error(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->error_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->error_cb(ctx);
                }
            }

        private:
            std::weak_ptr<State> state_;
        };

        NetworkRuntime *runtime_ = nullptr;
        EventLoop *event_loop_ = nullptr;
        timer::TimerManager *timer_manager_ = nullptr;
        ConnectionPtr connection_;
        std::shared_ptr<State> state_ = std::make_shared<State>();
        std::shared_ptr<ConnectionHandler> dispatch_handler_ = std::make_shared<DispatchHandler>(state_);
    };
} // namespace yuan::net

#endif
