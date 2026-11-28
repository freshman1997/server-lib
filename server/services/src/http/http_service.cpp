#include "http/http_service.h"
#include "proxy.h"
#include "reverse_proxy.h"

#include <future>

#if __has_include("proxy/websocket_proxy.h")
#include "proxy/websocket_proxy.h"
#define YUAN_HAS_WEBSOCKET_PROXY 1
#endif

namespace yuan::server
{
    HttpService::HttpService(int port, yuan::net::http::HttpServerConfig config)
        : port_(port), config_(std::move(config)), server_(std::make_unique<yuan::net::http::HttpServer>(config_)), host_({ "http", "http", port })
    {
        server_->set_proxy_factory(yuan::net::http::create_http_proxy_handler);
    }

    HttpService::~HttpService()
    {
        stop();
    }

    bool HttpService::init()
    {
        if (!server_) {
            return false;
        }

        const bool ok = shared_runtime_ ? server_->init(port_, *shared_runtime_) : server_->init(port_);
        if (!ok) {
            return false;
        }
#ifdef YUAN_HAS_WEBSOCKET_PROXY
        if (auto *proxy = server_->get_proxy()) {
            yuan::net::websocket::WebSocketProxy::install(*server_, *proxy);
        }
#endif
        if (server_configurator_ && !server_configurator_(*this)) {
            server_->stop();
            return false;
        }
        return true;
    }

    void HttpService::set_runtime_context(const yuan::app::RuntimeContext &context)
    {
        runtime_context_ = context;
        host_.set_runtime_context(context);
        shared_runtime_ = context.shared_runtime;
        if (context.listener_reuse_port) {
            config_.listen_options.reuse_port = true;
            if (server_) {
                server_->set_listen_options(config_.listen_options);
            }
        }
    }

    yuan::timer::TimerManager *HttpService::resource_usage_timer_manager()
    {
        if (shared_runtime_) {
            return shared_runtime_->timer_manager();
        }
        auto *runtime = server_ ? server_->runtime() : nullptr;
        return runtime ? runtime->timer_manager() : nullptr;
    }

    const char *HttpService::resource_usage_report_name() const
    {
        return runtime_context_.app_name.empty() ? "http" : runtime_context_.app_name.c_str();
    }

    void HttpService::set_server_configurator(ServerConfigurator configurator)
    {
        server_configurator_ = std::move(configurator);
    }

    void HttpService::start()
    {
        if (shared_runtime_) {
            host_.start_inline([this]() { server_->serve(); });
            return;
        }
        host_.start([this]() { server_->serve(); });
    }

    bool HttpService::stop()
    {
        auto stop_server = [server = server_.get()]() {
            if (server) {
                server->stop();
            }
        };

        auto *runtime = shared_runtime_;
        if (!runtime && server_) {
            runtime = server_->runtime();
        }

        if (runtime && runtime->event_loop() && host_.is_started()) {
            auto done = std::make_shared<std::promise<void>>();
            auto future = done->get_future();
            runtime->dispatch([stop_server, done]() mutable {
                stop_server();
                done->set_value();
            });
            future.wait();
            host_.stop();
            return true;
        }

        host_.stop(std::move(stop_server));
        
        return true;
    }

    yuan::net::http::HttpServer &HttpService::server()
    {
        return *server_;
    }

    const yuan::net::http::HttpServer &HttpService::server() const
    {
        return *server_;
    }
}
