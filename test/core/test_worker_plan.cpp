#include "app/worker_plan.h"

#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{
    class DummyService : public yuan::app::Service
    {
    public:
        bool init() override { return true; }
        bool start() override { return true; }
        bool stop() override { return true; }
    };

    yuan::app::ServiceDefinition make_def(const std::string &name,
                                          yuan::app::PlacementMode mode,
                                          std::size_t instances = 1)
    {
        yuan::app::ServiceDefinition def;
        def.descriptor.name = name;
        def.descriptor.placement.mode = mode;
        def.descriptor.placement.instances = instances;
        def.factory = []() { return std::make_shared<DummyService>(); };
        return def;
    }

    std::size_t count_service_instances(const std::vector<yuan::app::WorkerPlan> &workers, const std::string &name)
    {
        std::size_t count = 0;
        for (const auto &w : workers) {
            for (const auto &inst : w.service_instances) {
                if (inst.definition && inst.definition->descriptor.name == name) {
                    ++count;
                }
            }
        }
        return count;
    }
}

int main()
{
    std::vector<yuan::app::ServiceDefinition> defs;
    defs.push_back(make_def("singleton_svc", yuan::app::PlacementMode::singleton));
    defs.push_back(make_def("all_svc", yuan::app::PlacementMode::all_workers));
    defs.push_back(make_def("sharded_svc", yuan::app::PlacementMode::sharded, 3));
    defs.push_back(make_def("dedicated_svc", yuan::app::PlacementMode::dedicated, 2));
    defs.push_back(make_def("disabled_svc", yuan::app::PlacementMode::disabled));

    const auto workers = yuan::app::build_worker_plan(4, defs);

    if (workers.size() != 6) {
        std::cerr << "expected 6 workers (4 data + 2 dedicated), got " << workers.size() << "\n";
        return 1;
    }
    if (count_service_instances(workers, "singleton_svc") != 1 ||
        count_service_instances(workers, "all_svc") != 4 ||
        count_service_instances(workers, "sharded_svc") != 3 ||
        count_service_instances(workers, "dedicated_svc") != 2 ||
        count_service_instances(workers, "disabled_svc") != 0) {
        std::cerr << "service instance count mismatch\n";
        return 1;
    }

    // Test cross-worker dependency validation
    {
        std::vector<yuan::app::ServiceDefinition> bad_defs;
        bad_defs.push_back(make_def("singleton_db", yuan::app::PlacementMode::singleton));
        auto api = make_def("all_api", yuan::app::PlacementMode::all_workers);
        api.descriptor.depends_on = { "singleton_db" };
        bad_defs.push_back(api);

        const auto bad_workers = yuan::app::build_worker_plan(2, bad_defs);
        std::vector<std::string> diags;
        if (yuan::app::validate_worker_plan(bad_workers, diags) || diags.empty()) {
            std::cerr << "expected validate_worker_plan to reject cross-worker dependency\n";
            return 1;
        }
    }

    std::cout << "worker_plan test passed\n";
    return 0;
}
