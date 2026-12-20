#ifndef __YUAN_APP_APP_CONFIG_H__
#define __YUAN_APP_APP_CONFIG_H__

#include <cstddef>
#include <string>

namespace yuan::app
{

    enum class RunMode {
        single_thread,
        multi_thread,
        multi_process,
    };

    struct SupervisorPolicy
    {
        bool restart_failed_workers = true;
        std::size_t max_restarts = 1;
        std::size_t restart_backoff_ms = 500;
        std::size_t restart_window_ms = 5000;
        std::size_t circuit_failure_threshold = 3;
        std::size_t circuit_failure_window_ms = 10000;
        std::size_t circuit_backoff_ms = 3000;
    };

    struct MetricsConfig
    {
        bool resource_usage_enabled = false;
        std::size_t resource_usage_interval_ms = 60000;
    };

    struct AppConfig
    {
        std::string app_name = "webserver";
        RunMode run_mode = RunMode::single_thread;
        std::size_t worker_count = 1;
        // The maximum time allowed for services to finish in-flight I/O after
        // their listeners have stopped accepting new work.
        std::size_t shutdown_drain_timeout_ms = 5000;
        SupervisorPolicy supervisor{};
        MetricsConfig metrics{};
    };

    inline std::size_t normalized_worker_count(const std::size_t worker_count) noexcept
    {
        return worker_count == 0 ? 1 : worker_count;
    }

} // namespace yuan::app

#endif
