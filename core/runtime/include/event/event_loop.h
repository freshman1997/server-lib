#ifndef __YUAN_EVENT_LOOP_H__
#define __YUAN_EVENT_LOOP_H__

#include <coroutine>
#include <cstdint>
#include <functional>
#include <memory>

#include "net/poller/poller.h"

namespace yuan::timer
{
    class TimerManager;
}

namespace yuan::net
{
    class Connection;
    class EventLoop;

    using IoCallback = std::function<void(IoEvent)>;

    class FdWatch
    {
    public:
        FdWatch() noexcept = default;
        ~FdWatch();

        FdWatch(const FdWatch &) = delete;
        FdWatch &operator=(const FdWatch &) = delete;

        FdWatch(FdWatch &&other) noexcept;
        FdWatch &operator=(FdWatch &&other) noexcept;

        void set_events(IoEvent events);
        void enable(IoEvent events);
        void disable(IoEvent events);
        void reset();

        bool active() const noexcept
        {
            return loop_ != nullptr && fd_ >= 0 && generation_ != 0 && !loop_token_.expired();
        }

        explicit operator bool() const noexcept
        {
            return active();
        }

        int fd() const noexcept
        {
            return fd_;
        }

        IoEvent events() const noexcept
        {
            return events_;
        }

        uint64_t generation() const noexcept
        {
            return generation_;
        }

        EventLoop *loop() const noexcept
        {
            return loop_;
        }

    private:
        friend class EventLoop;

        FdWatch(EventLoop *loop,
                std::weak_ptr<void> loop_token,
                int fd,
                IoEvent events,
                uint64_t generation) noexcept;

        EventLoop *loop_ = nullptr;
        std::weak_ptr<void> loop_token_{};
        int fd_ = -1;
        IoEvent events_ = IoEvent::none;
        uint64_t generation_ = 0;
    };

    class EventLoop
    {
    public:
        // Threading model:
        // - loop() must be called from exactly one thread (the loop thread).
        // - While loop() is running, watches_/connections_ and the poller are
        //   owned by the loop thread. watch_fd()/update_watch()/unwatch_fd()
        //   marshal foreign-thread calls synchronously via run_in_loop_sync();
        //   before startup or after stop they execute directly.
        // - queue_in_loop()/post_coroutine()/quit() are safe from any thread
        //   and wake the loop as needed.
        // - No method may race with ~EventLoop(): the loop thread must have
        //   left loop() and callers must synchronize before destruction.
        EventLoop(Poller *poller, timer::TimerManager *timer_manager);
        ~EventLoop();

        EventLoop(const EventLoop &) = delete;
        EventLoop &operator=(const EventLoop &) = delete;

        void loop();
        void quit();
        void wakeup();

        void on_new_connection(const std::shared_ptr<Connection> &conn);

        [[nodiscard]] FdWatch watch_fd(int fd, IoEvent events, IoCallback callback);

        void queue_in_loop(std::function<void()> cb);
        void post_coroutine(std::coroutine_handle<> handle) noexcept;

        // Execute an operation on the loop thread. Calls made before the
        // loop starts (or after it stops) run synchronously; calls made while
        // it is running are queued and waited for.
        bool run_in_loop_sync(std::function<void()> operation);

        bool is_in_loop_thread() const noexcept;
        bool is_running() const noexcept;
        bool wait_until_stopped(uint32_t timeout_ms = 0) const;

        bool accepts_poll_event_for_test(const PollEvent &event) const;

    private:
        friend class FdWatch;

        void update_watch(int fd, uint64_t generation, IoEvent events);
        void unwatch_fd(int fd, uint64_t generation);

        class HelperData;
        std::unique_ptr<HelperData> data_;
    };
} // namespace yuan::net

#endif
