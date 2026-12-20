#include "server/server_file_stream.h"
#include "common/file_stream.h"
#include "net/acceptor/acceptor_factory.h"
#include "net/acceptor/stream_acceptor.h"
#include "net/socket/inet_address.h"
#include "net/socket/socket.h"
#include "common/session.h"
#include "handler/ftp_app.h"
#include "net/runtime/network_runtime.h"
#include "logger.h"

#include <cassert>
#include <memory>

namespace yuan::net::ftp
{
    ServerFtpFileStream::ServerFtpFileStream(FtpSession * session)
        : FtpFileStream(session)
    {
    }

    ServerFtpFileStream::~ServerFtpFileStream()
    {
        if (acceptor_) {
            acceptor_->close();
            acceptor_.reset();
        }
    }

    void ServerFtpFileStream::on_connected(Connection & conn)
    {
        FtpFileStream::on_connected(conn);
    }

    bool ServerFtpFileStream::start(const InetAddress & addr)
    {
        assert(session_);
        if (acceptor_) {
            return true;
        }

        Socket sock(addr.get_ip(), addr.get_port());
        if (!sock.valid()) {
            LOG_ERROR("cant create socket file descriptor!");
            return false;
        }

        sock.set_reuse(true);
        sock.set_non_blocking(true);
        if (!sock.bind()) {
            LOG_ERROR("cant bind port: {}!", addr.get_port());
            return false;
        }

        acceptor_ = create_stream_acceptor(std::move(sock));
        if (!acceptor_ || !acceptor_->listen()) {
            LOG_ERROR("cant listen on port: {}!", addr.get_port());
            acceptor_.reset();
            return false;
        }

        auto runtime = session_->get_app()->get_runtime();
        assert(runtime);

        runtime->register_acceptor(*acceptor_, std::shared_ptr<ConnectionHandler>(this, [](ConnectionHandler *) {}));

        return true;
    }

    void ServerFtpFileStream::quit(const InetAddress & addr)
    {
        FtpFileStream::quit(addr);
    }
}
