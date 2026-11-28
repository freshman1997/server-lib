#ifndef __SERVER_HTTP_SERVICE_H__
#define __SERVER_HTTP_SERVICE_H__

#include "http_server.h"
#include "server/proxy/include/server_runtime_host.h"
#include "service.h"

#include <functional>
#include <memory>

namespace yuan::server
{
    class HttpService : public yuan::app::Service, public yuan::app::RuntimeContextAwareService
    {
    public:
        explicit HttpService(int port, yuan::net::http::HttpServerConfig config = {});
        ~HttpService() override;

        using ServerConfigurator = std::function<bool(HttpService &)>;
        bool init() override;
        void start() override;
        bool stop() override;
        void set_runtime_context(const yuan::app::RuntimeContext &context) override;
        yuan::timer::TimerManager *resource_usage_timer_manager() override;
        const char *resource_usage_report_name() const override;
        void set_server_configurator(ServerConfigurator configurator);
        yuan::net::http::HttpServer &server();
        const yuan::net::http::HttpServer &server() const;

    private:
        int port_;
        yuan::net::http::HttpServerConfig config_;
        std::unique_ptr<yuan::net::http::HttpServer> server_;
        ServerConfigurator server_configurator_;
        ServerRuntimeHost host_;
        yuan::app::RuntimeContext runtime_context_{};
        yuan::net::NetworkRuntime *shared_runtime_ = nullptr;
    };
}

#endif
