#ifndef __YUAN_PROTOCOL_COMMON_PROTOCOL_SERVER_HOST_H__
#define __YUAN_PROTOCOL_COMMON_PROTOCOL_SERVER_HOST_H__

#include "coroutine/task.h"
#include "net/async/async_connection_context.h"
#include "net/async/async_listener_host.h"
#include "net/runtime/network_runtime.h"

#include <cstdint>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace yuan::protocol::common
{
    // A stream listener whose runtime is always borrowed from the caller.
    // The caller owns and drives NetworkRuntime; this class only owns the
    // listener and the handler lifetime associated with it.
    class ProtocolServerHost
    {
    public:
        using ConnectionHandler = yuan::net::AsyncListenerHost::AsyncConnectionHandler;
        using HandlerFactory = std::function<ConnectionHandler()>;
        using DatagramCleanup = std::function<void()>;

        explicit ProtocolServerHost(yuan::net::NetworkRuntime &runtime) noexcept;
        ~ProtocolServerHost();

        ProtocolServerHost(const ProtocolServerHost &) = delete;
        ProtocolServerHost &operator=(const ProtocolServerHost &) = delete;

        bool bind(uint16_t port);
        bool bind(const std::string &host, uint16_t port);

        void set_handler(ConnectionHandler handler);
        void set_handler_factory(HandlerFactory factory);
        // Optional cleanup for a protocol-owned datagram/session host. The
        // callback is invoked on the borrowed runtime's event-loop thread.
        void set_datagram_cleanup(DatagramCleanup cleanup);

        // Starts accepting after bind(). It never starts NetworkRuntime::run().
        bool start();

        // Stops accepting, clears listener callbacks on the runtime loop, and
        // waits at most drain_timeout_ms for handlers already admitted by the
        // host. Returns true when all admitted handlers drained. If called on
        // the runtime loop thread, it performs the stop but does not block the
        // loop to drain; the return value then reports the immediate state.
        bool stop(uint32_t drain_timeout_ms = 5000);

        bool is_bound() const noexcept;
        bool is_started() const noexcept;
        std::size_t active_handlers() const noexcept;

    private:
        struct State
        {
            mutable std::mutex mutex;
            ConnectionHandler handler;
            HandlerFactory factory;
            DatagramCleanup datagram_cleanup;
            std::unordered_map<uintptr_t, yuan::net::ConnectionPtr> connections;
            bool stopping = false;
        };

        static coroutine::Task<void> run_handler(std::shared_ptr<State> state,
                                                 yuan::net::AsyncConnectionContext ctx);
        void clear_callbacks_on_loop();

        yuan::net::NetworkRuntime *runtime_ = nullptr;
        yuan::net::AsyncListenerHost listener_;
        std::shared_ptr<State> state_ = std::make_shared<State>();
        bool bound_ = false;
        bool started_ = false;
    };
}

#endif
