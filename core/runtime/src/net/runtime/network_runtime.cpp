#include "net/runtime/network_runtime.h"

#include "event/event_loop.h"
#include "logger.h"
#include "net/acceptor/acceptor.h"
#include "net/connection/connection.h"
#include "net/connector/connector.h"
#include "net/handler/connection_handler.h"
#include "net/handler/connector_handler.h"
#include "net/poller/poller.h"
#include "timer/timer_manager.h"

#include <exception>
#include <utility>

namespace yuan::net
{
    NetworkRuntime::NetworkRuntime()
        : NetworkRuntime(timer::TimerBackend::automatic)
    {
    }

    NetworkRuntime::NetworkRuntime(timer::TimerBackend timer_backend)
        : poller_(Poller::create_default()),
          timer_manager_(timer::create_timer_manager(timer_backend))
    {
        if (poller_) {
            poller_->init();
        }
        loop_ = std::make_unique<EventLoop>(poller_.get(), timer_manager_.get());
    }

    NetworkRuntime::~NetworkRuntime()
    {
        stop();

        if (loop_ && loop_->is_running()) {
            if (loop_->is_in_loop_thread()) {
                LOG_ERROR("NetworkRuntime destroyed from its own EventLoop thread");
                std::terminate();
            }
            loop_->wait_until_stopped();
        }

        loop_.reset();
        timer_manager_.reset();
        poller_.reset();
    }

    EventLoop &NetworkRuntime::event_loop() noexcept
    {
        return *loop_;
    }

    const EventLoop &NetworkRuntime::event_loop() const noexcept
    {
        return *loop_;
    }

    timer::TimerManager &NetworkRuntime::timer_manager() noexcept
    {
        return *timer_manager_;
    }

    const timer::TimerManager &NetworkRuntime::timer_manager() const noexcept
    {
        return *timer_manager_;
    }

    void NetworkRuntime::run()
    {
        if (loop_) {
            loop_->loop();
        }
    }

    void NetworkRuntime::stop()
    {
        if (loop_) {
            loop_->quit();
        }
    }

    timer::TimerHandle NetworkRuntime::schedule(uint32_t delay_ms, std::function<void()> callback)
    {
        if (!timer_manager_ || !callback) {
            return {};
        }
        if (!loop_ || loop_->is_in_loop_thread()) {
            return timer_manager_->after(delay_ms, std::move(callback));
        }
        timer::TimerHandle result;
        loop_->run_in_loop_sync([this, delay_ms, callback = std::move(callback), &result]() mutable {
            result = timer_manager_->after(delay_ms, std::move(callback));
        });
        return result;
    }

    timer::TimerHandle NetworkRuntime::schedule_periodic(uint32_t delay_ms, uint32_t interval_ms, std::function<void()> callback, int repeat)
    {
        if (!timer_manager_ || !callback) {
            return {};
        }
        if (!loop_ || loop_->is_in_loop_thread()) {
            return timer_manager_->every(delay_ms, interval_ms, std::move(callback), repeat);
        }
        timer::TimerHandle result;
        loop_->run_in_loop_sync([this, delay_ms, interval_ms, repeat,
                                 callback = std::move(callback), &result]() mutable {
            result = timer_manager_->every(delay_ms, interval_ms, std::move(callback), repeat);
        });
        return result;
    }

    bool NetworkRuntime::is_in_loop_thread() const noexcept
    {
        return loop_ && loop_->is_in_loop_thread();
    }

    void NetworkRuntime::dispatch(std::function<void()> callback)
    {
        if (loop_ && callback) {
            loop_->queue_in_loop(std::move(callback));
        }
    }

    void NetworkRuntime::dispatch_or_execute(std::function<void()> callback)
    {
        if (!loop_ || !callback) {
            return;
        }
        if (loop_->is_in_loop_thread()) {
            callback();
            return;
        }
        loop_->queue_in_loop(std::move(callback));
    }

    bool NetworkRuntime::run_in_loop_sync(std::function<void()> operation)
    {
        if (!loop_ || !operation) {
            return false;
        }
        return loop_->run_in_loop_sync(std::move(operation));
    }

    FdWatch NetworkRuntime::watch_fd(int fd, IoEvent events, IoCallback callback)
    {
        if (!loop_) {
            return {};
        }
        return loop_->watch_fd(fd, events, std::move(callback));
    }

    void NetworkRuntime::register_connection(const std::shared_ptr<Connection> &conn, std::shared_ptr<ConnectionHandler> handler)
    {
        if (!loop_ || !conn) {
            return;
        }
        loop_->run_in_loop_sync([loop = loop_.get(), conn, handler = std::move(handler)]() mutable {
            conn->set_connection_handler(std::move(handler));
            conn->set_event_loop(loop);
            loop->on_new_connection(conn);
        });
    }

    void NetworkRuntime::register_connector(Connector &connector, std::shared_ptr<ConnectorHandler> handler)
    {
        if (!loop_ || !timer_manager_) {
            return;
        }
        connector.set_data(timer_manager_.get(), std::move(handler), loop_.get());
    }

    void NetworkRuntime::register_acceptor(Acceptor &acceptor, std::shared_ptr<ConnectionHandler> handler)
    {
        if (!loop_) {
            return;
        }
        loop_->run_in_loop_sync([loop = loop_.get(), &acceptor, handler = std::move(handler)]() mutable {
            acceptor.set_connection_handler(std::move(handler));
            acceptor.set_event_loop(loop);
        });
    }
} // namespace yuan::net
