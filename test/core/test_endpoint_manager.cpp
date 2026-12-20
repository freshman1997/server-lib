#include "app/bootstrap.h"
#include "app/endpoint_manager.h"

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
                                          int port,
                                          const std::string &protocol = "tcp",
                                          std::size_t instances = 1)
    {
        yuan::app::ServiceDefinition def;
        def.descriptor.name = name;
        def.descriptor.placement.mode = mode;
        def.descriptor.placement.instances = instances;
        def.descriptor.endpoints.push_back(yuan::app::ServiceEndpoint{ name + "_ep", "0.0.0.0", port, protocol });
        def.factory = []() { return std::make_shared<DummyService>(); };
        return def;
    }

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
    // 1. Replicated service on distinct workers -> reuse_port
    {
        std::vector<yuan::app::ServiceDefinition> defs;
        defs.push_back(make_def("http", yuan::app::PlacementMode::all_workers, 8080));
        const auto workers = yuan::app::build_worker_plan(3, defs);
        const auto plan = yuan::app::EndpointManager::build_plan(workers);
        if (!check(plan.valid(), "replicated all_workers plan should be valid")) {
            return 1;
        }
        if (!check(plan.bindings.size() == 1 && plan.bindings[0].requires_reuse_port(),
                   "replicated all_workers binding should require reuse_port")) {
            return 1;
        }
    }

    // 2. Two different services on same port -> conflict
    {
        std::vector<yuan::app::ServiceDefinition> defs;
        defs.push_back(make_def("http", yuan::app::PlacementMode::singleton, 8080));
        defs.push_back(make_def("ws", yuan::app::PlacementMode::singleton, 8080));
        const auto workers = yuan::app::build_worker_plan(2, defs);
        const auto plan = yuan::app::EndpointManager::build_plan(workers);
        if (!check(!plan.valid(), "two services on same port should conflict")) {
            return 1;
        }
    }

    // 3. Bootstrap should reject conflicting endpoint plan
    {
        yuan::app::RuntimeContext ctx;
        ctx.config.run_mode = yuan::app::RunMode::multi_thread;
        ctx.config.worker_count = 2;
        yuan::app::Application app(ctx);
        auto d1 = make_def("svc_a", yuan::app::PlacementMode::singleton, 9090);
        auto d2 = make_def("svc_b", yuan::app::PlacementMode::singleton, 9090);
        app.add_service(d1.descriptor, d1.factory);
        app.add_service(d2.descriptor, d2.factory);
        yuan::app::Bootstrap bootstrap(app);
        if (!check(!bootstrap.run(), "bootstrap should fail on endpoint conflict")) {
            return 1;
        }
    }

    std::cout << "endpoint_manager test passed\n";
    return 0;
}
