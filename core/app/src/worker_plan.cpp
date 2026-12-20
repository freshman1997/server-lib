#include "app/worker_plan.h"
#include "app/app_config.h"

#include <queue>
#include <string>
#include <unordered_map>
#include <utility>

namespace yuan::app
{
    namespace
    {
        std::size_t normalized_instance_count(const ServicePlacement &placement)
        {
            return placement.instances == 0 ? 1 : placement.instances;
        }

        std::size_t estimate_dedicated_worker_count(const std::vector<ServiceDefinition> &definitions)
        {
            std::size_t dedicated_worker_count = 0;
            for (const auto &definition : definitions) {
                const auto &placement = definition.descriptor.placement;
                if (placement.mode == PlacementMode::dedicated) {
                    dedicated_worker_count += normalized_instance_count(placement);
                }
            }
            return dedicated_worker_count;
        }

        void assign_instance(WorkerPlan &worker,
                             const std::size_t service_index,
                             const std::size_t instance_index,
                             const std::size_t instance_count,
                             const ServiceDefinition &definition)
        {
            worker.service_instances.push_back(ServiceInstancePlan{
                service_index,
                instance_index,
                instance_count,
                &definition,
            });
        }
    } // namespace

    std::vector<WorkerPlan> build_worker_plan(
        const std::size_t worker_count,
        const std::vector<ServiceDefinition> &definitions)
    {
        const auto data_worker_count = normalized_worker_count(worker_count);
        std::vector<WorkerPlan> workers;
        workers.reserve(data_worker_count + estimate_dedicated_worker_count(definitions));

        for (std::size_t i = 0; i < data_worker_count; ++i) {
            workers.push_back(WorkerPlan{ i, data_worker_count, false, {} });
        }

        for (std::size_t service_index = 0; service_index < definitions.size(); ++service_index) {
            const auto &definition = definitions[service_index];
            const auto &placement = definition.descriptor.placement;

            switch (placement.mode) {
            case PlacementMode::disabled:
                break;
            case PlacementMode::singleton:
                assign_instance(workers.front(), service_index, 0, 1, definition);
                break;
            case PlacementMode::all_workers:
                for (std::size_t worker_index = 0; worker_index < data_worker_count; ++worker_index) {
                    assign_instance(workers[worker_index], service_index, worker_index, data_worker_count, definition);
                }
                break;
            case PlacementMode::sharded: {
                const auto instance_count = normalized_instance_count(placement);
                for (std::size_t instance_index = 0; instance_index < instance_count; ++instance_index) {
                    auto &worker = workers[instance_index % data_worker_count];
                    assign_instance(worker, service_index, instance_index, instance_count, definition);
                }
                break;
            }
            case PlacementMode::dedicated: {
                const auto instance_count = normalized_instance_count(placement);
                for (std::size_t instance_index = 0; instance_index < instance_count; ++instance_index) {
                    const auto worker_index = workers.size();
                    WorkerPlan worker;
                    worker.worker_index = worker_index;
                    worker.dedicated = true;
                    assign_instance(worker, service_index, instance_index, instance_count, definition);
                    workers.push_back(std::move(worker));
                }
                break;
            }
            default:
                assign_instance(workers.front(), service_index, 0, 1, definition);
                break;
            }
        }

        const auto total_worker_count = workers.size();
        for (auto &worker : workers) {
            worker.worker_count = total_worker_count;
        }

        return workers;
    }

    bool validate_worker_plan(
        const std::vector<WorkerPlan> &workers,
        std::vector<std::string> &diagnostics)
    {
        bool ok = true;

        for (const auto &worker : workers) {
            const std::size_t n = worker.service_instances.size();
            std::unordered_map<std::string, std::size_t> name_to_local;
            name_to_local.reserve(n);

            for (std::size_t i = 0; i < n; ++i) {
                const auto *def = worker.service_instances[i].definition;
                if (!def) {
                    diagnostics.push_back("worker " + std::to_string(worker.worker_index) +
                                          " has null service definition");
                    ok = false;
                    continue;
                }
                if (!name_to_local.emplace(def->descriptor.name, i).second) {
                    diagnostics.push_back("worker " + std::to_string(worker.worker_index) +
                                          " has duplicate service '" + def->descriptor.name + "'");
                    ok = false;
                }
            }

            std::vector<std::vector<std::size_t>> dependents(n);
            std::vector<std::size_t> in_degree(n, 0);
            bool worker_edges_ok = true;

            for (std::size_t i = 0; i < n; ++i) {
                const auto *def = worker.service_instances[i].definition;
                if (!def) {
                    continue;
                }
                for (const auto &dep : def->descriptor.depends_on) {
                    const auto it = name_to_local.find(dep);
                    if (it == name_to_local.end()) {
                        diagnostics.push_back("worker " + std::to_string(worker.worker_index) +
                                              ": service '" + def->descriptor.name +
                                              "' depends on '" + dep + "' which is not co-located on this worker");
                        ok = false;
                        worker_edges_ok = false;
                        continue;
                    }
                    if (it->second == i) {
                        diagnostics.push_back("worker " + std::to_string(worker.worker_index) +
                                              ": service '" + def->descriptor.name + "' depends on itself");
                        ok = false;
                        worker_edges_ok = false;
                        continue;
                    }
                    dependents[it->second].push_back(i);
                    ++in_degree[i];
                }
            }

            if (worker_edges_ok && n > 0) {
                std::queue<std::size_t> ready;
                for (std::size_t i = 0; i < n; ++i) {
                    if (in_degree[i] == 0) {
                        ready.push(i);
                    }
                }
                std::size_t visited = 0;
                while (!ready.empty()) {
                    const auto u = ready.front();
                    ready.pop();
                    ++visited;
                    for (const auto v : dependents[u]) {
                        if (--in_degree[v] == 0) {
                            ready.push(v);
                        }
                    }
                }
                if (visited != n) {
                    diagnostics.push_back("worker " + std::to_string(worker.worker_index) +
                                          ": cyclic service dependency detected");
                    ok = false;
                }
            }
        }

        return ok;
    }
} // namespace yuan::app
