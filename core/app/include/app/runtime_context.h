#ifndef __YUAN_APP_RUNTIME_CONTEXT_H__
#define __YUAN_APP_RUNTIME_CONTEXT_H__

#include "app/app_config.h"
#include "base/non_owning_ptr.h"

#include <cstddef>
#include <memory>
#include <string>

namespace yuan::eventbus
{
    class EventBus;
    class EventTypeRegistry;
}

namespace yuan::net
{
    class NetworkRuntime;
}

namespace yuan::app
{
    class ServiceRegistry;

    struct WorkerIdentity
    {
        std::size_t worker_index = 0;
        std::size_t worker_count = 1;
        bool is_worker_process = false;
    };

    struct ServiceIdentity
    {
        std::string service_name;
        std::size_t service_index = 0;
        std::size_t instance_index = 0;
        std::size_t instance_count = 1;
        bool listener_reuse_port = false;
    };

    struct RuntimeServices
    {
        std::shared_ptr<eventbus::EventBus> event_bus;
        std::shared_ptr<ServiceRegistry> service_registry;
        std::shared_ptr<eventbus::EventTypeRegistry> event_type_registry;
        NonOwningPtr<net::NetworkRuntime> shared_runtime = nullptr;
    };

    struct RuntimeContext
    {
        AppConfig config{};
        WorkerIdentity worker{};
        ServiceIdentity service{};
        RuntimeServices services{};
    };

    using RuntimeContextPtr = std::shared_ptr<RuntimeContext>;

    void normalize_runtime_context(RuntimeContext &context);

} // namespace yuan::app

#endif
