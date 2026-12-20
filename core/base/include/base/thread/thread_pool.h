#ifndef __YUAN_BASE_THREAD_POOL_H__
#define __YUAN_BASE_THREAD_POOL_H__

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace yuan::thread
{
    enum class RejectPolicy {
        abort,
        discard,
        caller_runs
    };

    struct ThreadPoolConfig
    {
        int thread_count = 2;
        std::size_t max_queue_size = 0;
        RejectPolicy reject_policy = RejectPolicy::abort;
    };

    template <typename T>
    struct ThreadTaskResult
    {
        std::optional<T> value;
        std::exception_ptr error;
        explicit operator bool() const noexcept { return !error && value.has_value(); }
    };

    template <>
    struct ThreadTaskResult<void>
    {
        bool completed = false;
        std::exception_ptr error;
        explicit operator bool() const noexcept { return completed && !error; }
    };

    class ThreadPool
    {
    public:
        ThreadPool();
        explicit ThreadPool(int thread_num);
        explicit ThreadPool(ThreadPoolConfig config);
        ~ThreadPool();

        ThreadPool(const ThreadPool &) = delete;
        ThreadPool &operator=(const ThreadPool &) = delete;

        void start();
        void stop();
        void shutdown();
        void wait_all();

        template <typename F, typename... Args>
        auto submit(F &&f, Args &&... args) -> std::future<ThreadTaskResult<std::invoke_result_t<F, Args...>>>
        {
            return submit_notify([]() noexcept {}, std::forward<F>(f), std::forward<Args>(args)...);
        }

        // Publish the result before signaling, including rejection and cancellation.
        template <typename Notify, typename F, typename... Args>
        auto submit_notify(Notify notify, F &&f, Args &&... args)
            -> std::future<ThreadTaskResult<std::invoke_result_t<F, Args...>>>
        {
            static_assert(std::is_nothrow_invocable_v<Notify &>);
            using ReturnType = std::invoke_result_t<F, Args...>;
            using ResultType = ThreadTaskResult<ReturnType>;

            auto bound = std::bind(std::forward<F>(f), std::forward<Args>(args)...);
            auto promise = std::make_shared<std::promise<ResultType>>();
            std::future<ResultType> fut = promise->get_future();
            auto task = [promise, notify, bound = std::move(bound)](bool cancelled) mutable {
                ResultType result;
                if (cancelled) {
                    result.error = std::make_exception_ptr(std::runtime_error("thread pool task cancelled"));
                } else {
                    try {
                        if constexpr (std::is_void_v<ReturnType>) {
                            bound();
                            result.completed = true;
                        } else {
                            result.value = bound();
                        }
                    } catch (...) {
                        result.error = std::current_exception();
                    }
                }
                promise->set_value(std::move(result));
                notify();
            };

            {
                std::unique_lock lock(mut_);
                if (!running_.load(std::memory_order_acquire)) {
                    lock.unlock();
                    ResultType rejected;
                    rejected.error = std::make_exception_ptr(std::runtime_error("thread pool is not running"));
                    promise->set_value(std::move(rejected));
                    notify();
                    return fut;
                }

                if (max_queue_size_ > 0 && tasks_.size() >= max_queue_size_) {
                    if (reject_policy_ == RejectPolicy::caller_runs) {
                        lock.unlock();
                        task(false);
                    } else {
                        lock.unlock();
                        ResultType rejected;
                        rejected.error = std::make_exception_ptr(std::runtime_error("thread pool queue full"));
                        promise->set_value(std::move(rejected));
                        notify();
                    }
                    return fut;
                }
                tasks_.push_back(std::move(task));
            }

            cond_.notify_one();
            return fut;
        }

    private:
        void worker_loop();

        int thread_count_;
        std::size_t max_queue_size_;
        RejectPolicy reject_policy_;
        std::atomic<bool> running_{};
        std::atomic<std::size_t> active_count_{};
        std::deque<std::function<void(bool)>> tasks_;
        std::vector<std::thread> threads_;
        std::mutex mut_;
        std::condition_variable cond_;
        std::condition_variable done_;
    };
} // namespace yuan::thread

#endif
