#include "app/application.h"

#include <iostream>
#include <memory>

namespace
{
    class DummyService : public yuan::app::Service
    {
    public:
        void on_attach(const yuan::app::RuntimeContext &context) override
        {
            attached_name = context.service.service_name;
        }
        bool init() override { initialized = true; return true; }
        bool start() override { started = true; return true; }
        bool stop() override { stopped = true; return true; }

        std::string attached_name;
        bool initialized = false;
        bool started = false;
        bool stopped = false;
    };
}

int main()
{
    yuan::app::Application app;
    yuan::app::ServiceDescriptor desc;
    desc.name = "factory_svc";
    desc.placement.mode = yuan::app::PlacementMode::all_workers;

    std::shared_ptr<DummyService> created;
    if (!app.add_service(desc, [&created]() -> std::shared_ptr<yuan::app::Service> {
            created = std::make_shared<DummyService>();
            return created;
        })) {
        std::cerr << "add_service factory failed\n";
        return 1;
    }

    if (app.service_definitions().size() != 1) {
        std::cerr << "expected 1 service definition\n";
        return 1;
    }

    if (!app.start()) {
        std::cerr << "app.start failed\n";
        return 1;
    }

    if (!created || !created->initialized || !created->started || created->attached_name != "factory_svc") {
        std::cerr << "service lifecycle mismatch\n";
        return 1;
    }

    if (app.service_state("factory_svc") != yuan::app::ServiceState::running) {
        std::cerr << "expected running service state\n";
        return 1;
    }

    if (!app.stop() || !created->stopped) {
        std::cerr << "app.stop failed\n";
        return 1;
    }

    std::cout << "service_definition_registration test passed\n";
    return 0;
}
