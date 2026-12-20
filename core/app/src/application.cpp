#include "app/application.h"

#include "app/app_events.h"
#include "base/eventbus/event_bus.h"
#include "base/eventbus/event_type_registry.h"
#include "net/runtime/network_runtime.h"

#include <exception>
#include <chrono>
#include <queue>
#include <typeinfo>
#include <unordered_map>

namespace yuan::app
{
    namespace
    {
        RuntimeContext make_service_context(const RuntimeContext &context, const ServiceEntry &entry)
        {
            auto service_context = context;
            service_context.service.service_name = entry.descriptor.name;
            service_context.service.service_index = entry.runtime.service_index;
            service_context.service.instance_index = entry.runtime.service_instance_index;
            service_context.service.instance_count = entry.runtime.service_instance_count == 0
                ? 1
                : entry.runtime.service_instance_count;
            service_context.service.listener_reuse_port = entry.runtime.listener_reuse_port;
            return service_context;
        }

        void register_builtin_event_types(eventbus::EventTypeRegistry &registry)
        {
            using namespace eventbus;
            registry.register_type(events::application_initialized, "lifecycle", "ApplicationEvent",
                                   "Application finished initialization", EventScope::global);
            registry.register_type(events::application_started, "lifecycle", "ApplicationEvent",
                                   "Application started", EventScope::global);
            registry.register_type(events::application_stopping, "lifecycle", "ApplicationEvent",
                                   "Application stopping", EventScope::global);
            registry.register_type(events::service_initialized, "lifecycle", "ServiceEvent",
                                   "Service finished initialization", EventScope::global);
            registry.register_type(events::service_started, "lifecycle", "ServiceEvent",
                                   "Service started", EventScope::global);
            registry.register_type(events::service_stopped, "lifecycle", "ServiceEvent",
                                   "Service stopped", EventScope::global);
            registry.register_type(events::worker_started, "supervisor", "WorkerProcessEvent",
                                   "Worker started", EventScope::global);
            registry.register_type(events::worker_exited, "supervisor", "WorkerProcessEvent",
                                   "Worker exited", EventScope::global);
            registry.register_type(events::worker_restarted, "supervisor", "WorkerProcessEvent",
                                   "Worker restarted", EventScope::global);
            registry.register_type(events::worker_restart_limit_reached, "supervisor", "WorkerProcessEvent",
                                   "Worker restart limit reached", EventScope::global);
            registry.register_type(events::supervisor_state_changed, "supervisor", "SupervisorStateEvent",
                                   "Supervisor state changed", EventScope::global);
        }
    } // namespace

    Application::Application(RuntimeContext context)
        : context_(std::move(context))
    {
        normalize_runtime_context(context_);
    }

    Application::~Application()
    {
        resource_reporter_.stop();
    }

    void Application::set_context(RuntimeContext context)
    {
        context_ = std::move(context);
        normalize_runtime_context(context_);
    }

    const RuntimeContext &Application::context() const noexcept
    {
        return context_;
    }

    bool Application::has_service_name(const std::string &name) const
    {
        return registered_names_.count(name) > 0;
    }

    bool Application::add_service(const std::string &name, std::shared_ptr<Service> service)
    {
        ServiceDescriptor descriptor;
        descriptor.name = name;
        return add_service(descriptor, std::move(service));
    }

    bool Application::add_service(const ServiceDescriptor &descriptor, std::shared_ptr<Service> service)
    {
        ServiceInstanceRuntime runtime;
        runtime.service_index = entries_.size();
        return add_service_instance(descriptor, std::move(service), runtime);
    }

    bool Application::add_service(ServiceDescriptor descriptor, ServiceFactory factory)
    {
        if (descriptor.name.empty() || !factory) {
            return false;
        }
        if (has_service_name(descriptor.name)) {
            return false;
        }
        registered_names_.insert(descriptor.name);
        definitions_.push_back(ServiceDefinition{ std::move(descriptor), std::move(factory) });
        return true;
    }

    bool Application::add_service_instance(const ServiceDescriptor &descriptor,
                                           std::shared_ptr<Service> service,
                                           ServiceInstanceRuntime runtime)
    {
        if (descriptor.name.empty() || !service) {
            return false;
        }
        if (has_service_name(descriptor.name)) {
            return false;
        }

        ServiceDescriptor normalized = descriptor;
        if (normalized.type_name.empty()) {
            normalized.type_name = typeid(*service).name();
        }
        if (runtime.service_instance_count == 0) {
            runtime.service_instance_count = 1;
        }

        registered_names_.insert(normalized.name);
        entries_.push_back(ServiceEntry{ std::move(normalized), std::move(service), runtime, ServiceState::created });
        return true;
    }

    const std::vector<ServiceDefinition> &Application::service_definitions() const noexcept
    {
        return definitions_;
    }

    const std::vector<ServiceEntry> &Application::services() const noexcept
    {
        return entries_;
    }

    ServiceState Application::service_state(const std::string &name) const noexcept
    {
        for (const auto &entry : entries_) {
            if (entry.descriptor.name == name) {
                return entry.state;
            }
        }
        return ServiceState::stopped;
    }

    HealthStatus Application::health() const noexcept
    {
        HealthStatus overall = HealthStatus::healthy;
        for (const auto &entry : entries_) {
            if (!entry.service || entry.state == ServiceState::failed) {
                return HealthStatus::unhealthy;
            }
            const auto h = entry.service->health();
            if (h == HealthStatus::unhealthy) {
                return HealthStatus::unhealthy;
            }
            if (h == HealthStatus::degraded) {
                overall = HealthStatus::degraded;
            }
        }
        return overall;
    }

    bool Application::materialize_definitions()
    {
        for (std::size_t i = 0; i < definitions_.size(); ++i) {
            const auto &def = definitions_[i];
            bool already_materialized = false;
            for (const auto &entry : entries_) {
                if (entry.descriptor.name == def.descriptor.name) {
                    already_materialized = true;
                    break;
                }
            }
            if (already_materialized) {
                continue;
            }
            auto instance = def.create_instance();
            if (!instance) {
                return false;
            }
            ServiceDescriptor desc = def.descriptor;
            if (desc.type_name.empty()) {
                desc.type_name = typeid(*instance).name();
            }
            ServiceInstanceRuntime runtime;
            runtime.service_index = i;
            runtime.service_instance_index = 0;
            runtime.service_instance_count = 1;
            entries_.push_back(ServiceEntry{ std::move(desc), std::move(instance), runtime, ServiceState::created });
        }
        return true;
    }

    bool Application::resolve_start_order(std::vector<std::size_t> &order) const
    {
        order.clear();
        const std::size_t n = entries_.size();
        if (n == 0) {
            return true;
        }

        std::unordered_map<std::string, std::size_t> name_to_index;
        name_to_index.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            name_to_index[entries_[i].descriptor.name] = i;
        }

        std::vector<std::vector<std::size_t>> dependents(n);
        std::vector<std::size_t> in_degree(n, 0);

        for (std::size_t i = 0; i < n; ++i) {
            for (const auto &dep : entries_[i].descriptor.depends_on) {
                const auto it = name_to_index.find(dep);
                if (it == name_to_index.end()) {
                    return false;
                }
                if (it->second == i) {
                    return false;
                }
                dependents[it->second].push_back(i);
                ++in_degree[i];
            }
        }

        std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<std::size_t>> ready;
        for (std::size_t i = 0; i < n; ++i) {
            if (in_degree[i] == 0) {
                ready.push(i);
            }
        }

        order.reserve(n);
        while (!ready.empty()) {
            const auto u = ready.top();
            ready.pop();
            order.push_back(u);
            for (const auto v : dependents[u]) {
                if (--in_degree[v] == 0) {
                    ready.push(v);
                }
            }
        }

        return order.size() == n;
    }

    void Application::rollback_entries(const std::vector<std::size_t> &indices, bool unregister)
    {
        for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
            auto &entry = entries_[*it];
            if (entry.service) {
                entry.state = ServiceState::stopping;
                try {
                    (void)entry.service->stop();
                } catch (...) {
                }
            }
            entry.state = ServiceState::stopped;
            if (context_.services.event_bus) {
                const auto service_ctx = make_service_context(context_, entry);
                context_.services.event_bus->publish(
                    events::service_stopped,
                    make_service_event(service_ctx, entry.descriptor.name));
            }
            if (unregister && context_.services.service_registry) {
                context_.services.service_registry->unregister_service(entry.descriptor.name);
            }
        }
    }

    bool Application::init()
    {
        if (initialized_) {
            return true;
        }

        normalize_runtime_context(context_);

        if (!context_.services.event_bus) {
            context_.services.event_bus = std::make_shared<eventbus::EventBus>();
        }
        if (!context_.services.service_registry) {
            context_.services.service_registry = std::make_shared<ServiceRegistry>();
        }
        if (!context_.services.event_type_registry) {
            context_.services.event_type_registry = std::make_shared<eventbus::EventTypeRegistry>();
        }
        register_builtin_event_types(*context_.services.event_type_registry);

        if (!materialize_definitions()) {
            return false;
        }

        if (!resolve_start_order(start_order_)) {
            return false;
        }

        std::vector<std::size_t> initialized_indices;
        initialized_indices.reserve(start_order_.size());

        for (const auto idx : start_order_) {
            auto &entry = entries_[idx];
            const auto service_ctx = make_service_context(context_, entry);
            bool ok = false;
            try {
                entry.service->on_attach(service_ctx);
                ok = entry.service->init();
            } catch (...) {
                ok = false;
            }
            if (!ok) {
                entry.state = ServiceState::failed;
                rollback_entries(initialized_indices, true);
                return false;
            }
            entry.state = ServiceState::initialized;
            context_.services.service_registry->register_service(entry.descriptor, entry.service);
            context_.services.event_bus->publish(
                events::service_initialized,
                make_service_event(service_ctx, entry.descriptor.name));
            initialized_indices.push_back(idx);
        }

        initialized_ = true;
        context_.services.event_bus->publish(
            events::application_initialized,
            make_application_event(context_));
        return true;
    }

    bool Application::start()
    {
        if (running_) {
            return true;
        }
        if (!initialized_ && !init()) {
            return false;
        }

        std::vector<std::size_t> started_indices;
        started_indices.reserve(start_order_.size());

        for (const auto idx : start_order_) {
            auto &entry = entries_[idx];
            const auto service_ctx = make_service_context(context_, entry);
            bool ok = false;
            try {
                ok = entry.service->start();
            } catch (...) {
                ok = false;
            }
            if (!ok) {
                entry.state = ServiceState::failed;
                rollback_entries(started_indices, false);
                for (auto it = start_order_.rbegin(); it != start_order_.rend(); ++it) {
                    auto &e = entries_[*it];
                    if (e.state == ServiceState::initialized && e.service) {
                        e.state = ServiceState::stopping;
                        try {
                            (void)e.service->stop();
                        } catch (...) {
                        }
                        e.state = ServiceState::stopped;
                    }
                    if (context_.services.service_registry) {
                        context_.services.service_registry->unregister_service(e.descriptor.name);
                    }
                }
                initialized_ = false;
                return false;
            }
            entry.state = ServiceState::running;
            context_.services.event_bus->publish(
                events::service_started,
                make_service_event(service_ctx, entry.descriptor.name));
            started_indices.push_back(idx);
        }

        if (context_.config.metrics.resource_usage_enabled &&
            context_.services.shared_runtime) {
            metrics::ResourceUsageReportOptions opts;
            opts.enabled = true;
            opts.interval_ms = static_cast<std::uint32_t>(context_.config.metrics.resource_usage_interval_ms);
            opts.name = context_.config.app_name;
            resource_reporter_.start(context_.services.shared_runtime->timer_manager(), std::move(opts));
        }

        running_ = true;
        context_.services.event_bus->publish(
            events::application_started,
            make_application_event(context_));
        return true;
    }

    bool Application::run()
    {
        if (!running_ && !start()) {
            return false;
        }
        for (const auto idx : start_order_) {
            auto &entry = entries_[idx];
            if (entry.service && !entry.service->run()) {
                entry.state = ServiceState::failed;
                return false;
            }
        }
        return true;
    }

    bool Application::stop()
    {
        if (!running_ && !initialized_) {
            return true;
        }

        resource_reporter_.stop();

        if (context_.services.event_bus) {
            context_.services.event_bus->publish(
                events::application_stopping,
                make_application_event(context_));
        }

        // Phase 1: stop every listener before asking any service to drain.
        // This is a separate pass so one service cannot continue admitting
        // work while another service is already draining.
        bool listeners_stopped = true;
        for (auto it = start_order_.rbegin(); it != start_order_.rend(); ++it) {
            auto &entry = entries_[*it];
            if (!entry.service) {
                continue;
            }
            try {
                if (!entry.service->stop_listeners()) {
                    listeners_stopped = false;
                }
            } catch (...) {
                listeners_stopped = false;
            }
        }

        // Phase 2: let services finish in-flight I/O while the shared event
        // loop is still alive.  Each service receives the same absolute
        // deadline, so the whole phase is bounded rather than one timeout per
        // service.
        const auto drain_deadline = std::chrono::steady_clock::now() +
            std::chrono::milliseconds(context_.config.shutdown_drain_timeout_ms);
        bool drain_completed = true;
        for (auto it = start_order_.rbegin(); it != start_order_.rend(); ++it) {
            if (std::chrono::steady_clock::now() >= drain_deadline) {
                drain_completed = false;
                break;
            }
            auto &entry = entries_[*it];
            if (!entry.service) {
                continue;
            }
            try {
                if (!entry.service->drain_io(drain_deadline)) {
                    drain_completed = false;
                }
            } catch (...) {
                drain_completed = false;
            }
        }

        // Phase 3: force service cleanup after drain completion or timeout.
        // A timeout does not skip cleanup; services must close any residual
        // connections in stop().
        bool all_stopped = true;
        for (auto it = start_order_.rbegin(); it != start_order_.rend(); ++it) {
            auto &entry = entries_[*it];
            if (!entry.service) {
                continue;
            }
            entry.state = ServiceState::stopping;
            bool stopped = false;
            try {
                stopped = entry.service->stop();
            } catch (...) {
                stopped = false;
            }
            if (!stopped) {
                all_stopped = false;
            }
        }

        for (auto it = start_order_.rbegin(); it != start_order_.rend(); ++it) {
            auto &entry = entries_[*it];
            entry.state = ServiceState::stopped;
            if (context_.services.event_bus) {
                const auto service_ctx = make_service_context(context_, entry);
                context_.services.event_bus->publish(
                    events::service_stopped,
                    make_service_event(service_ctx, entry.descriptor.name));
            }
            if (context_.services.service_registry) {
                context_.services.service_registry->unregister_service(entry.descriptor.name);
            }
        }

        running_ = false;
        initialized_ = false;
        return listeners_stopped && drain_completed && all_stopped;
    }

    bool Application::is_initialized() const noexcept
    {
        return initialized_;
    }

    bool Application::is_running() const noexcept
    {
        return running_;
    }
} // namespace yuan::app
