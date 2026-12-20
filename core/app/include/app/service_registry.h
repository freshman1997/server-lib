#ifndef __YUAN_APP_SERVICE_REGISTRY_H__
#define __YUAN_APP_SERVICE_REGISTRY_H__

#include "app/service_descriptor.h"

#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace yuan::app
{
    class ServiceRegistry
    {
    public:
        bool register_service(const std::string &name, const std::shared_ptr<Service> &service);
        bool register_service(const ServiceDescriptor &descriptor, const std::shared_ptr<Service> &service);
        void unregister_service(const std::string &name);

        std::shared_ptr<Service> find_service(const std::string &name) const;
        bool describe_service(const std::string &name, ServiceDescriptor &descriptor) const;
        std::vector<std::string> list_services() const;
        std::vector<ServiceDescriptor> list_descriptors() const;

        template <typename T>
        std::shared_ptr<T> find_service_as(const std::string &name) const
        {
            static_assert(std::is_base_of_v<Service, T>, "T must derive from Service");
            return std::dynamic_pointer_cast<T>(find_service(name));
        }

    private:
        struct RegistryEntry
        {
            ServiceDescriptor descriptor;
            std::shared_ptr<Service> service;
        };

        mutable std::mutex mutex_;
        std::unordered_map<std::string, RegistryEntry> services_;
    };

} // namespace yuan::app

#endif
