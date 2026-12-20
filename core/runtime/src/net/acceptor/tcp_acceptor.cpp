#include "net/acceptor/tcp_acceptor.h"

#include "base/platform.h"
#include "event/event_loop.h"
#include "logger.h"
#include "net/connection/connection.h"
#include "net/connection/connection_factory.h"
#include "net/handler/connection_handler.h"
#include "net/security/ssl_handler.h"
#include "net/security/ssl_module.h"
#include "net/socket/inet_address.h"
#include "net/socket/socket_ops.h"

#include <cstring>
#include <utility>

namespace yuan::net
{
    TcpAcceptor::TcpAcceptor(Socket socket)
        : socket_(std::move(socket))
    {
    }

    TcpAcceptor::~TcpAcceptor()
    {
        close();
        LOG_INFO("tcp acceptor close");
    }

    bool TcpAcceptor::listen()
    {
        return listen(128);
    }

    bool TcpAcceptor::listen(const int backlog)
    {
        if (!socket_.valid() || !socket_.listen(backlog)) {
            close();
            return false;
        }
        return true;
    }

    void TcpAcceptor::close()
    {
        if (loop_ && loop_->is_running() && !loop_->is_in_loop_thread()) {
            loop_->run_in_loop_sync([this]() { close(); });
            return;
        }
        notify_accept_waiters(std::shared_ptr<Connection>{});
        watch_.reset();
        loop_ = nullptr;
        conn_handler_.reset();
        socket_.close();
    }

    void TcpAcceptor::on_io_event(IoEvent revents)
    {
        if (has_event(revents, IoEvent::read)) {
            on_read_event();
        }
        if (has_event(revents, IoEvent::write)) {
            close();
        }
    }

    void TcpAcceptor::on_read_event()
    {
        if (!socket_.valid()) {
            return;
        }

        while (true) {
            sockaddr_storage peer_storage{};
            std::memset(&peer_storage, 0, sizeof(sockaddr_storage));
            const int conn_fd = socket_.accept(peer_storage);
            if (conn_fd < 0) {
#ifdef _DEBUG
                const int err = platform::GetLastNativeError();
                const auto kind = platform::ClassifyNativeError(err);
                if (!(platform::IsNativeRetryableError(err) ||
                      kind == platform::NativeError::connection_aborted)) {
                    LOG_ERROR("error connection {}", err);
                }
#endif
                break;
            }

            InetAddress peer_addr(peer_storage);

            std::shared_ptr<SSLHandler> ssl_handler;
            if (ssl_module_) {
                ssl_handler = ssl_module_->create_handler(conn_fd, SSLHandler::SSLMode::acceptor_);
                if (!ssl_handler) {
                    if (auto msg = ssl_module_->get_error_message()) {
                        LOG_ERROR("ssl error: {}", msg->c_str());
                    }
                    socket::close_fd(conn_fd);
                    continue;
                }
            }

            auto conn = create_stream_connection(peer_addr.get_ip(), peer_addr.get_port(), conn_fd);
            conn->set_event_loop(loop_);
            if (conn_handler_) {
                conn->set_connection_handler(conn_handler_);
            }

            if (ssl_handler) {
                conn->set_ssl_handler(ssl_handler);
                conn->set_ssl_handshaking(true);
                conn->enable_ssl_handshake_events();
            }

            if (loop_) {
                loop_->on_new_connection(conn);
            }
            if (conn_handler_) {
                conn_handler_->on_connected(*conn);
            }
            notify_accept_waiters(conn);
        }
    }

    void TcpAcceptor::set_event_loop(EventLoop *loop)
    {
        if (loop_ == loop) {
            return;
        }

        watch_.reset();
        loop_ = loop;
        if (loop_ && socket_.valid()) {
            watch_ = loop_->watch_fd(socket_.fd(), IoEvent::read, [this](IoEvent revents) {
                on_io_event(revents);
            });
        }
    }

    void TcpAcceptor::set_connection_handler(std::shared_ptr<ConnectionHandler> connHandler)
    {
        conn_handler_ = std::move(connHandler);
    }

    void TcpAcceptor::set_ssl_module(std::shared_ptr<SSLModule> module)
    {
        ssl_module_ = std::move(module);
    }
} // namespace yuan::net
