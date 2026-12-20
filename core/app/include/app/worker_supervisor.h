#ifndef __YUAN_APP_WORKER_SUPERVISOR_H__
#define __YUAN_APP_WORKER_SUPERVISOR_H__

#include "app/app_config.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace yuan::app
{
    enum class SupervisorState {
        idle,
        starting,
        running,
        recovering,
        degraded,
        stopping,
        stopped,
    };

    const char *to_string(SupervisorState state) noexcept;

    enum class SupervisorReason {
        none,
        standalone_start,
        spawning_initial_workers,
        initial_workers_started,
        worker_restarted,
        scheduled_worker_restart,
        waiting_for_more_due_restarts,
        restart_window_limit_reached,
        restart_limit_without_recovery_window,
        supervisor_circuit_opened,
        supervisor_circuit_recovered,
        worker_service_index_out_of_range,
        restart_spawn_failed,
        worker_failure_fail_fast,
        shutdown_requested,
        shutdown_complete,
    };

    const char *to_string(SupervisorReason reason) noexcept;

    struct WorkerRecord
    {
        std::size_t worker_index = 0;
        std::string service_name;
        std::intptr_t pid = -1;
        bool restart_allowed = true;
        bool running = false;
        bool pending_restart = false;
        bool restart_suppressed = false;
        bool failed = false;
        std::size_t restart_count = 0;
        std::size_t restart_attempts_in_window = 0;
        std::uint64_t restart_window_started_at_ms = 0;
        std::uint64_t restart_due_at_ms = 0;
        bool supervisor_circuit_open = false;
        std::uint64_t supervisor_circuit_reset_at_ms = 0;
        int exit_status = 0;
        bool exited_normally = false;
    };

    struct SupervisorSnapshot
    {
        SupervisorState state = SupervisorState::idle;
        SupervisorReason reason = SupervisorReason::none;
        std::size_t running_workers = 0;
        std::size_t recovering_workers = 0;
        std::size_t suppressed_workers = 0;
        std::size_t failed_workers = 0;
        std::size_t total_restarts = 0;
        bool circuit_open = false;
        std::uint64_t circuit_reset_at_ms = 0;
    };

    enum class FailureAction {
        schedule_restart,
        suppress_restart,
        open_circuit,
        fail_fast,
    };

    class WorkerSupervisor
    {
    public:
        using StateChangedCallback = std::function<void(const SupervisorSnapshot &)>;

        explicit WorkerSupervisor(SupervisorPolicy policy = {});

        void set_policy(SupervisorPolicy policy);
        const SupervisorPolicy &policy() const noexcept;
        void set_state_changed_callback(StateChangedCallback cb);

        void reset();
        void register_worker(WorkerRecord record);
        void set_state(SupervisorState state, SupervisorReason reason = SupervisorReason::none);

        void mark_worker_started(std::size_t index, std::intptr_t pid, std::uint64_t now_ms);
        void mark_worker_exited(std::size_t index, int exit_status);
        FailureAction on_worker_failure(std::size_t index, int exit_status, bool exited_normally, std::uint64_t now_ms);

        std::vector<std::size_t> collect_due_restarts(std::uint64_t now_ms);
        void on_restart_succeeded(std::size_t index, std::intptr_t pid, std::uint64_t now_ms);
        void on_restart_failed(std::size_t index, std::uint64_t now_ms);
        void mark_stopping();
        void mark_stopped();

        bool has_running_workers() const noexcept;
        bool has_recovering_workers() const noexcept;
        bool has_failed_workers() const noexcept;
        bool is_circuit_open() const noexcept;

        std::vector<WorkerRecord> &workers() noexcept;
        const std::vector<WorkerRecord> &workers() const noexcept;
        SupervisorSnapshot snapshot() const noexcept;

    private:
        void emit_state_if_changed(SupervisorState state, SupervisorReason reason);
        bool any_pending_restart() const noexcept;

        SupervisorPolicy policy_{};
        SupervisorState state_ = SupervisorState::idle;
        SupervisorReason reason_ = SupervisorReason::none;
        bool shutdown_started_ = false;
        bool worker_failure_detected_ = false;
        bool circuit_open_ = false;
        std::uint64_t failure_window_started_at_ms_ = 0;
        std::size_t failures_in_window_ = 0;
        std::uint64_t circuit_reset_at_ms_ = 0;
        std::vector<WorkerRecord> workers_;
        StateChangedCallback state_changed_cb_;
    };

} // namespace yuan::app

#endif
