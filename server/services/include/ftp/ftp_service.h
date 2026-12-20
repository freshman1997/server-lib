#ifndef __SERVER_FTP_SERVICE_H__
#define __SERVER_FTP_SERVICE_H__

#include "server/ftp_server.h"
#include "server/common/include/server_runtime_host.h"
#include "app/service.h"

#include <memory>

namespace yuan::server
{

    class FtpService : public yuan::app::Service
    {
    public:
        explicit FtpService(int port);
        ~FtpService() override;

        bool init() override;
        bool start() override;
        bool stop() override;
        void on_attach(const yuan::app::RuntimeContext &context) override;

        yuan::net::ftp::FtpServer &server();
        const yuan::net::ftp::FtpServer &server() const;

    private:
        int port_;
        std::unique_ptr<yuan::net::ftp::FtpServer> server_;
        ServerRuntimeHost host_;
        yuan::NonOwningPtr<yuan::net::NetworkRuntime> shared_runtime_ = nullptr;
    };

} // namespace yuan::server

#endif
