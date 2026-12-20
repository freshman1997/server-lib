#include "protocol/common/protocol_server_host.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

namespace yuan::protocol::common
{
    ProtocolServerHost::ProtocolServerHost(yuan::net::NetworkRuntime &runtime) noexcept
        : runtime_(&runtime)
    {
    }

    ProtocolServerHost::~ProtocolServerHost()
    {
        stop(0);
    }

    bool ProtocolServerHost::bind(uint16_t port)
    {
        if (!runtime_ || started_) {
            return false;
        }
        bound_ = listener_.bind(port, *runtime_);
        return bound_;
    }

    bool ProtocolServerHost::bind(const std::string &host, uint16_t port)
    {
        if (!runtime_ || started_) {
            return false;
        }
        bound_ = listener_.bind(host, port, *runtime_);
        return bound_;
    }

    void ProtocolServerHost::set_handler(ConnectionHandler handler)
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->handler = std::move(handler);
        state_->factory = {};
    }

    void ProtocolServerHost::set_handler_factory(HandlerFactory factory)
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->factory = std::move(factory);
        state_->handler = {};
    }

    void ProtocolServerHost::set_datagram_cleanup(DatagramCleanup cleanup)
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->datagram_cleanup = std::move(cleanup);
    }

    bool ProtocolServerHost::start()
    {
        if (!runtime_ || !bound_ || started_) {
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (!state_->handler && !state_->factory) {
                return false;
            }
            state_->stopping = false;
        }

        auto state = state_;
        listener_.set_connection_handler(
            [state](yuan::net::AsyncConnectionContext ctx) -> coroutine::Task<void> {
                return ProtocolServerHost::run_handler(state, std::move(ctx));
            });

        auto task = listener_.run_async();
        task.resume();
        if (!listener_.is_listening()) {
            return false;
        }
        started_ = true;
        return true;
    }

    coroutine::Task<void> ProtocolServerHost::run_handler(std::shared_ptr<State> state,
                                                          yuan::net::AsyncConnectionContext ctx)
    {
        const auto conn = ctx.connection();
        const auto connection_id = conn ? conn->connection_id() : 0;
        if (conn) {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->stopping) {
                ctx.close();
                co_return;
            }
            state->connections.emplace(connection_id, conn);
        }

        ConnectionHandler handler;
        try {
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (state->factory) {
                    handler = state->factory();
                } else {
                    handler = state->handler;
                }
            }

            if (handler) {
                co_await handler(std::move(ctx));
            } else {
                ctx.close();
            }
        } catch (...) {
            if (conn) {
                conn->close();
            }
        }

        if (conn) {
            std::lock_guard<std::mutex> lock(state->mutex);
            state->connections.erase(connection_id);
        }
    }

    void ProtocolServerHost::clear_callbacks_on_loop()
    {
        if (!runtime_) {
            listener_.close();
            DatagramCleanup cleanup;
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->stopping = true;
                state_->handler = {};
                state_->factory = {};
                for (const auto &[id, conn] : state_->connections) {
                    (void)id;
                    if (conn) {
                        conn->set_connection_handler({});
                    }
                }
                cleanup = std::move(state_->datagram_cleanup);
            }
            if (cleanup) {
                cleanup();
            }
            return;
        }

        runtime_->run_in_loop_sync([this]() {
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->stopping = true;
            }
            listener_.close();
            DatagramCleanup cleanup;
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->handler = {};
                state_->factory = {};
                for (const auto &[id, conn] : state_->connections) {
                    (void)id;
                    if (conn) {
                        conn->set_connection_handler({});
                    }
                }
                cleanup = std::move(state_->datagram_cleanup);
            }
            if (cleanup) {
                cleanup();
            }
        });
    }

    bool ProtocolServerHost::stop(uint32_t drain_timeout_ms)
    {
        if (!runtime_) {
            return true;
        }

        clear_callbacks_on_loop();
        started_ = false;
        bound_ = false;

        const auto active = [this]() { return active_handlers(); };
        if (runtime_->is_in_loop_thread()) {
            return active() == 0;
        }

        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(drain_timeout_ms);
        while (active() != 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        if (active() == 0) {
            return true;
        }

        // Closing the remaining connections is the bounded-drain fallback.
        runtime_->run_in_loop_sync([state = state_]() {
            std::lock_guard<std::mutex> lock(state->mutex);
            for (const auto &[id, conn] : state->connections) {
                (void)id;
                if (conn) {
                    conn->close();
                }
            }
        });
        return active() == 0;
    }

    bool ProtocolServerHost::is_bound() const noexcept
    {
        return bound_;
    }

    bool ProtocolServerHost::is_started() const noexcept
    {
        return started_;
    }

    std::size_t ProtocolServerHost::active_handlers() const noexcept
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->connections.size();
    }
}
