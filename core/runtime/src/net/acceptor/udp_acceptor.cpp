#include "net/acceptor/udp_acceptor.h"

#include "base/platform.h"
#include "logger.h"
#include "net/handler/connection_handler.h"
#include "net/socket/socket_ops.h"

#include <algorithm>
#include <cstring>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#endif

namespace yuan::net
{
    UdpAcceptor::UdpAcceptor(Socket socket, timer::TimerManager *timerManager)
        : socket_(std::move(socket)),
          timer_manager_(timerManager)
    {
    }

    UdpAcceptor::~UdpAcceptor()
    {
        close();
        instance_.reset();
        LOG_INFO("udp acceptor close");
    }

    bool UdpAcceptor::listen()
    {
        if (!socket_.valid()) {
            return false;
        }

        instance_ = std::make_unique<UdpInstance>(this);
        instance_->set_options(udp_options_);
        return true;
    }

    UdpConnectionMetrics UdpAcceptor::metrics() const
    {
        return instance_ ? instance_->metrics() : UdpConnectionMetrics{};
    }

    void UdpAcceptor::close()
    {
        if (loop_ && loop_->is_running() && !loop_->is_in_loop_thread()) {
            loop_->run_in_loop_sync([this]() { close(); });
            return;
        }
        watch_.reset();
        loop_ = nullptr;
        conn_handler_.reset();
        socket_.close();
    }

    void UdpAcceptor::on_io_event(IoEvent revents)
    {
        if (has_event(revents, IoEvent::read)) {
            on_read_event();
        }
        if (has_event(revents, IoEvent::write)) {
            on_write_event();
        }
    }

    void UdpAcceptor::on_read_event()
    {
        if (!socket_.valid() || !instance_) {
            return;
        }

        for (;;) {
            const auto max_datagram_size = instance_->options().max_datagram_size;
            ::yuan::buffer::ByteBuffer packet(max_datagram_size);
            InetAddress peer_addr;
            const int bytes = socket::recv_from(socket_.fd(),
                                                reinterpret_cast<uint8_t *>(packet.write_ptr()),
                                                packet.writable_bytes(),
                                                &peer_addr);
            if (bytes <= 0) {
                if (bytes < 0) {
                    const int err = platform::GetLastNativeError();
                    if (!platform::IsNativeRetryableError(err)) {
                        instance_->account_receive_error();
                    }
                }
                break;
            }

            packet.commit(static_cast<std::size_t>(bytes));
            instance_->account_read(static_cast<std::size_t>(bytes));
            instance_->dispatch_datagram(peer_addr, std::move(packet), conn_handler_, loop_);
        }
    }

    void UdpAcceptor::on_write_event()
    {
        if (!instance_) {
            return;
        }
        instance_->flush_pending_writes();
        if (!instance_->has_pending_writes() && watch_) {
            watch_.disable(IoEvent::write);
        }
    }

    int UdpAcceptor::send_datagram(const InetAddress &address, const ::yuan::buffer::ByteBuffer &buff)
    {
        if (!socket_.valid() || buff.readable_bytes() == 0) {
            return 0;
        }
        const auto max_size = instance_ ? instance_->options().max_datagram_size : UDP_DATA_LIMIT;
        const auto send_size = (std::min)(buff.readable_bytes(), max_size);
        const int rc = socket::send_to(socket_.fd(),
                                       address,
                                       reinterpret_cast<const uint8_t *>(buff.read_ptr()),
                                       send_size);
        if (rc < 0 && instance_) {
            instance_->account_send_error();
        }
        return rc;
    }

    void UdpAcceptor::request_write_event()
    {
        if (watch_) {
            watch_.enable(IoEvent::read | IoEvent::write);
        }
    }

    std::shared_ptr<Connection> UdpAcceptor::connect_peer(const InetAddress &peer,
                                                          std::shared_ptr<ConnectionHandler> handler)
    {
        if (!instance_) {
            return nullptr;
        }
        auto conn = instance_->get_or_create_peer(peer);
        if (!conn) {
            return nullptr;
        }
        if (handler) {
            conn->set_connection_handler(std::move(handler));
        }
        conn->set_event_loop(loop_);
        conn->set_state(ConnectionState::connected);
        return conn;
    }

    void UdpAcceptor::set_event_loop(EventLoop *loop)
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

    void UdpAcceptor::set_connection_handler(std::shared_ptr<ConnectionHandler> connHandler)
    {
        conn_handler_ = std::move(connHandler);
    }
} // namespace yuan::net
