#ifndef __YUAN_NET_SESSION_DATAGRAM_SERVER_SESSION_H__
#define __YUAN_NET_SESSION_DATAGRAM_SERVER_SESSION_H__

#include "net/acceptor/acceptor_factory.h"
#include "net/acceptor/datagram_acceptor.h"
#include "net/connection/connection.h"
#include "net/connection/udp_connection.h"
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
    class DatagramServerSession
    {
    public:
        using ReadCallback = std::function<void(ConnectionContext &conn)>;
        using ErrorCallback = std::function<void(ConnectionContext &conn)>;
        using CloseCallback = std::function<void(ConnectionContext &conn)>;

        DatagramServerSession() = default;

        ~DatagramServerSession()
        {
            close();
        }

        DatagramServerSession(const DatagramServerSession &) = delete;
        DatagramServerSession &operator=(const DatagramServerSession &) = delete;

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

        void set_read_callback(ReadCallback callback)
        {
            state_->read_cb = std::move(callback);
        }

        void set_error_callback(ErrorCallback callback)
        {
            state_->error_cb = std::move(callback);
        }

        void set_close_callback(CloseCallback callback)
        {
            state_->close_cb = std::move(callback);
        }

        void set_udp_options(UdpConnectionOptions options)
        {
            udp_options_ = options;
            if (acceptor_) {
                acceptor_->set_udp_options(options);
            }
        }

        [[nodiscard]] UdpConnectionMetrics metrics() const
        {
            return acceptor_ ? acceptor_->metrics() : UdpConnectionMetrics{};
        }

        NonOwningPtr<NetworkRuntime> runtime() const noexcept
        {
            return runtime_;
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

        int send_datagram(const InetAddress &address, const ::yuan::buffer::ByteBuffer &buffer)
        {
            return acceptor_ ? acceptor_->send_datagram(address, buffer) : -1;
        }

    private:
        struct State
        {
            ReadCallback read_cb;
            ErrorCallback error_cb;
            CloseCallback close_cb;
            bool closed = false;
        };

        class DispatchHandler final : public ConnectionHandler
        {
        public:
            explicit DispatchHandler(std::weak_ptr<State> state)
                : state_(std::move(state))
            {
            }

            void on_connected(Connection &) override {}

            void on_read(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->read_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->read_cb(ctx);
                }
            }

            void on_error(Connection &conn) override
            {
                if (auto state = state_.lock(); state && !state->closed && state->error_cb) {
                    ConnectionContext ctx(conn.shared_from_this());
                    state->error_cb(ctx);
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

        private:
            std::weak_ptr<State> state_;
        };

        bool setup(const std::string &host, uint16_t port, NetworkRuntime &runtime, const ListenOptions &options)
        {
            close();
            state_->closed = false;
            runtime_ = &runtime;

            Socket sock(host, port, true);
            if (!sock.valid()) {
                return false;
            }
            if (!sock.apply_listen_options(options)) {
                return false;
            }
            if (!sock.bind()) {
                return false;
            }

            acceptor_ = create_datagram_acceptor(std::move(sock), runtime);
            if (!acceptor_) {
                return false;
            }
            acceptor_->set_udp_options(udp_options_);
            if (!acceptor_->listen()) {
                acceptor_.reset();
                return false;
            }

            runtime.register_acceptor(*acceptor_, dispatch_handler_);
            return true;
        }

        NetworkRuntime *runtime_ = nullptr;
        UdpConnectionOptions udp_options_{};
        std::unique_ptr<DatagramAcceptor> acceptor_;
        std::shared_ptr<State> state_ = std::make_shared<State>();
        std::shared_ptr<ConnectionHandler> dispatch_handler_ = std::make_shared<DispatchHandler>(state_);
    };
} // namespace yuan::net

#endif
