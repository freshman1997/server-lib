#ifndef __YUAN_APP_SERVICE_H__
#define __YUAN_APP_SERVICE_H__

#include "app/runtime_context.h"

#include <chrono>

namespace yuan::app
{
    enum class ServiceState {
        created,
        initialized,
        running,
        stopping,
        stopped,
        failed,
    };

    enum class HealthStatus {
        healthy,
        degraded,
        unhealthy,
    };

    inline const char *to_string(ServiceState state) noexcept
    {
        switch (state) {
        case ServiceState::created:
            return "created";
        case ServiceState::initialized:
            return "initialized";
        case ServiceState::running:
            return "running";
        case ServiceState::stopping:
            return "stopping";
        case ServiceState::stopped:
            return "stopped";
        case ServiceState::failed:
            return "failed";
        default:
            return "unknown";
        }
    }

    inline const char *to_string(HealthStatus status) noexcept
    {
        switch (status) {
        case HealthStatus::healthy:
            return "healthy";
        case HealthStatus::degraded:
            return "degraded";
        case HealthStatus::unhealthy:
            return "unhealthy";
        default:
            return "unknown";
        }
    }

    class Service
    {
    public:
        virtual ~Service() = default;

        virtual void on_attach(const RuntimeContext &context)
        {
            (void)context;
        }

        virtual bool init() = 0;

        virtual bool start() = 0;

        virtual bool run()
        {
            return true;
        }

        // Shutdown is deliberately split into three phases.  The default
        // implementations keep services that do not own listeners or
        // connection state valid while allowing network services to opt into
        // the coordinated worker shutdown sequence.
        virtual bool stop_listeners()
        {
            return true;
        }

        virtual bool drain_io(const std::chrono::steady_clock::time_point &deadline)
        {
            (void)deadline;
            return true;
        }

        virtual bool stop() = 0;

        virtual HealthStatus health() const
        {
            return HealthStatus::healthy;
        }
    };

} // namespace yuan::app

#endif
