#ifndef __YUAN_COROUTINE_RUNTIME_VIEW_H__
#define __YUAN_COROUTINE_RUNTIME_VIEW_H__

#include <atomic>
#include <coroutine>
#include <cstdint>
#include <functional>
#include <memory>

#include "base/non_owning_ptr.h"
#include "event/event_loop.h"
#include "timer/timer_handle.h"
#include "timer/timer_manager.h"

namespace yuan::coroutine
{
    class ScheduleAwaiter
    {
    public:
        explicit ScheduleAwaiter(net::EventLoop *loop) noexcept
            : loop_(loop)
        {
        }

        bool await_ready() const noexcept
        {
            return loop_ == nullptr;
        }

        bool await_suspend(std::coroutine_handle<> handle) const noexcept
        {
            if (!loop_) {
                return false;
            }
            loop_->post_coroutine(handle);
            return true;
        }

        void await_resume() const noexcept {}

    private:
        net::EventLoop *loop_ = nullptr;
    };

    class DispatchInLoopAwaiter
    {
    public:
        DispatchInLoopAwaiter(net::EventLoop *loop, std::function<void()> callback = {})
            : loop_(loop), callback_(std::move(callback))
        {
        }

        bool await_ready() const noexcept
        {
            return loop_ == nullptr;
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            if (!loop_) {
                return false;
            }

            struct State
            {
                net::EventLoop *loop = nullptr;
                std::function<void()> callback{};
                std::coroutine_handle<> handle{};
            };

            auto state = std::make_shared<State>();
            state->loop = loop_;
            state->callback = std::move(callback_);
            state->handle = handle;

            loop_->queue_in_loop([state = std::move(state)]() {
                if (state->callback) {
                    state->callback();
                }
                if (state->loop && state->handle) {
                    state->loop->post_coroutine(state->handle);
                }
            });
            return true;
        }

        void await_resume() const noexcept {}

    private:
        net::EventLoop *loop_ = nullptr;
        std::function<void()> callback_{};
    };

    class SleepAwaiter
    {
    public:
        SleepAwaiter(net::EventLoop *loop, timer::TimerManager *timer_manager, uint32_t timeout_ms) noexcept
            : loop_(loop), timer_manager_(timer_manager), timeout_ms_(timeout_ms)
        {
        }

        ~SleepAwaiter()
        {
            cancel();
        }

        SleepAwaiter(const SleepAwaiter &) = delete;
        SleepAwaiter &operator=(const SleepAwaiter &) = delete;

        SleepAwaiter(SleepAwaiter &&other) noexcept
            : loop_(other.loop_),
              timer_manager_(other.timer_manager_),
              timeout_ms_(other.timeout_ms_),
              state_(std::move(other.state_))
        {
        }

        bool await_ready() const noexcept
        {
            return loop_ == nullptr;
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            if (!loop_) {
                return false;
            }

            state_ = std::make_shared<State>();
            state_->loop = loop_;
            state_->handle = handle;

            if (timeout_ms_ == 0 || !timer_manager_) {
                loop_->post_coroutine(handle);
                return true;
            }

            state_->timer = timer_manager_->after(
                timeout_ms_,
                [weak = std::weak_ptr<State>(state_)]() {
                    auto state = weak.lock();
                    if (!state || state->cancelled.load(std::memory_order_acquire)) {
                        return;
                    }
                    state->timed_out = true;
                    state->timer.reset();
                    if (state->loop && state->handle) {
                        state->loop->post_coroutine(state->handle);
                    }
                });
            return true;
        }

        bool await_resume() noexcept
        {
            const bool timed_out = state_ && state_->timed_out;
            cancel();
            return timed_out;
        }

    private:
        struct State
        {
            net::EventLoop *loop = nullptr;
            timer::TimerHandle timer;
            std::coroutine_handle<> handle{};
            std::atomic_bool cancelled{false};
            bool timed_out = false;
        };

        void cancel() noexcept
        {
            if (state_) {
                state_->cancelled.store(true, std::memory_order_release);
                state_->timer.cancel();
                state_->timer.reset();
            }
        }

        net::EventLoop *loop_ = nullptr;
        timer::TimerManager *timer_manager_ = nullptr;
        uint32_t timeout_ms_ = 0;
        std::shared_ptr<State> state_{};
    };

    class RuntimeView
    {
    public:
        RuntimeView() = default;

        RuntimeView(NonOwningPtr<net::EventLoop> event_loop, NonOwningPtr<timer::TimerManager> timer_manager) noexcept
            : event_loop_(event_loop),
              timer_manager_(timer_manager)
        {
        }

        NonOwningPtr<net::EventLoop> event_loop() const noexcept
        {
            return event_loop_;
        }

        NonOwningPtr<timer::TimerManager> timer_manager() const noexcept
        {
            return timer_manager_;
        }

        explicit operator bool() const noexcept
        {
            return static_cast<bool>(event_loop_);
        }

        void post_coroutine(std::coroutine_handle<> handle) const noexcept
        {
            if (event_loop_ && handle) {
                event_loop_->post_coroutine(handle);
            }
        }

        void dispatch(std::function<void()> callback) const
        {
            if (event_loop_ && callback) {
                event_loop_->queue_in_loop(std::move(callback));
            }
        }

        bool run_in_loop_sync(std::function<void()> operation) const
        {
            if (!event_loop_ || !operation) {
                return false;
            }
            return event_loop_->run_in_loop_sync(std::move(operation));
        }

        void run() const
        {
            if (event_loop_) {
                event_loop_->loop();
            }
        }

        void stop() const
        {
            if (event_loop_) {
                event_loop_->quit();
            }
        }

        ScheduleAwaiter schedule() const noexcept
        {
            return ScheduleAwaiter(event_loop_ ? &*event_loop_ : nullptr);
        }

        DispatchInLoopAwaiter dispatch_in_loop(std::function<void()> callback = {}) const
        {
            return DispatchInLoopAwaiter(event_loop_ ? &*event_loop_ : nullptr, std::move(callback));
        }

        SleepAwaiter sleep_for(uint32_t timeout_ms) const noexcept
        {
            return SleepAwaiter(event_loop_ ? &*event_loop_ : nullptr,
                                timer_manager_ ? &*timer_manager_ : nullptr,
                                timeout_ms);
        }

        timer::TimerHandle schedule(uint32_t delay_ms, std::function<void()> callback) const
        {
            if (!timer_manager_ || !callback) {
                return {};
            }
            if (!event_loop_ || event_loop_->is_in_loop_thread()) {
                return timer_manager_->after(delay_ms, std::move(callback));
            }
            timer::TimerHandle result;
            event_loop_->run_in_loop_sync([this, delay_ms, callback = std::move(callback), &result]() mutable {
                result = timer_manager_->after(delay_ms, std::move(callback));
            });
            return result;
        }

        timer::TimerHandle schedule_periodic(uint32_t delay_ms, uint32_t interval_ms,
                                             std::function<void()> callback, int repeat = -1) const
        {
            if (!timer_manager_ || !callback) {
                return {};
            }
            if (!event_loop_ || event_loop_->is_in_loop_thread()) {
                return timer_manager_->every(delay_ms, interval_ms, std::move(callback), repeat);
            }
            timer::TimerHandle result;
            event_loop_->run_in_loop_sync([this, delay_ms, interval_ms, repeat,
                                           callback = std::move(callback), &result]() mutable {
                result = timer_manager_->every(delay_ms, interval_ms, std::move(callback), repeat);
            });
            return result;
        }

        static void cancel_timer(const timer::TimerHandle &timer)
        {
            timer.cancel();
        }

    private:
        NonOwningPtr<net::EventLoop> event_loop_{};
        NonOwningPtr<timer::TimerManager> timer_manager_{};
    };

} // namespace yuan::coroutine

#endif
