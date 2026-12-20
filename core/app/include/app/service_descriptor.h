#ifndef __YUAN_APP_SERVICE_DESCRIPTOR_H__
#define __YUAN_APP_SERVICE_DESCRIPTOR_H__

#include "app/service.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace yuan::app
{
    enum class PlacementMode {
        singleton,
        all_workers,
        sharded,
        dedicated,
        disabled,
    };

    struct ServicePlacement
    {
        PlacementMode mode = PlacementMode::singleton;
        std::size_t instances = 1;
        bool restart_failed_instances = true;
    };

    struct ServiceEndpoint
    {
        std::string name;
        std::string host = "0.0.0.0";
        int port = 0;
        std::string protocol = "tcp";
    };

    struct ServiceDescriptor
    {
        std::string name;
        std::string type_name;
        ServicePlacement placement{};
        std::vector<ServiceEndpoint> endpoints;
        std::vector<std::string> depends_on;
    };

    using ServiceFactory = std::function<std::shared_ptr<Service>()>;

    struct ServiceDefinition
    {
        ServiceDescriptor descriptor;
        ServiceFactory factory;

        std::shared_ptr<Service> create_instance() const
        {
            return factory ? factory() : nullptr;
        }
    };

    struct ServiceInstanceRuntime
    {
        std::size_t service_index = 0;
        std::size_t service_instance_index = 0;
        std::size_t service_instance_count = 1;
        bool listener_reuse_port = false;
    };

    struct ServiceEntry
    {
        ServiceDescriptor descriptor;
        std::shared_ptr<Service> service;
        ServiceInstanceRuntime runtime{};
        ServiceState state = ServiceState::created;
    };

} // namespace yuan::app

#endif
