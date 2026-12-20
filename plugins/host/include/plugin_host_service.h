#ifndef __YUAN_APP_PLUGIN_HOST_SERVICE_H__
#define __YUAN_APP_PLUGIN_HOST_SERVICE_H__

#include "app/service.h"
#include "plugin/plugin_context.h"
#include "plugin/plugin_events.h"
#include "plugin/host_resource_guard.h"
#include "plugin/plugin_lifecycle_manager.h"
#include "plugin/plugin_permission.h"

#include <memory>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace yuan::plugin
{
    class Plugin;
    class PluginManager;
    class HostScheduler;
    class HostServiceRegistry;
    class HostPermissionGuard;
    class HostResourceGuard;
    class HostHttpInterceptor;
    class HostStorage;
    class HostNetworkRuntime;
}

namespace yuan::app
{

    class PluginEventBusAdapter;
    class PluginHostLogger;
    class PluginServiceCatalog;
    class PluginServiceRegistryAdapter;
    class PluginPermissionGuard;
    class PluginResourceGuard;
    class PluginHttpInterceptor;
    class PluginHostScheduler;
    class PluginHostNetworkRuntime;

    class PluginHostService : public Service
    {
    public:
        using StorageFactory = std::function<std::unique_ptr<plugin::HostStorage>(const std::string &plugin_name)>;

        PluginHostService() = default;
        explicit PluginHostService(const std::string &plugin_path);
        PluginHostService(const std::string &plugin_path, const std::vector<std::string> &plugins);
        ~PluginHostService() override;

        void set_plugin_path(const std::string &plugin_path);
        const std::string &plugin_path() const;

        bool add_plugin(const std::string &plugin_name);
        const std::vector<std::string> &plugins() const;

        bool load_plugin(const std::string &plugin_name);
        bool unload_plugin(const std::string &plugin_name);
        plugin::Plugin *get_plugin(const std::string &plugin_name) const;
        plugin::PluginContext plugin_context(const std::string &plugin_name) const;

        std::vector<std::pair<std::string, bool> > health_check_all() const;
        bool health_check(const std::string &plugin_name) const;

        bool reload_config(const std::string &plugin_name);
        bool reload_plugin(const std::string &plugin_name);
        std::vector<std::string> reload_changed_script_plugins();

        void set_default_permissions(plugin::PluginPermission perm);
        void set_plugin_permissions(const std::string &plugin_name, plugin::PluginPermission perm);
        uint64_t track_plugin_resource(const std::string &plugin_name,
                                       plugin::PluginResourceType type,
                                       plugin::ResourceCleanupFn cleanup,
                                       const std::string &description = "");
        bool untrack_plugin_resource(uint64_t resource_id);
        void set_plugin_resource_quota(const std::string &plugin_name, const plugin::PluginResourceQuota &quota);
        std::string resource_leak_report(const std::string &plugin_name) const;

        void set_http_server_accessor(std::function<void *()> accessor);
        void set_http_installers(
            std::function<uint64_t(std::shared_ptr<plugin::HttpMiddlewareCallback>, std::string)> middleware_installer,
            std::function<uint64_t(std::shared_ptr<plugin::HttpRouteCallback>, std::string, std::string, std::string)> route_installer,
            std::function<bool(uint64_t)> uninstaller);

        void set_storage_factory(StorageFactory factory);
        void enable_redis_storage();

        void on_attach(const RuntimeContext &context) override;
        void set_runtime_context(const RuntimeContext &context);
        const RuntimeContext &runtime_context() const;

        bool init() override;
        bool start() override;
        bool stop() override;

        plugin::PluginLifecycleManager &lifecycle_manager();
        const plugin::PluginLifecycleManager &lifecycle_manager() const;

    private:
        plugin::PluginContext make_base_plugin_context(plugin::HostStorage *storage) const;
        plugin::HostStorage *prepare_plugin_storage(const std::string &plugin_name);
        plugin::PluginRunMode to_plugin_run_mode(RunMode mode) const;
        plugin::PluginEvent make_plugin_event(const std::string &plugin_name) const;
        bool script_entry_path(const std::string &plugin_name, std::string &path) const;
        bool update_script_timestamp(const std::string &plugin_name);

        plugin::PluginManager &plugin_manager() const;

        void setup_lifecycle_callbacks();
        void cleanup_plugin_resources(const std::string &plugin_name);

        std::string plugin_path_;
        std::vector<std::string> plugin_names_;
        std::vector<std::string> loaded_plugins_;
        bool started_ = false;
        RuntimeContext runtime_context_{};
        StorageFactory storage_factory_;
        std::unique_ptr<PluginEventBusAdapter> event_bus_;
        std::unique_ptr<PluginHostLogger> logger_;
        std::unique_ptr<PluginServiceCatalog> service_catalog_;
        std::unique_ptr<PluginHostScheduler> scheduler_;
        std::unique_ptr<PluginServiceRegistryAdapter> service_registry_;
        std::unique_ptr<PluginPermissionGuard> permission_guard_;
        std::unique_ptr<PluginResourceGuard> resource_guard_;
        std::unique_ptr<PluginHttpInterceptor> http_interceptor_;
        std::unique_ptr<PluginHostNetworkRuntime> network_runtime_;
        std::unordered_map<std::string, std::unique_ptr<plugin::HostStorage> > plugin_storages_;
        std::unordered_map<std::string, std::filesystem::file_time_type> script_write_times_;
        std::function<void *()> pending_http_server_accessor_;
        std::function<uint64_t(std::shared_ptr<plugin::HttpMiddlewareCallback>, std::string)> pending_http_middleware_installer_;
        std::function<uint64_t(std::shared_ptr<plugin::HttpRouteCallback>, std::string, std::string, std::string)> pending_http_route_installer_;
        std::function<bool(uint64_t)> pending_http_uninstaller_;
        mutable std::unique_ptr<plugin::PluginManager> plugin_manager_;
    };

} // namespace yuan::app

#endif
