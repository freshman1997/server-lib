#include "ftp/ftp_service.h"

namespace yuan::server
{

    FtpService::FtpService(int port)
        : port_(port), server_(std::make_unique<yuan::net::ftp::FtpServer>()), host_({ "ftp", "ftp", port })
    {
    }

    FtpService::~FtpService()
    {
        stop();
    }

    bool FtpService::init()
    {
        return port_ > 0 && server_ != nullptr;
    }

    void FtpService::on_attach(const yuan::app::RuntimeContext & context)
    {
        host_.on_attach(context);
        shared_runtime_ = context.services.shared_runtime;
    }

    bool FtpService::start()
    {
        if (shared_runtime_) {
            return host_.start_inline([this]() { server_->serve(port_, *shared_runtime_); });
        } else {
            return host_.start([this]() { server_->serve(port_); });
        }
    }

    bool FtpService::stop()
    {
        host_.stop([this]() { server_->quit(); });
        return true;
    }

    yuan::net::ftp::FtpServer &FtpService::server()
    {
        return *server_;
    }

    const yuan::net::ftp::FtpServer &FtpService::server() const
    {
        return *server_;
    }

} // namespace yuan::server
