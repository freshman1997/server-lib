#include "app/app_events.h"
#include "app/bootstrap.h"
#include "base/eventbus/event_bus.h"
#include "event/event_loop.h"
#include "net/runtime/network_runtime.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <thread>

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

    class WorkerService : public yuan::app::Service
    {
    public:
        explicit WorkerService(std::atomic<int> &start_count,
                               std::atomic<int> *stop_same_thread_count = nullptr,
                               bool fail_after_start = false,
                               std::atomic<int> *stop_runtime_running_count = nullptr)
            : start_count_(start_count),
              stop_same_thread_count_(stop_same_thread_count),
              stop_runtime_running_count_(stop_runtime_running_count),
              fail_after_start_(fail_after_start)
        {
        }

        void on_attach(const yuan::app::RuntimeContext &context) override
        {
            ctx_ = context;
        }

        bool init() override { return true; }

        bool start() override
        {
            start_thread_id_ = std::this_thread::get_id();
            start_count_.fetch_add(1, std::memory_order_relaxed);
            if (fail_after_start_ && ctx_.services.shared_runtime) {
                ctx_.services.shared_runtime->stop();
            }
            return true;
        }

        bool stop() override
        {
            if (stop_same_thread_count_ && std::this_thread::get_id() == start_thread_id_) {
                stop_same_thread_count_->fetch_add(1, std::memory_order_relaxed);
            }
            if (stop_runtime_running_count_ && ctx_.services.shared_runtime &&
                ctx_.services.shared_runtime->event_loop().is_running()) {
                stop_runtime_running_count_->fetch_add(1, std::memory_order_relaxed);
            }
            return true;
        }

    private:
        std::atomic<int> &start_count_;
        std::atomic<int> *stop_same_thread_count_ = nullptr;
        std::atomic<int> *stop_runtime_running_count_ = nullptr;
        bool fail_after_start_ = false;
        std::thread::id start_thread_id_{};
        yuan::app::RuntimeContext ctx_;
    };
}

int main()
{
    // Test 1: Basic multi-worker startup and clean shutdown on worker thread
    {
        std::atomic<int> starts{0};
        std::atomic<int> same_thread_stops{0};
        std::atomic<int> runtime_running_stops{0};
        yuan::app::RuntimeContext ctx;
        ctx.config.run_mode = yuan::app::RunMode::multi_thread;
        ctx.config.worker_count = 2;

        yuan::app::Application app(ctx);
        yuan::app::ServiceDescriptor desc;
        desc.name = "worker_svc";
        desc.placement.mode = yuan::app::PlacementMode::all_workers;
        app.add_service(desc, [&starts, &same_thread_stops, &runtime_running_stops]() {
            return std::make_shared<WorkerService>(starts, &same_thread_stops, false, &runtime_running_stops);
        });

        yuan::app::Bootstrap bootstrap(app);
        if (!check(bootstrap.run(), "bootstrap.run should succeed")) {
            return 1;
        }
        if (!check(starts.load() == 2, "all_workers should start 2 instances")) {
            bootstrap.shutdown();
            return 1;
        }
        if (!check(bootstrap.has_running_workers(), "workers should be running")) {
            bootstrap.shutdown();
            return 1;
        }
        bootstrap.shutdown();
        if (!check(!bootstrap.has_running_workers(), "workers should stop after shutdown")) {
            return 1;
        }
        if (!check(same_thread_stops.load() == 2, "service stop() must execute on its worker thread")) {
            return 1;
        }
        if (!check(runtime_running_stops.load() == 2,
                   "service stop() must execute while the worker runtime is still running")) {
            return 1;
        }
    }

    // Test 2: Worker restart on unexpected exit
    {
        std::atomic<int> starts{0};
        yuan::app::RuntimeContext ctx;
        ctx.config.run_mode = yuan::app::RunMode::multi_thread;
        ctx.config.worker_count = 2;
        ctx.config.supervisor.restart_failed_workers = true;
        ctx.config.supervisor.max_restarts = 2;
        ctx.config.supervisor.restart_backoff_ms = 20;
        ctx.config.supervisor.restart_window_ms = 5000;

        yuan::app::Application app(ctx);
        yuan::app::ServiceDescriptor desc;
        desc.name = "flaky_svc";
        desc.placement.mode = yuan::app::PlacementMode::singleton;
        app.add_service(desc, [&starts]() {
            const bool should_fail = starts.load() == 0;
            return std::make_shared<WorkerService>(starts, nullptr, should_fail);
        });

        yuan::app::Bootstrap bootstrap(app);
        if (!check(bootstrap.run(), "bootstrap.run for restart test should succeed")) {
            return 1;
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < deadline && starts.load() < 2) {
            bootstrap.poll_workers();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!check(starts.load() >= 2, "flaky worker should be restarted")) {
            bootstrap.shutdown();
            return 1;
        }
        bootstrap.shutdown();
    }

    std::cout << "in_process_worker_runtime test passed\n";
    return 0;
}
