#ifndef __YUAN_APP_APPLICATION_H__
#define __YUAN_APP_APPLICATION_H__

#include "app/metrics/resource_usage_reporter.h"
#include "app/runtime_context.h"
#include "app/service_descriptor.h"
#include "app/service_registry.h"

#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace yuan::app
{
    class Application
    {
    public:
        explicit Application(RuntimeContext context = {});
        ~Application();

        void set_context(RuntimeContext context);
        const RuntimeContext &context() const noexcept;

        bool add_service(const std::string &name, std::shared_ptr<Service> service);
        bool add_service(const ServiceDescriptor &descriptor, std::shared_ptr<Service> service);
        bool add_service(ServiceDescriptor descriptor, ServiceFactory factory);
        bool add_service_instance(const ServiceDescriptor &descriptor,
                                  std::shared_ptr<Service> service,
                                  ServiceInstanceRuntime runtime = {});

        const std::vector<ServiceDefinition> &service_definitions() const noexcept;
        const std::vector<ServiceEntry> &services() const noexcept;

        ServiceState service_state(const std::string &name) const noexcept;
        HealthStatus health() const noexcept;

        bool init();
        bool start();
        bool run();
        bool stop();

        bool is_initialized() const noexcept;
        bool is_running() const noexcept;

    private:
        bool has_service_name(const std::string &name) const;
        bool materialize_definitions();
        bool resolve_start_order(std::vector<std::size_t> &order) const;
        void rollback_entries(const std::vector<std::size_t> &indices, bool unregister);

        RuntimeContext context_;
        std::vector<ServiceDefinition> definitions_;
        std::vector<ServiceEntry> entries_;
        std::vector<std::size_t> start_order_;
        std::unordered_set<std::string> registered_names_;
        metrics::ResourceUsageReporter resource_reporter_;
        bool initialized_ = false;
        bool running_ = false;
    };

} // namespace yuan::app

#endif
