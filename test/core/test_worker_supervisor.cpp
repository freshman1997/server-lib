#include "app/worker_supervisor.h"

#include <iostream>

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
    yuan::app::SupervisorPolicy policy;
    policy.restart_failed_workers = true;
    policy.max_restarts = 1;
    policy.restart_backoff_ms = 100;
    policy.restart_window_ms = 1000;
    policy.circuit_failure_threshold = 3;
    policy.circuit_failure_window_ms = 5000;
    policy.circuit_backoff_ms = 2000;

    yuan::app::WorkerSupervisor sup(policy);
    yuan::app::WorkerRecord rec;
    rec.worker_index = 0;
    rec.service_name = "svc";
    sup.register_worker(rec);
    sup.mark_worker_started(0, 1001, 1000);

    // 1st failure -> schedule_restart
    const auto a1 = sup.on_worker_failure(0, 1, false, 1050);
    if (!check(a1 == yuan::app::FailureAction::schedule_restart, "1st failure should schedule restart")) {
        return 1;
    }
    if (!check(sup.collect_due_restarts(1100).empty(), "restart should not be due before backoff")) {
        return 1;
    }
    auto due1 = sup.collect_due_restarts(1150);
    if (!check(due1.size() == 1 && due1[0] == 0, "restart should be due after backoff")) {
        return 1;
    }
    sup.on_restart_succeeded(0, 1002, 1150);

    // 2nd failure within window -> suppress_restart
    const auto a2 = sup.on_worker_failure(0, 1, false, 1200);
    if (!check(a2 == yuan::app::FailureAction::suppress_restart, "2nd failure in window should suppress restart")) {
        return 1;
    }
    if (!check(sup.snapshot().reason == yuan::app::SupervisorReason::restart_window_limit_reached,
               "reason should be restart_window_limit_reached")) {
        return 1;
    }

    // 3rd failure within circuit window -> open_circuit
    const auto a3 = sup.on_worker_failure(0, 1, false, 1250);
    if (!check(a3 == yuan::app::FailureAction::open_circuit && sup.is_circuit_open(),
               "3rd failure should open supervisor circuit")) {
        return 1;
    }
    if (!check(sup.collect_due_restarts(2000).empty(), "no restarts while circuit open")) {
        return 1;
    }
    auto due2 = sup.collect_due_restarts(3300);
    if (!check(!sup.is_circuit_open() && due2.size() == 1, "circuit should recover after backoff")) {
        return 1;
    }

    // Clean normal exit should not trigger failure or restart
    sup.mark_worker_started(0, 1003, 3300);
    sup.mark_worker_exited(0, 0);
    if (!check(!sup.has_running_workers() && !sup.has_recovering_workers() && !sup.has_failed_workers(),
               "normal exit should not schedule restart or mark failure")) {
        return 1;
    }

    std::cout << "worker_supervisor test passed\n";
    return 0;
}
