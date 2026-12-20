#ifndef __YUAN_APP_BOOTSTRAP_H__
#define __YUAN_APP_BOOTSTRAP_H__

#include "app/application.h"
#include "app/endpoint_manager.h"
#include "app/worker_plan.h"
#include "app/worker_supervisor.h"
#include "base/platform.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>

namespace yuan::app
{
    enum class ProcessRole {
        standalone,
        supervisor,
        worker,
    };

    const char *to_string(ProcessRole role) noexcept;

    class WorkerHost;

    class Bootstrap
    {
    public:
        explicit Bootstrap(Application &application);
        ~Bootstrap();

        Bootstrap(const Bootstrap &) = delete;
        Bootstrap &operator=(const Bootstrap &) = delete;

        bool run();
        void wait();
        void shutdown();
        void poll_workers();

        ProcessRole process_role() const noexcept;
        bool is_worker_process() const noexcept;
        bool has_running_workers() const noexcept;
        bool has_recovering_workers() const noexcept;
        bool has_failed_workers() const noexcept;

        SupervisorSnapshot supervisor_snapshot() const noexcept;
        const std::vector<WorkerPlan> &worker_plans() const noexcept;
        const EndpointPlan &endpoint_plan() const noexcept;
        const std::vector<WorkerRecord> &worker_records() const noexcept;

    private:
        bool prepare_worker_plan();
        bool run_supervised_workers(std::unique_ptr<WorkerHost> host);

        void publish_supervisor_state(const SupervisorSnapshot &snap);
        void publish_worker_event(const char *event_name, const WorkerRecord &record);
        void notify_wakeup();

        Application &application_;
        WorkerSupervisor supervisor_;
        ProcessRole process_role_ = ProcessRole::standalone;
        std::vector<WorkerPlan> worker_plans_;
        EndpointPlan endpoint_plan_;
        std::unique_ptr<WorkerHost> worker_host_;
        std::unique_ptr<platform::NativePlatformGuard> native_platform_guard_;

        mutable std::mutex wake_mutex_;
        std::condition_variable wake_cv_;
        std::atomic_bool wake_flag_{false};
        std::atomic_bool shutdown_requested_{false};
    };

} // namespace yuan::app

#endif
