#include "app/worker_supervisor.h"

#include <algorithm>

namespace yuan::app
{
    const char *to_string(SupervisorState state) noexcept
    {
        switch (state) {
        case SupervisorState::idle:
            return "idle";
        case SupervisorState::starting:
            return "starting";
        case SupervisorState::running:
            return "running";
        case SupervisorState::recovering:
            return "recovering";
        case SupervisorState::degraded:
            return "degraded";
        case SupervisorState::stopping:
            return "stopping";
        case SupervisorState::stopped:
            return "stopped";
        default:
            return "unknown";
        }
    }

    const char *to_string(SupervisorReason reason) noexcept
    {
        switch (reason) {
        case SupervisorReason::none:
            return "none";
        case SupervisorReason::standalone_start:
            return "standalone_start";
        case SupervisorReason::spawning_initial_workers:
            return "spawning_initial_workers";
        case SupervisorReason::initial_workers_started:
            return "initial_workers_started";
        case SupervisorReason::worker_restarted:
            return "worker_restarted";
        case SupervisorReason::scheduled_worker_restart:
            return "scheduled_worker_restart";
        case SupervisorReason::waiting_for_more_due_restarts:
            return "waiting_for_more_due_restarts";
        case SupervisorReason::restart_window_limit_reached:
            return "restart_window_limit_reached";
        case SupervisorReason::restart_limit_without_recovery_window:
            return "restart_limit_without_recovery_window";
        case SupervisorReason::supervisor_circuit_opened:
            return "supervisor_circuit_opened";
        case SupervisorReason::supervisor_circuit_recovered:
            return "supervisor_circuit_recovered";
        case SupervisorReason::worker_service_index_out_of_range:
            return "worker_service_index_out_of_range";
        case SupervisorReason::restart_spawn_failed:
            return "restart_spawn_failed";
        case SupervisorReason::worker_failure_fail_fast:
            return "worker_failure_fail_fast";
        case SupervisorReason::shutdown_requested:
            return "shutdown_requested";
        case SupervisorReason::shutdown_complete:
            return "shutdown_complete";
        default:
            return "unknown";
        }
    }

    WorkerSupervisor::WorkerSupervisor(SupervisorPolicy policy)
        : policy_(policy)
    {
    }

    void WorkerSupervisor::set_policy(SupervisorPolicy policy)
    {
        policy_ = policy;
    }

    const SupervisorPolicy &WorkerSupervisor::policy() const noexcept
    {
        return policy_;
    }

    void WorkerSupervisor::set_state_changed_callback(StateChangedCallback cb)
    {
        state_changed_cb_ = std::move(cb);
    }

    void WorkerSupervisor::reset()
    {
        workers_.clear();
        state_ = SupervisorState::idle;
        reason_ = SupervisorReason::none;
        shutdown_started_ = false;
        worker_failure_detected_ = false;
        circuit_open_ = false;
        failure_window_started_at_ms_ = 0;
        failures_in_window_ = 0;
        circuit_reset_at_ms_ = 0;
    }

    void WorkerSupervisor::register_worker(WorkerRecord record)
    {
        workers_.push_back(std::move(record));
    }

    void WorkerSupervisor::set_state(SupervisorState state, SupervisorReason reason)
    {
        emit_state_if_changed(state, reason);
    }

    void WorkerSupervisor::mark_worker_started(std::size_t index, std::intptr_t pid, std::uint64_t now_ms)
    {
        if (index >= workers_.size()) {
            return;
        }
        auto &w = workers_[index];
        w.pid = pid;
        w.running = true;
        w.pending_restart = false;
        w.restart_suppressed = false;
        w.failed = false;
        w.exit_status = 0;
        w.exited_normally = false;
        w.restart_due_at_ms = 0;
        if (w.restart_window_started_at_ms == 0) {
            w.restart_window_started_at_ms = now_ms;
        }
    }

    void WorkerSupervisor::mark_worker_exited(std::size_t index, int exit_status)
    {
        if (index >= workers_.size()) {
            return;
        }
        auto &w = workers_[index];
        w.running = false;
        w.pending_restart = false;
        w.restart_suppressed = false;
        w.failed = false;
        w.exit_status = exit_status;
        w.exited_normally = true;
        w.restart_due_at_ms = 0;
    }

    FailureAction WorkerSupervisor::on_worker_failure(std::size_t index, int exit_status, bool exited_normally, std::uint64_t now_ms)
    {
        if (index >= workers_.size()) {
            return FailureAction::fail_fast;
        }

        auto &w = workers_[index];
        w.running = false;
        w.exit_status = exit_status;
        w.exited_normally = exited_normally;

        if (shutdown_started_) {
            return FailureAction::fail_fast;
        }

        if (!policy_.restart_failed_workers || !w.restart_allowed) {
            w.failed = true;
            w.pending_restart = false;
            w.restart_suppressed = false;
            worker_failure_detected_ = true;
            emit_state_if_changed(SupervisorState::degraded, SupervisorReason::worker_failure_fail_fast);
            return FailureAction::fail_fast;
        }

        // Update supervisor-level circuit breaker window.
        if (policy_.circuit_failure_threshold > 0) {
            if (failure_window_started_at_ms_ == 0 ||
                (policy_.circuit_failure_window_ms > 0 &&
                 now_ms >= failure_window_started_at_ms_ + policy_.circuit_failure_window_ms)) {
                failure_window_started_at_ms_ = now_ms;
                failures_in_window_ = 0;
            }
            ++failures_in_window_;
            if (failures_in_window_ >= policy_.circuit_failure_threshold) {
                circuit_open_ = true;
                circuit_reset_at_ms_ = now_ms + policy_.circuit_backoff_ms;
                w.supervisor_circuit_open = true;
                w.supervisor_circuit_reset_at_ms = circuit_reset_at_ms_;
                w.pending_restart = true;
                w.restart_suppressed = false;
                w.restart_due_at_ms = circuit_reset_at_ms_;
                emit_state_if_changed(SupervisorState::degraded, SupervisorReason::supervisor_circuit_opened);
                return FailureAction::open_circuit;
            }
        }

        // Check per-worker restart window.
        if (policy_.restart_window_ms > 0) {
            if (w.restart_window_started_at_ms == 0 ||
                now_ms >= w.restart_window_started_at_ms + policy_.restart_window_ms) {
                w.restart_window_started_at_ms = now_ms;
                w.restart_attempts_in_window = 0;
            }
        }

        const bool within_limit = (policy_.max_restarts == 0) || (w.restart_attempts_in_window < policy_.max_restarts);
        if (within_limit) {
            ++w.restart_attempts_in_window;
            w.pending_restart = true;
            w.restart_suppressed = false;
            w.failed = false;
            w.restart_due_at_ms = now_ms + policy_.restart_backoff_ms;
            emit_state_if_changed(SupervisorState::recovering, SupervisorReason::scheduled_worker_restart);
            return FailureAction::schedule_restart;
        }

        // Restart limit reached.
        if (policy_.restart_window_ms > 0) {
            w.pending_restart = true;
            w.restart_suppressed = true;
            w.failed = false;
            w.restart_due_at_ms = w.restart_window_started_at_ms + policy_.restart_window_ms;
            emit_state_if_changed(SupervisorState::degraded, SupervisorReason::restart_window_limit_reached);
            return FailureAction::suppress_restart;
        }

        w.pending_restart = false;
        w.restart_suppressed = false;
        w.failed = true;
        worker_failure_detected_ = true;
        emit_state_if_changed(SupervisorState::degraded, SupervisorReason::restart_limit_without_recovery_window);
        return FailureAction::fail_fast;
    }

    std::vector<std::size_t> WorkerSupervisor::collect_due_restarts(std::uint64_t now_ms)
    {
        std::vector<std::size_t> due;
        if (shutdown_started_) {
            return due;
        }

        if (circuit_open_) {
            if (now_ms < circuit_reset_at_ms_) {
                return due;
            }
            circuit_open_ = false;
            failures_in_window_ = 0;
            failure_window_started_at_ms_ = now_ms;
            for (auto &w : workers_) {
                w.supervisor_circuit_open = false;
                w.supervisor_circuit_reset_at_ms = 0;
            }
            emit_state_if_changed(SupervisorState::recovering, SupervisorReason::supervisor_circuit_recovered);
        }

        for (std::size_t i = 0; i < workers_.size(); ++i) {
            auto &w = workers_[i];
            if (!w.pending_restart || w.running) {
                continue;
            }
            if (now_ms < w.restart_due_at_ms) {
                continue;
            }
            if (w.restart_suppressed) {
                w.restart_suppressed = false;
                w.restart_window_started_at_ms = now_ms;
                w.restart_attempts_in_window = 1;
            }
            due.push_back(i);
        }

        return due;
    }

    void WorkerSupervisor::on_restart_succeeded(std::size_t index, std::intptr_t pid, std::uint64_t now_ms)
    {
        if (index >= workers_.size()) {
            return;
        }
        auto &w = workers_[index];
        ++w.restart_count;
        mark_worker_started(index, pid, now_ms);
        if (!worker_failure_detected_) {
            const bool more_pending = any_pending_restart();
            emit_state_if_changed(
                more_pending ? SupervisorState::recovering : SupervisorState::running,
                more_pending ? SupervisorReason::waiting_for_more_due_restarts : SupervisorReason::worker_restarted);
        }
    }

    void WorkerSupervisor::on_restart_failed(std::size_t index, std::uint64_t now_ms)
    {
        if (index >= workers_.size()) {
            return;
        }
        auto &w = workers_[index];
        w.running = false;
        w.pending_restart = true;
        w.restart_suppressed = false;
        w.restart_due_at_ms = now_ms + (std::max)(policy_.restart_backoff_ms, static_cast<std::size_t>(1000));
        w.supervisor_circuit_open = circuit_open_;
        w.supervisor_circuit_reset_at_ms = circuit_reset_at_ms_;
        emit_state_if_changed(SupervisorState::degraded, SupervisorReason::restart_spawn_failed);
    }

    void WorkerSupervisor::mark_stopping()
    {
        shutdown_started_ = true;
        emit_state_if_changed(SupervisorState::stopping, SupervisorReason::shutdown_requested);
    }

    void WorkerSupervisor::mark_stopped()
    {
        for (auto &w : workers_) {
            w.running = false;
            w.pending_restart = false;
        }
        emit_state_if_changed(SupervisorState::stopped, SupervisorReason::shutdown_complete);
    }

    bool WorkerSupervisor::has_running_workers() const noexcept
    {
        return std::any_of(workers_.begin(), workers_.end(), [](const WorkerRecord &w) {
            return w.running;
        });
    }

    bool WorkerSupervisor::has_recovering_workers() const noexcept
    {
        return std::any_of(workers_.begin(), workers_.end(), [](const WorkerRecord &w) {
            return w.pending_restart;
        });
    }

    bool WorkerSupervisor::has_failed_workers() const noexcept
    {
        return worker_failure_detected_ ||
               std::any_of(workers_.begin(), workers_.end(), [](const WorkerRecord &w) {
                   return w.failed;
               });
    }

    bool WorkerSupervisor::is_circuit_open() const noexcept
    {
        return circuit_open_;
    }

    std::vector<WorkerRecord> &WorkerSupervisor::workers() noexcept
    {
        return workers_;
    }

    const std::vector<WorkerRecord> &WorkerSupervisor::workers() const noexcept
    {
        return workers_;
    }

    SupervisorSnapshot WorkerSupervisor::snapshot() const noexcept
    {
        SupervisorSnapshot snap;
        snap.state = state_;
        snap.reason = reason_;
        snap.circuit_open = circuit_open_;
        snap.circuit_reset_at_ms = circuit_reset_at_ms_;
        for (const auto &w : workers_) {
            if (w.running) {
                ++snap.running_workers;
            }
            if (w.pending_restart) {
                ++snap.recovering_workers;
            }
            if (w.restart_suppressed) {
                ++snap.suppressed_workers;
            }
            if (w.failed) {
                ++snap.failed_workers;
            }
            snap.total_restarts += w.restart_count;
        }
        return snap;
    }

    void WorkerSupervisor::emit_state_if_changed(SupervisorState state, SupervisorReason reason)
    {
        if (state_ == state && reason_ == reason) {
            return;
        }
        state_ = state;
        reason_ = reason;
        if (state_changed_cb_) {
            state_changed_cb_(snapshot());
        }
    }

    bool WorkerSupervisor::any_pending_restart() const noexcept
    {
        return std::any_of(workers_.begin(), workers_.end(), [](const WorkerRecord &w) {
            return w.pending_restart;
        });
    }
} // namespace yuan::app
