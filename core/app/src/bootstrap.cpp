#include "app/bootstrap.h"

#include "app/app_events.h"
#include "base/eventbus/event_bus.h"
#include "base/time.h"
#include "event/event_loop.h"
#include "logger.h"
#include "net/runtime/network_runtime.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <string>
#include <thread>

#ifndef _WIN32
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace yuan::app
{
    struct WorkerExitEvent
    {
        std::size_t index = 0;
        int exit_status = 0;
        bool exited_normally = false;
    };

    class WorkerHost
    {
    public:
        virtual ~WorkerHost() = default;

        virtual bool init(std::size_t worker_count) = 0;
        virtual bool spawn_worker(std::size_t index,
                                  const WorkerPlan &plan,
                                  const EndpointPlan &endpoint_plan,
                                  const RuntimeContext &base_context,
                                  std::intptr_t &out_pid) = 0;
        virtual void poll(std::vector<WorkerExitEvent> &exits) = 0;
        virtual void shutdown() = 0;
    };

    namespace
    {
        std::string worker_service_summary(const WorkerPlan &worker)
        {
            std::string summary;
            for (const auto &instance : worker.service_instances) {
                if (!instance.definition) {
                    continue;
                }
                if (!summary.empty()) {
                    summary += ",";
                }
                summary += instance.definition->descriptor.name;
                summary += "[";
                summary += std::to_string(instance.service_instance_index);
                summary += "/";
                summary += std::to_string(instance.service_instance_count);
                summary += "]";
            }
            return summary.empty() ? "<empty>" : summary;
        }

        bool worker_allows_restart(const WorkerPlan &worker)
        {
            for (const auto &instance : worker.service_instances) {
                if (instance.definition && !instance.definition->descriptor.placement.restart_failed_instances) {
                    return false;
                }
            }
            return true;
        }

        ServiceInstanceRuntime make_service_instance_runtime(const ServiceInstancePlan &instance, const EndpointPlan &endpoint_plan)
        {
            ServiceInstanceRuntime runtime;
            runtime.service_index = instance.service_index;
            runtime.service_instance_index = instance.service_instance_index;
            runtime.service_instance_count = instance.service_instance_count == 0 ? 1 : instance.service_instance_count;
            runtime.listener_reuse_port = service_instance_requires_reuse_port(endpoint_plan, instance);
            return runtime;
        }

        RuntimeContext make_worker_context(RuntimeContext base,
                                           const WorkerPlan &plan,
                                           bool is_worker_process,
                                           net::NetworkRuntime *shared_runtime)
        {
            const auto count = normalized_worker_count(plan.worker_count);
            base.config.worker_count = count;
            base.worker.worker_index = plan.worker_index;
            base.worker.worker_count = count;
            base.worker.is_worker_process = is_worker_process;
            base.services.shared_runtime = shared_runtime;
            base.services.service_registry = std::make_shared<ServiceRegistry>();
            return base;
        }

        bool populate_worker_application(Application &app,
                                         const WorkerPlan &plan,
                                         const EndpointPlan &endpoint_plan,
                                         std::string &error)
        {
            for (const auto &instance : plan.service_instances) {
                if (!instance.definition || !instance.definition->factory) {
                    error = "invalid service definition in worker plan";
                    return false;
                }
                auto service = instance.definition->create_instance();
                if (!service) {
                    error = "failed to create service '" + instance.definition->descriptor.name + "'";
                    return false;
                }
                const auto rt = make_service_instance_runtime(instance, endpoint_plan);
                if (!app.add_service_instance(instance.definition->descriptor, std::move(service), rt)) {
                    error = "failed to register service '" + instance.definition->descriptor.name + "'";
                    return false;
                }
            }
            return true;
        }

        class InProcessWorkerHost final : public WorkerHost
        {
        public:
            explicit InProcessWorkerHost(std::function<void()> wakeup_cb)
                : wakeup_cb_(std::move(wakeup_cb))
            {
            }

            ~InProcessWorkerHost() override
            {
                shutdown();
            }

            bool init(std::size_t worker_count) override
            {
                workers_.assign(worker_count, nullptr);
                return true;
            }

            bool spawn_worker(std::size_t index,
                              const WorkerPlan &plan,
                              const EndpointPlan &endpoint_plan,
                              const RuntimeContext &base_context,
                              std::intptr_t &out_pid) override
            {
                out_pid = -1;
                if (index >= workers_.size()) {
                    return false;
                }

                if (workers_[index] && workers_[index]->thread.joinable()) {
                    request_shutdown(workers_[index]);
                    workers_[index]->thread.join();
                }

                auto state = std::make_shared<Slot>();
                auto wakeup_cb = wakeup_cb_;

                state->thread = std::thread([state, plan, endpoint_plan, base_context, wakeup_cb]() {
                    auto mark_ready = [&state]() {
                        {
                            std::lock_guard<std::mutex> lock(state->mutex);
                            state->ready = true;
                        }
                        state->ready_cv.notify_all();
                    };
                    auto fail = [&state, &mark_ready, &wakeup_cb](std::string err) {
                        {
                            std::lock_guard<std::mutex> lock(state->mutex);
                            state->error = std::move(err);
                        }
                        state->failed.store(true, std::memory_order_release);
                        state->running.store(false, std::memory_order_release);
                        mark_ready();
                        if (wakeup_cb) {
                            wakeup_cb();
                        }
                    };

                    try {
                         auto runtime = std::make_unique<net::NetworkRuntime>();
                         state->runtime = runtime.get();
                        auto ctx = make_worker_context(base_context, plan, false, runtime.get());
                        auto app = std::make_unique<Application>(ctx);

                        std::string err;
                        if (!populate_worker_application(*app, plan, endpoint_plan, err)) {
                            state->runtime = nullptr;
                            fail(std::move(err));
                            return;
                        }

                         if (!app->start()) {
                            state->runtime = nullptr;
                            fail("worker-local application failed to start");
                             return;
                         }

                         state->application = app.get();

                        state->started.store(true, std::memory_order_release);
                        state->running.store(true, std::memory_order_release);
                        mark_ready();

                         runtime->run();

                        // Always stop worker-local Application on the worker thread after loop exit.
                         app->stop();
                         state->application = nullptr;
                        state->runtime = nullptr;
                        state->running.store(false, std::memory_order_release);

                        if (!state->stopping.load(std::memory_order_acquire)) {
                            fail("runtime worker exited unexpectedly");
                        }
                    } catch (const std::exception &e) {
                        state->runtime = nullptr;
                        fail(e.what());
                    } catch (...) {
                        state->runtime = nullptr;
                        fail("unknown runtime worker exception");
                    }
                });

                {
                    std::unique_lock<std::mutex> lock(state->mutex);
                    state->ready_cv.wait(lock, [&state]() { return state->ready; });
                }

                workers_[index] = state;
                if (!state->started.load(std::memory_order_acquire)) {
                    if (state->thread.joinable()) {
                        state->thread.join();
                    }
                    return false;
                }
                return true;
            }

            void poll(std::vector<WorkerExitEvent> &exits) override
            {
                for (std::size_t i = 0; i < workers_.size(); ++i) {
                    auto &w = workers_[i];
                    if (!w || w->exit_reported) {
                        continue;
                    }
                    if (w->failed.load(std::memory_order_acquire) && !w->stopping.load(std::memory_order_acquire)) {
                        w->exit_reported = true;
                        if (w->thread.joinable()) {
                            w->thread.join();
                        }
                        exits.push_back(WorkerExitEvent{ i, 1, false });
                    }
                }
            }

            void shutdown() override
            {
                if (workers_.empty()) {
                    return;
                }
                for (auto &w : workers_) {
                    if (!w) {
                        continue;
                    }
                    request_shutdown(w);
                }
                for (auto &w : workers_) {
                    if (w && w->thread.joinable()) {
                        w->thread.join();
                    }
                }
                workers_.clear();
            }

        private:
            struct Slot
            {
                std::atomic<net::NetworkRuntime *> runtime{ nullptr };
                std::atomic<Application *> application{ nullptr };
                std::thread thread;
                std::mutex mutex;
                std::condition_variable ready_cv;
                std::string error;
                bool ready = false;
                std::atomic_bool started{ false };
                std::atomic_bool running{ false };
                std::atomic_bool failed{ false };
                std::atomic_bool stopping{ false };
                bool exit_reported = false;
            };

            std::function<void()> wakeup_cb_;
            std::vector<std::shared_ptr<Slot>> workers_;

            static void request_shutdown(const std::shared_ptr<Slot> &state)
            {
                if (!state) {
                    return;
                }
                state->stopping.store(true, std::memory_order_release);
                auto *runtime = state->runtime.load(std::memory_order_acquire);
                auto *application = state->application.load(std::memory_order_acquire);
                if (!runtime) {
                    return;
                }
                runtime->dispatch([state, runtime, application]() {
                    if (application) {
                        (void)application->stop();
                    }
                    runtime->stop();
                });
            }
        };

#ifndef _WIN32
        int g_worker_signal_pipe_write_fd = -1;

        void worker_signal_handler(int)
        {
            if (g_worker_signal_pipe_write_fd >= 0) {
                const char byte = 1;
                const auto ignored = ::write(g_worker_signal_pipe_write_fd, &byte, 1);
                (void)ignored;
            }
        }

        class PosixProcessWorkerHost final : public WorkerHost
        {
        public:
            ~PosixProcessWorkerHost() override
            {
                shutdown();
            }

            bool init(std::size_t worker_count) override
            {
                pids_.assign(worker_count, -1);
                return true;
            }

            bool spawn_worker(std::size_t index,
                              const WorkerPlan &plan,
                              const EndpointPlan &endpoint_plan,
                              const RuntimeContext &base_context,
                              std::intptr_t &out_pid) override
            {
                out_pid = -1;
                if (index >= pids_.size()) {
                    return false;
                }

                const pid_t pid = ::fork();
                if (pid < 0) {
                    return false;
                }
                if (pid == 0) {
                    run_child_process(plan, endpoint_plan, base_context);
                }

                pids_[index] = pid;
                out_pid = static_cast<std::intptr_t>(pid);
                return true;
            }

            void poll(std::vector<WorkerExitEvent> &exits) override
            {
                reap(false, exits);
            }

            void shutdown() override
            {
                if (pids_.empty()) {
                    return;
                }
                for (const pid_t pid : pids_) {
                    if (pid > 0) {
                        ::kill(pid, SIGTERM);
                    }
                }

                std::vector<WorkerExitEvent> ignored;
                const auto deadline = base::time::steady_now_ms() + 2000;
                while (has_live_children() && base::time::steady_now_ms() < deadline) {
                    reap(false, ignored);
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }

                for (const pid_t pid : pids_) {
                    if (pid > 0) {
                        ::kill(pid, SIGKILL);
                    }
                }
                while (has_live_children()) {
                    reap(true, ignored);
                }
                pids_.clear();
            }

        private:
            [[noreturn]] static void run_child_process(const WorkerPlan &plan,
                                                       const EndpointPlan &endpoint_plan,
                                                       const RuntimeContext &base_context)
            {
                int signal_pipe[2] = { -1, -1 };
                if (::pipe(signal_pipe) == 0) {
                    ::fcntl(signal_pipe[0], F_SETFL, O_NONBLOCK);
                    ::fcntl(signal_pipe[1], F_SETFL, O_NONBLOCK);
                    g_worker_signal_pipe_write_fd = signal_pipe[1];
                }
                std::signal(SIGINT, worker_signal_handler);
                std::signal(SIGTERM, worker_signal_handler);
                std::signal(SIGPIPE, SIG_IGN);

                auto runtime = std::make_unique<net::NetworkRuntime>();
                auto ctx = make_worker_context(base_context, plan, true, runtime.get());
                Application worker_app(ctx);

                std::string err;
                if (!populate_worker_application(worker_app, plan, endpoint_plan, err) || !worker_app.start()) {
                    std::_Exit(1);
                }

                net::FdWatch signal_watch;
                if (signal_pipe[0] >= 0) {
                    signal_watch = runtime->watch_fd(
                        signal_pipe[0],
                        net::IoEvent::read,
                        [&worker_app, rt = runtime.get(), rd = signal_pipe[0]](net::IoEvent) {
                            char buf[16];
                            while (::read(rd, buf, sizeof(buf)) > 0) {
                            }
                            (void)worker_app.stop();
                            rt->stop();
                        });
                }

                runtime->run();
                worker_app.stop();

                signal_watch.reset();
                g_worker_signal_pipe_write_fd = -1;
                if (signal_pipe[0] >= 0) {
                    ::close(signal_pipe[0]);
                }
                if (signal_pipe[1] >= 0) {
                    ::close(signal_pipe[1]);
                }
                std::_Exit(0);
            }

            bool has_live_children() const noexcept
            {
                return std::any_of(pids_.begin(), pids_.end(), [](pid_t pid) { return pid > 0; });
            }

            void reap(bool block_until_exit, std::vector<WorkerExitEvent> &exits)
            {
                for (std::size_t i = 0; i < pids_.size(); ++i) {
                    if (pids_[i] <= 0) {
                        continue;
                    }
                    int status = 0;
                    const pid_t result = ::waitpid(pids_[i], &status, block_until_exit ? 0 : WNOHANG);
                    if (result <= 0) {
                        continue;
                    }
                    pids_[i] = -1;
                    const bool normal = WIFEXITED(status) && WEXITSTATUS(status) == 0;
                    const int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : status;
                    exits.push_back(WorkerExitEvent{ i, exit_code, normal });
                }
            }

            std::vector<pid_t> pids_;
        };
#endif
    } // namespace

    const char *to_string(ProcessRole role) noexcept
    {
        switch (role) {
        case ProcessRole::standalone:
            return "standalone";
        case ProcessRole::supervisor:
            return "supervisor";
        case ProcessRole::worker:
            return "worker";
        default:
            return "unknown";
        }
    }

    Bootstrap::Bootstrap(Application &application)
        : application_(application),
          supervisor_(application.context().config.supervisor),
          native_platform_guard_(std::make_unique<platform::NativePlatformGuard>())
    {
        supervisor_.set_state_changed_callback([this](const SupervisorSnapshot &snap) {
            publish_supervisor_state(snap);
        });
    }

    Bootstrap::~Bootstrap()
    {
        shutdown();
    }

    bool Bootstrap::run()
    {
        if (native_platform_guard_ && !native_platform_guard_->ok()) {
            LOG_ERROR("failed to initialize native platform");
            return false;
        }

        shutdown_requested_.store(false, std::memory_order_release);
        supervisor_.set_policy(application_.context().config.supervisor);
        supervisor_.reset();

        const auto mode = application_.context().config.run_mode;
        if (mode == RunMode::multi_process) {
#ifdef _WIN32
            LOG_WARN("multi-process mode is not supported on Windows/MinGW");
            return false;
#else
            return run_supervised_workers(std::make_unique<PosixProcessWorkerHost>());
#endif
        }

        if (mode == RunMode::multi_thread && !application_.service_definitions().empty()) {
            return run_supervised_workers(std::make_unique<InProcessWorkerHost>([this]() {
                notify_wakeup();
            }));
        }

        process_role_ = ProcessRole::standalone;
        supervisor_.set_state(SupervisorState::idle, SupervisorReason::standalone_start);
        return application_.start();
    }

    void Bootstrap::wait()
    {
        if (process_role_ == ProcessRole::standalone && !worker_host_) {
            (void)application_.run();
            return;
        }

        while (!shutdown_requested_.load(std::memory_order_acquire) &&
               (has_running_workers() || has_recovering_workers())) {
            poll_workers();
            if (has_failed_workers()) {
                break;
            }
            std::unique_lock<std::mutex> lock(wake_mutex_);
            wake_cv_.wait_for(lock, std::chrono::milliseconds(50), [this]() {
                return wake_flag_.exchange(false, std::memory_order_acq_rel) ||
                       shutdown_requested_.load(std::memory_order_acquire);
            });
        }
    }

    void Bootstrap::shutdown()
    {
        shutdown_requested_.store(true, std::memory_order_release);
        notify_wakeup();

        if (worker_host_) {
            supervisor_.mark_stopping();
            worker_host_->shutdown();
            worker_host_.reset();
            worker_plans_.clear();
            endpoint_plan_ = {};
            supervisor_.mark_stopped();
            return;
        }

        if (process_role_ == ProcessRole::standalone) {
            const bool stopped = application_.stop();
            if (auto runtime = application_.context().services.shared_runtime) {
                runtime->stop();
            }
            if (!stopped) {
                LOG_WARN("application shutdown completed with one or more phase failures");
            }
        }
    }

    void Bootstrap::poll_workers()
    {
        if (!worker_host_) {
            return;
        }

        const auto now_ms = base::time::steady_now_ms();
        std::vector<WorkerExitEvent> exits;
        worker_host_->poll(exits);

        for (const auto &exit_ev : exits) {
            if (exit_ev.index >= supervisor_.workers().size()) {
                continue;
            }
            if (exit_ev.exited_normally) {
                supervisor_.mark_worker_exited(exit_ev.index, exit_ev.exit_status);
                publish_worker_event(events::worker_exited, supervisor_.workers()[exit_ev.index]);
            } else {
                const auto action = supervisor_.on_worker_failure(
                    exit_ev.index, exit_ev.exit_status, false, now_ms);
                publish_worker_event(events::worker_exited, supervisor_.workers()[exit_ev.index]);
                if (action == FailureAction::suppress_restart || action == FailureAction::fail_fast) {
                    publish_worker_event(events::worker_restart_limit_reached, supervisor_.workers()[exit_ev.index]);
                }
            }
        }

        const auto due = supervisor_.collect_due_restarts(now_ms);
        for (const auto idx : due) {
            std::intptr_t pid = -1;
            if (worker_host_->spawn_worker(idx, worker_plans_[idx], endpoint_plan_, application_.context(), pid)) {
                supervisor_.on_restart_succeeded(idx, pid, now_ms);
                publish_worker_event(events::worker_restarted, supervisor_.workers()[idx]);
            } else {
                supervisor_.on_restart_failed(idx, now_ms);
                publish_worker_event(events::worker_restart_limit_reached, supervisor_.workers()[idx]);
            }
        }
    }

    ProcessRole Bootstrap::process_role() const noexcept { return process_role_; }
    bool Bootstrap::is_worker_process() const noexcept { return process_role_ == ProcessRole::worker; }
    bool Bootstrap::has_running_workers() const noexcept { return supervisor_.has_running_workers(); }
    bool Bootstrap::has_recovering_workers() const noexcept { return supervisor_.has_recovering_workers(); }
    bool Bootstrap::has_failed_workers() const noexcept { return supervisor_.has_failed_workers(); }
    SupervisorSnapshot Bootstrap::supervisor_snapshot() const noexcept { return supervisor_.snapshot(); }
    const std::vector<WorkerPlan> &Bootstrap::worker_plans() const noexcept { return worker_plans_; }
    const EndpointPlan &Bootstrap::endpoint_plan() const noexcept { return endpoint_plan_; }
    const std::vector<WorkerRecord> &Bootstrap::worker_records() const noexcept { return supervisor_.workers(); }

    void Bootstrap::notify_wakeup()
    {
        wake_flag_.store(true, std::memory_order_release);
        wake_cv_.notify_all();
    }

    void Bootstrap::publish_supervisor_state(const SupervisorSnapshot &snap)
    {
        const auto &bus = application_.context().services.event_bus;
        if (!bus) {
            return;
        }
        SupervisorStateEvent ev;
        populate_application_event(ev, application_.context());
        ev.state = to_string(snap.state);
        ev.reason_code = to_string(snap.reason);
        ev.running_workers = snap.running_workers;
        ev.recovering_workers = snap.recovering_workers;
        ev.suppressed_workers = snap.suppressed_workers;
        ev.failed_workers = snap.failed_workers;
        ev.total_restarts = snap.total_restarts;
        ev.circuit_open = snap.circuit_open;
        ev.circuit_reset_at_ms = snap.circuit_reset_at_ms;
        bus->publish(events::supervisor_state_changed, std::move(ev));
    }

    void Bootstrap::publish_worker_event(const char *event_name, const WorkerRecord &record)
    {
        const auto &bus = application_.context().services.event_bus;
        if (!bus || !event_name) {
            return;
        }
        const auto &policy = application_.context().config.supervisor;
        WorkerProcessEvent ev;
        populate_application_event(ev, application_.context());
        ev.worker_index = record.worker_index;
        ev.service_name = record.service_name;
        ev.pid = record.pid;
        ev.restart_count = record.restart_count;
        ev.restart_attempts_in_window = record.restart_attempts_in_window;
        ev.restart_pending = record.pending_restart;
        ev.restart_suppressed = record.restart_suppressed;
        ev.restart_failed_workers = policy.restart_failed_workers;
        ev.max_worker_restarts = policy.max_restarts;
        ev.worker_restart_backoff_ms = policy.restart_backoff_ms;
        ev.worker_restart_window_ms = policy.restart_window_ms;
        ev.supervisor_circuit_open = record.supervisor_circuit_open;
        ev.supervisor_circuit_reset_at_ms = record.supervisor_circuit_reset_at_ms;
        ev.exit_status = record.exit_status;
        ev.exited_normally = record.exited_normally;
        bus->publish(event_name, std::move(ev));
    }

    bool Bootstrap::prepare_worker_plan()
    {
        const auto &definitions = application_.service_definitions();
        if (definitions.empty()) {
            return false;
        }
        worker_plans_ = build_worker_plan(application_.context().config.worker_count, definitions);
        if (worker_plans_.empty()) {
            return false;
        }

        std::vector<std::string> plan_diagnostics;
        if (!validate_worker_plan(worker_plans_, plan_diagnostics)) {
            for (const auto &diag : plan_diagnostics) {
                LOG_ERROR("worker plan validation failed: {}", diag);
            }
            return false;
        }

        endpoint_plan_ = EndpointManager::build_plan(worker_plans_);
        if (!endpoint_plan_.valid()) {
            for (const auto &diag : endpoint_plan_.diagnostics) {
                LOG_ERROR("endpoint plan validation failed: {}", diag);
            }
            return false;
        }
        return true;
    }

    bool Bootstrap::run_supervised_workers(std::unique_ptr<WorkerHost> host)
    {
        if (!host || !prepare_worker_plan()) {
            return false;
        }

        process_role_ = ProcessRole::supervisor;
        supervisor_.set_state(SupervisorState::starting, SupervisorReason::spawning_initial_workers);

        if (!host->init(worker_plans_.size())) {
            return false;
        }

        for (std::size_t i = 0; i < worker_plans_.size(); ++i) {
            WorkerRecord rec;
            rec.worker_index = worker_plans_[i].worker_index;
            rec.service_name = worker_service_summary(worker_plans_[i]);
            rec.restart_allowed = worker_allows_restart(worker_plans_[i]);
            supervisor_.register_worker(std::move(rec));
        }

        worker_host_ = std::move(host);
        for (std::size_t i = 0; i < worker_plans_.size(); ++i) {
            std::intptr_t pid = -1;
            if (!worker_host_->spawn_worker(i, worker_plans_[i], endpoint_plan_, application_.context(), pid)) {
                shutdown();
                return false;
            }
            supervisor_.mark_worker_started(i, pid, base::time::steady_now_ms());
            publish_worker_event(events::worker_started, supervisor_.workers()[i]);
        }

        supervisor_.set_state(SupervisorState::running, SupervisorReason::initial_workers_started);
        return true;
    }
} // namespace yuan::app
