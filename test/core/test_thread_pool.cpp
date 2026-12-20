#include "base/thread/thread_pool.h"

#include <atomic>
#include <iostream>
#include <stdexcept>

namespace
{
    bool check(bool cond, const char *msg)
    {
        if (!cond) {
            std::cerr << "[FAIL] " << msg << "\n";
            return false;
        }
        return true;
    }
}

int main()
{
    yuan::thread::ThreadPool pool(2);
    pool.start();

    auto fut = pool.submit([](int a, int b) { return a + b; }, 20, 22);
    auto res = fut.get();
    if (!check(static_cast<bool>(res) && *res.value == 42, "submit should return value")) {
        return 1;
    }

    auto err_fut = pool.submit([]() -> int {
        throw std::runtime_error("boom");
    });
    auto err_res = err_fut.get();
    if (!check(!err_res && err_res.error != nullptr, "submit should capture exceptions")) {
        return 1;
    }

    std::atomic<int> counter{0};
    auto void_fut = pool.submit([&counter]() {
        counter.fetch_add(1, std::memory_order_relaxed);
    });
    auto void_res = void_fut.get();
    pool.wait_all();
    if (!check(static_cast<bool>(void_res) && counter.load() == 1, "submit void task should execute")) {
        return 1;
    }

    std::promise<void> started, release;
    auto unblock = release.get_future().share();
    yuan::thread::ThreadPool single(1);
    single.start();
    auto busy = single.submit([&] { started.set_value(); unblock.wait(); });
    started.get_future().wait();
    std::atomic<int> notifications{0};
    auto cancelled = single.submit_notify([&]() noexcept {
        ++notifications;
        release.set_value();
    }, [] {});
    single.stop();
    auto rejected = single.submit_notify([&]() noexcept { ++notifications; }, [] {});
    if (!check(busy.get() && !cancelled.get() && !rejected.get() && notifications == 2,
               "cancelled and rejected tasks must each signal completion")) {
        return 1;
    }
    pool.stop();

    yuan::thread::ThreadPoolConfig cfg;
    cfg.thread_count = 1;
    cfg.max_queue_size = 1;
    cfg.reject_policy = yuan::thread::RejectPolicy::caller_runs;
    yuan::thread::ThreadPool caller_pool(cfg);
    caller_pool.start();
    auto cfut = caller_pool.submit([]() { return 7; });
    auto cres = cfut.get();
    if (!check(static_cast<bool>(cres) && *cres.value == 7, "caller_runs pool should execute")) {
        return 1;
    }
    caller_pool.shutdown();

    std::cout << "thread_pool test passed\n";
    return 0;
}
