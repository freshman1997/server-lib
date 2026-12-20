#ifndef __YUAN_NET_RUNTIME_NETWORK_RUNTIME_H__
#define __YUAN_NET_RUNTIME_NETWORK_RUNTIME_H__

#include "coroutine/runtime_view.h"
#include "timer/timer_handle.h"
#include "timer/timer_manager_factory.h"

#include <functional>
#include <memory>

namespace yuan::timer
{
    class TimerManager;
}

namespace yuan::net
{
    class ConnectionHandler;
    class Connection;
    class Connector;
    class ConnectorHandler;
    class Acceptor;
    class Poller;
    class EventLoop;

    class NetworkRuntime
    {
    public:
        NetworkRuntime();
        explicit NetworkRuntime(timer::TimerBackend timer_backend);
        ~NetworkRuntime();

        NetworkRuntime(const NetworkRuntime &) = delete;
        NetworkRuntime &operator=(const NetworkRuntime &) = delete;

        EventLoop &event_loop() noexcept;
        const EventLoop &event_loop() const noexcept;
        timer::TimerManager &timer_manager() noexcept;
        const timer::TimerManager &timer_manager() const noexcept;

        coroutine::RuntimeView runtime_view() const noexcept
        {
            return coroutine::RuntimeView(loop_.get(), timer_manager_.get());
        }

        void run();
        void stop();
        bool is_in_loop_thread() const noexcept;

        timer::TimerHandle schedule(uint32_t delay_ms, std::function<void()> callback);
        timer::TimerHandle schedule_periodic(uint32_t delay_ms, uint32_t interval_ms, std::function<void()> callback, int repeat = -1);

        void cancel_timer(const timer::TimerHandle &timer)
        {
            timer.cancel();
        }

        void dispatch(std::function<void()> callback);
        void dispatch_or_execute(std::function<void()> callback);
        bool run_in_loop_sync(std::function<void()> operation);
        [[nodiscard]] FdWatch watch_fd(int fd, IoEvent events, IoCallback callback);

        void register_connection(const std::shared_ptr<Connection> &conn, std::shared_ptr<ConnectionHandler> handler);
        void register_connector(Connector &connector, std::shared_ptr<ConnectorHandler> handler);
        void register_acceptor(Acceptor &acceptor, std::shared_ptr<ConnectionHandler> handler);

    private:
        std::unique_ptr<Poller> poller_;
        std::unique_ptr<timer::TimerManager> timer_manager_;
        std::unique_ptr<EventLoop> loop_;
    };
} // namespace yuan::net

#endif
