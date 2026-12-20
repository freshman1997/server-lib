#include "plugin_service_catalog.h"

#include "app/service.h"
#include "app/service_registry.h"

#include <utility>

namespace yuan::app
{

PluginServiceCatalog::PluginServiceCatalog(std::shared_ptr<ServiceRegistry> registry)
    : registry_(std::move(registry))
{
}

bool PluginServiceCatalog::has_service(const std::string &name) const
{
    return registry_ && registry_->find_service(name);
}

std::vector<plugin::HostServiceDescriptor> PluginServiceCatalog::list_services() const
{
    std::vector<plugin::HostServiceDescriptor> descriptors;
    if (!registry_) {
        return descriptors;
    }

    for (const auto &service : registry_->list_descriptors()) {
        plugin::HostServiceDescriptor descriptor;
        descriptor.name = service.name;
        descriptor.type_name = service.type_name;
        descriptor.contract_id = service.type_name.empty() ? service.name : service.type_name;
        descriptor.contract_version = 1;
        descriptors.push_back(std::move(descriptor));
    }

    return descriptors;
}

std::any PluginServiceCatalog::get_service(const std::string &name) const
{
    if (!registry_) {
        return {};
    }
    auto svc = registry_->find_service(name);
    if (!svc) {
        return {};
    }
    return svc;
}

bool PluginServiceCatalog::describe_service(const std::string &name,
                                            plugin::HostServiceDescriptor &descriptor) const
{
    if (!registry_) {
        return false;
    }

    yuan::app::ServiceDescriptor app_descriptor;
    if (!registry_->describe_service(name, app_descriptor)) {
        return false;
    }

    descriptor.name = app_descriptor.name;
    descriptor.type_name = app_descriptor.type_name;
    descriptor.contract_id = app_descriptor.type_name.empty() ? app_descriptor.name : app_descriptor.type_name;
    descriptor.contract_version = 1;
    return true;
}

} // namespace yuan::app
