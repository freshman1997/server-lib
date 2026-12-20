#ifndef __SERVER_RTSP_SERVICE_H__
#define __SERVER_RTSP_SERVICE_H__

#include "rtsp_server.h"
#include "server/common/include/server_runtime_host.h"
#include "app/service.h"

#include <memory>

namespace yuan::server
{

class RtspService : public yuan::app::Service
{
public:
    explicit RtspService(int port);
    ~RtspService() override;

    bool init() override;
    bool start() override;
    bool stop() override;
    void on_attach(const yuan::app::RuntimeContext &context) override;

    yuan::net::rtsp::RtspServer &server();
    const yuan::net::rtsp::RtspServer &server() const;

private:
    int port_;
    std::unique_ptr<yuan::net::rtsp::RtspServer> server_;
    ServerRuntimeHost host_;
    yuan::NonOwningPtr<yuan::net::NetworkRuntime> shared_runtime_ = nullptr;
};

} // namespace yuan::server

#endif
