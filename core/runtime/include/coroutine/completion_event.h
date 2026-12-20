#ifndef __YUAN_COROUTINE_COMPLETION_EVENT_H__
#define __YUAN_COROUTINE_COMPLETION_EVENT_H__

#include <atomic>
#include <coroutine>
#include <cstdint>
#include <memory>
#include <mutex>

#include "base/non_owning_ptr.h"
#include "coroutine/runtime_view.h"
#include "event/event_loop.h"
#include "timer/timer_handle.h"
#include "timer/timer_manager.h"

namespace yuan::coroutine
{
    class CompletionEvent
    {
    public:
        struct State
        {
            std::mutex mutex;
            net::EventLoop *loop = nullptr;
            std::coroutine_handle<> waiter{};
            timer::TimerHandle timer;
            std::atomic_bool completed{false};
            std::atomic_bool timed_out{false};
            std::atomic_bool resumed{false};
        };

        CompletionEvent() = default;

        void reset(NonOwningPtr<net::EventLoop> loop = nullptr) noexcept
        {
            state_ = std::make_shared<State>();
            state_->loop = loop ? &*loop : nullptr;
        }

        void reset(RuntimeView rv) noexcept
        {
            reset(rv.event_loop());
        }

        void bind_loop(NonOwningPtr<net::EventLoop> loop) noexcept
        {
            ensure_state();
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->loop = loop ? &*loop : nullptr;
        }

        void bind_loop(RuntimeView rv) noexcept
        {
            bind_loop(rv.event_loop());
        }

        void notify() noexcept
        {
            ensure_state();
            std::coroutine_handle<> handle{};
            net::EventLoop *loop = nullptr;
            timer::TimerHandle timer;
            {
                std::lock_guard<std::mutex> lock(state_->mutex);
                state_->completed.store(true, std::memory_order_release);
                timer = std::move(state_->timer);
                if (!state_->resumed.exchange(true, std::memory_order_acq_rel)) {
                    handle = state_->waiter;
                    state_->waiter = {};
                    loop = state_->loop;
                }
            }
            timer.cancel();
            if (loop && handle) {
                loop->post_coroutine(handle);
            }
        }

        bool completed() const noexcept
        {
            return state_ && state_->completed.load(std::memory_order_acquire);
        }

        class Waiter
        {
        public:
            explicit Waiter(std::shared_ptr<State> state) noexcept
                : state_(std::move(state))
            {
            }

            ~Waiter()
            {
                if (state_) {
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    state_->waiter = {};
                }
            }

            bool await_ready() const noexcept
            {
                return !state_ || state_->completed.load(std::memory_order_acquire);
            }

            bool await_suspend(std::coroutine_handle<> handle) noexcept
            {
                if (!state_) {
                    return false;
                }
                std::lock_guard<std::mutex> lock(state_->mutex);
                if (state_->completed.load(std::memory_order_acquire)) {
                    return false;
                }
                state_->waiter = handle;
                return true;
            }

            void await_resume() const noexcept {}

        private:
            std::shared_ptr<State> state_{};
        };

        class WaitForAwaiter
        {
        public:
            WaitForAwaiter(std::shared_ptr<State> state, timer::TimerManager *timer_manager, uint32_t timeout_ms) noexcept
                : state_(std::move(state)),
                  timer_manager_(timer_manager),
                  timeout_ms_(timeout_ms)
            {
            }

            ~WaitForAwaiter()
            {
                cancel();
            }

            bool await_ready() const noexcept
            {
                return !state_ || state_->completed.load(std::memory_order_acquire);
            }

            bool await_suspend(std::coroutine_handle<> handle)
            {
                if (!state_) {
                    return false;
                }
                {
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    if (state_->completed.load(std::memory_order_acquire)) {
                        return false;
                    }
                    state_->waiter = handle;
                }

                if (timeout_ms_ > 0 && timer_manager_) {
                    auto t = timer_manager_->after(
                        timeout_ms_,
                        [weak = std::weak_ptr<State>(state_)]() {
                            auto state = weak.lock();
                            if (!state || state->completed.load(std::memory_order_acquire)) {
                                return;
                            }
                            std::coroutine_handle<> h{};
                            net::EventLoop *loop = nullptr;
                            {
                                std::lock_guard<std::mutex> lock(state->mutex);
                                if (state->completed.load(std::memory_order_acquire) ||
                                    state->resumed.exchange(true, std::memory_order_acq_rel)) {
                                    return;
                                }
                                state->timed_out.store(true, std::memory_order_release);
                                state->timer.reset();
                                h = state->waiter;
                                state->waiter = {};
                                loop = state->loop;
                            }
                            if (loop && h) {
                                loop->post_coroutine(h);
                            }
                        });
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    if (state_->completed.load(std::memory_order_acquire)) {
                        t.cancel();
                    } else {
                        state_->timer = std::move(t);
                    }
                }
                return true;
            }

            bool await_resume() noexcept
            {
                const bool timed_out = state_ && state_->timed_out.load(std::memory_order_acquire);
                cancel();
                return timed_out;
            }

        private:
            void cancel() noexcept
            {
                if (!state_) {
                    return;
                }
                timer::TimerHandle timer;
                {
                    std::lock_guard<std::mutex> lock(state_->mutex);
                    state_->waiter = {};
                    timer = std::move(state_->timer);
                }
                timer.cancel();
            }

            std::shared_ptr<State> state_{};
            timer::TimerManager *timer_manager_ = nullptr;
            uint32_t timeout_ms_ = 0;
        };

        Waiter wait() noexcept
        {
            ensure_state();
            return Waiter(state_);
        }

        WaitForAwaiter wait_for(NonOwningPtr<timer::TimerManager> timer_manager, uint32_t timeout_ms) noexcept
        {
            ensure_state();
            return WaitForAwaiter(state_, timer_manager ? &*timer_manager : nullptr, timeout_ms);
        }

        WaitForAwaiter wait_for(RuntimeView rv, uint32_t timeout_ms) noexcept
        {
            return wait_for(rv.timer_manager(), timeout_ms);
        }

    private:
        void ensure_state() noexcept
        {
            if (!state_) {
                state_ = std::make_shared<State>();
            }
        }

        std::shared_ptr<State> state_{};
    };

} // namespace yuan::coroutine

#endif
