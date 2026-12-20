#ifndef __YUAN_NET_SESSION_STREAM_SERVER_SESSION_H__
#define __YUAN_NET_SESSION_STREAM_SERVER_SESSION_H__

#include "net/acceptor/acceptor_factory.h"
#include "net/acceptor/stream_acceptor.h"
#include "net/connection/connection.h"
#include "net/handler/connection_handler.h"
#include "net/runtime/network_runtime.h"
#include "net/security/ssl_module.h"
#include "net/session/connection_context.h"
#include "net/socket/socket.h"
#include "timer/timer_handle.h"

#include <functional>
#include <memory>
#include <string>

namespace yuan::net
{
    class StreamServerSession
    {
    public:
        using ConnectedCallback = std::function<void(ConnectionContext &)>;
        using ReadCallback = std::function<void(ConnectionContext &)>;
        using WriteCallback = std::function<void(ConnectionContext &)>;
        using CloseCallback = std::function<void(ConnectionContext &)>;
        using PeerClosedCallback = std::function<void(ConnectionContext &)>;
        using ErrorCallback = std::function<void(ConnectionContext &)>;

        StreamServerSession() = default;

        ~StreamServerSession()
        {
            close();
        }

        StreamServerSession(const StreamServerSession &) = delete;
        StreamServerSession &operator=(const StreamServerSession &) = delete;

        bool bind(uint16_t port, NetworkRuntime &runtime)
        {
            return setup("", port, runtime, {});
        }

        bool bind(const std::string &host, uint16_t port, NetworkRuntime &runtime)
        {
            return setup(host, port, runtime, {});
        }

        bool bind(uint16_t port, NetworkRuntime &runtime, const ListenOptions &options)
        {
            return setup("", port, runtime, options);
        }

        bool bind(const std::string &host, uint16_t port, NetworkRuntime &runtime, const ListenOptions &options)
        {
            return setup(host, port, runtime, options);
        }

        void close()
        {
            if (state_) {
                state_->closed = true;
            }
            if (acceptor_) {
                acceptor_->close();
                acceptor_.reset();
            }
            runtime_ = nullptr;
        }

        void set_connected_callback(ConnectedCallback cb) { state_->connected_cb = std::move(cb); }
        void set_read_callback(ReadCallback cb) { state_->read_cb = std::move(cb); }
        void set_write_callback(WriteCallback cb) { state_->write_cb = std::move(cb); }
        void set_close_callback(CloseCallback cb) { state_->close_cb = std::move(cb); }
        void set_peer_closed_callback(PeerClosedCallback cb) { state_->peer_closed_cb = std::move(cb); }
        void set_error_callback(ErrorCallback cb) { state_->error_cb = std::move(cb); }

        void set_ssl_module(std::shared_ptr<SSLModule> ssl_module)
        {
            ssl_module_ = std::move(ssl_module);
            if (acceptor_ && ssl_module_) {
                acceptor_->set_ssl_module(ssl_module_);
            }
        }

        NonOwningPtr<NetworkRuntime> runtime() const noexcept
        {
            return runtime_;
        }

        timer::TimerHandle schedule(uint32_t delay_ms, std::function<void()> callback)
        {
            return runtime_ ? runtime_->schedule(delay_ms, std::move(callback)) : timer::TimerHandle{};
        }

        timer::TimerHandle schedule_periodic(uint32_t delay_ms, uint32_t interval_ms, std::function<void()> callback, int repeat = 0)
        {
            return runtime_ ? runtime_->schedule_periodic(delay_ms, interval_ms, std::move(callback), repeat) : timer::TimerHandle{};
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

    private:
        struct State
        {
            ConnectedCallback connected_cb;
            ReadCallback read_cb;
            WriteCallback write_cb;
            CloseCallback close_cb;
            PeerClosedCallback peer_closed_cb;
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

            void on_write(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->write_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->write_cb(ctx);
                }
            }

            void on_close(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->close_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->close_cb(ctx);
                }
            }

            void on_input_shutdown(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->peer_closed_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->peer_closed_cb(ctx);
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

        bool setup(const std::string &host, uint16_t port, NetworkRuntime &runtime, const ListenOptions &options)
        {
            close();
            state_->closed = false;
            runtime_ = &runtime;

#ifdef _WIN32
            if (options.use_iocp) {
                acceptor_ = create_iocp_stream_acceptor(host, port, runtime, options);
            } else
#endif
            {
                Socket sock(host, port);
                if (!sock.valid() || !sock.apply_listen_options(options) || !sock.bind()) {
                    return false;
                }
                acceptor_ = create_stream_acceptor(std::move(sock));
            }
            if (!acceptor_) {
                return false;
            }
            if (ssl_module_) {
                acceptor_->set_ssl_module(ssl_module_);
            }
            if (!acceptor_->listen(options.backlog)) {
                acceptor_.reset();
                return false;
            }
            runtime.register_acceptor(*acceptor_, dispatch_handler_);
            return true;
        }

        NetworkRuntime *runtime_ = nullptr;
        std::unique_ptr<StreamAcceptor> acceptor_;
        std::shared_ptr<SSLModule> ssl_module_;
        std::shared_ptr<State> state_ = std::make_shared<State>();
        std::shared_ptr<ConnectionHandler> dispatch_handler_ = std::make_shared<DispatchHandler>(state_);
    };
} // namespace yuan::net

#endif
