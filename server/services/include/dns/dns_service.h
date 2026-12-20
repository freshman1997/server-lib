#ifndef __DNS_SERVICE_H__
#define __DNS_SERVICE_H__

#include "dns_server.h"
#include "server/common/include/server_runtime_host.h"
#include "app/service.h"

#include <memory>

namespace yuan::server
{

    class DnsService : public yuan::app::Service
    {
    public:
        explicit DnsService(int port);
        ~DnsService() override;

        bool init() override;
        bool start() override;
        bool stop() override;
        void on_attach(const yuan::app::RuntimeContext &context) override;

        yuan::net::dns::DnsServer &server();
        const yuan::net::dns::DnsServer &server() const;

    private:
        int port_;
        std::unique_ptr<yuan::net::dns::DnsServer> server_;
        ServerRuntimeHost host_;
        yuan::NonOwningPtr<yuan::net::NetworkRuntime> shared_runtime_ = nullptr;
    };

} // namespace yuan::server

#endif
