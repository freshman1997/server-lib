#ifndef __YUAN_APP_WORKER_PLAN_H__
#define __YUAN_APP_WORKER_PLAN_H__

#include "app/service_descriptor.h"

#include <cstddef>
#include <vector>

namespace yuan::app
{
    struct ServiceInstancePlan
    {
        std::size_t service_index = 0;
        std::size_t service_instance_index = 0;
        std::size_t service_instance_count = 1;
        const ServiceDefinition *definition = nullptr;
    };

    struct WorkerPlan
    {
        std::size_t worker_index = 0;
        std::size_t worker_count = 1;
        bool dedicated = false;
        std::vector<ServiceInstancePlan> service_instances;
    };

    std::vector<WorkerPlan> build_worker_plan(
        std::size_t worker_count,
        const std::vector<ServiceDefinition> &definitions);

    /// Validates that every service dependency is co-located on the same worker
    /// and free of cycles. Appends human-readable errors to `diagnostics`.
    bool validate_worker_plan(
        const std::vector<WorkerPlan> &workers,
        std::vector<std::string> &diagnostics);

} // namespace yuan::app

#endif
