#ifndef __SERVER_WEBSOCKET_SERVICE_H__
#define __SERVER_WEBSOCKET_SERVICE_H__

#include "server/common/include/server_runtime_host.h"
#include "app/service.h"
#include "websocket.h"

#include <memory>
#include <functional>
#include <string_view>

namespace yuan::server
{
    class WebSocketService : public yuan::app::Service
    {
    public:
        explicit WebSocketService(int port);
        ~WebSocketService() override;

        bool init() override;
        bool start() override;
        bool stop() override;
        void on_attach(const yuan::app::RuntimeContext &context) override;

        yuan::net::websocket::WebSocketServer &server();
        const yuan::net::websocket::WebSocketServer &server() const;

        void set_data_handler(yuan::net::websocket::WebSocketDataHandler *handler);

        void set_origin_validator(std::function<bool(std::string_view)> validator);

        void set_auth_validator(std::function<bool(const yuan::net::http::HttpRequest &)> validator);

    private:
        int port_;
        std::unique_ptr<yuan::net::websocket::WebSocketServer> server_;
        yuan::net::websocket::WebSocketDataHandler *handler_ = nullptr;
        ServerRuntimeHost host_;
        yuan::NonOwningPtr<yuan::net::NetworkRuntime> shared_runtime_ = nullptr;
    };

} // namespace yuan::server

#endif
