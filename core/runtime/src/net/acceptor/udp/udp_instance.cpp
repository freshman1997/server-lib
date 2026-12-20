#include "net/acceptor/udp/udp_instance.h"

#include "event/event_loop.h"
#include "net/acceptor/datagram_endpoint.h"
#include "net/acceptor/udp/adapter.h"
#include "net/acceptor/udp/kcp_adapter.h"
#include "net/handler/connection_handler.h"

#include <cassert>
#include <utility>

namespace yuan::net
{
    UdpInstance::UdpInstance(DatagramEndpoint *endpoint)
        : endpoint_(endpoint)
    {
    }

    UdpInstance::~UdpInstance()
    {
        is_closing_ = true;
        for (auto &[addr, conn] : conns_) {
            (void)addr;
            if (conn) {
                conn->abort();
            }
        }
        conns_.clear();
        pending_write_addrs_.clear();
        pending_write_set_.clear();
    }

    std::shared_ptr<UdpConnection> UdpInstance::get_or_create_peer(const InetAddress &address, bool *is_new)
    {
        auto it = conns_.find(address);
        if (it != conns_.end()) {
            if (is_new) {
                *is_new = false;
            }
            return it->second;
        }

        std::shared_ptr<UdpConnection> conn;
        if (adapter_type_ == UdpAdapterType::kcp) {
            auto adapter = std::make_unique<KcpAdapter>();
            auto *raw_adapter = adapter.get();
            conn = std::make_shared<UdpConnection>(address, std::move(adapter));
            if (!raw_adapter->init(conn.get(), get_timer_manager())) {
                return nullptr;
            }
        } else {
            conn = std::make_shared<UdpConnection>(address);
        }

        conn->attach_instance(this);
        conns_.emplace(address, conn);
        metrics_.created_connections++;
        metrics_.active_connections = conns_.size();
        if (is_new) {
            *is_new = true;
        }
        return conn;
    }

    void UdpInstance::dispatch_datagram(const InetAddress &address,
                                        ::yuan::buffer::ByteBuffer packet,
                                        const std::shared_ptr<ConnectionHandler> &handler,
                                        EventLoop *loop)
    {
        bool is_new = false;
        auto conn = get_or_create_peer(address, &is_new);
        if (!conn) {
            return;
        }

        if (!conn->is_connected()) {
            if (handler) {
                conn->set_connection_handler(handler);
            }
            conn->set_event_loop(loop);
            if (loop) {
                loop->on_new_connection(conn);
            }
            conn->set_state(ConnectionState::connected);
        }

        conn->deliver_datagram(std::move(packet));
    }

    int UdpInstance::send_to_peer(const InetAddress &address, const ::yuan::buffer::ByteBuffer &buff)
    {
        assert(endpoint_);
        return endpoint_->send_datagram(address, buff);
    }

    void UdpInstance::account_read(std::size_t bytes)
    {
        metrics_.datagrams_read++;
        metrics_.bytes_read += bytes;
    }

    void UdpInstance::account_drop(std::size_t bytes)
    {
        metrics_.datagrams_dropped++;
        metrics_.bytes_dropped += bytes;
    }

    void UdpInstance::account_send(std::size_t bytes)
    {
        metrics_.datagrams_written++;
        metrics_.bytes_written += bytes;
    }

    void UdpInstance::account_send_error()
    {
        metrics_.send_errors++;
    }

    void UdpInstance::account_receive_error()
    {
        metrics_.receive_errors++;
    }

    UdpConnectionMetrics UdpInstance::metrics() const
    {
        auto result = metrics_;
        result.active_connections = conns_.size();
        return result;
    }

    void UdpInstance::flush_pending_writes()
    {
        const std::size_t count = pending_write_addrs_.size();
        for (std::size_t i = 0; i < count && !pending_write_addrs_.empty(); ++i) {
            auto address = std::move(pending_write_addrs_.front());
            pending_write_addrs_.pop_front();
            pending_write_set_.erase(address);

            auto it = conns_.find(address);
            if (it == conns_.end() || !it->second) {
                continue;
            }
            it->second->on_endpoint_writable();
        }
    }

    void UdpInstance::remove_connection(const InetAddress &address)
    {
        if (is_closing_) {
            return;
        }
        auto it = conns_.find(address);
        if (it != conns_.end()) {
            pending_write_set_.erase(it->first);
            conns_.erase(it);
            metrics_.closed_connections++;
            metrics_.active_connections = conns_.size();
        }
    }

    timer::TimerManager *UdpInstance::get_timer_manager() const
    {
        return endpoint_ ? endpoint_->endpoint_timer_manager() : nullptr;
    }

    void UdpInstance::request_write(const InetAddress &address)
    {
        if (pending_write_set_.insert(address).second) {
            pending_write_addrs_.push_back(address);
        }
        if (endpoint_) {
            endpoint_->request_write_event();
        }
    }
} // namespace yuan::net
