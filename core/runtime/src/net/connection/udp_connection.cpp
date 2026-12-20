#include "net/connection/udp_connection.h"

#include "base/platform.h"
#include "logger.h"
#include "net/acceptor/udp/adapter.h"
#include "net/acceptor/udp/udp_instance.h"
#include "net/handler/connection_handler.h"
#include "timer/timer_manager.h"

#include <utility>

namespace yuan::net
{
    UdpConnection::UdpConnection(const InetAddress &addr)
        : Connection(),
          remote_address_(addr)
    {
        set_max_packet_size(UDP_DATA_LIMIT);
    }

    UdpConnection::UdpConnection(const InetAddress &addr, std::unique_ptr<UdpAdapter> adapter)
        : UdpConnection(addr)
    {
        adapter_ = std::move(adapter);
    }

    UdpConnection::~UdpConnection()
    {
        closed_ = true;
        active_ = false;
        state_ = ConnectionState::closed;
        alive_timer_.cancel();
        alive_timer_.reset();

        if (adapter_) {
            adapter_->on_release();
            adapter_.reset();
        }

        if (instance_ && !cleanup_done_ && !instance_->is_closing()) {
            instance_->remove_connection(remote_address_);
            instance_ = nullptr;
        }

        if (connection_handler_ && !close_notified_) {
            LOG_WARN("udp connection destroyed without close notification, ip: {}, port: {}",
                     remote_address_.get_ip(), remote_address_.get_port());
        }
        connection_handler_.reset();
    }

    ConnectionState UdpConnection::get_connection_state() const
    {
        return state_;
    }

    bool UdpConnection::is_connected() const
    {
        return state_ == ConnectionState::connected;
    }

    const InetAddress &UdpConnection::get_remote_address() const
    {
        return remote_address_;
    }

    const InetAddress &UdpConnection::get_local_address() const
    {
        return local_address_;
    }

    void UdpConnection::mark_active() noexcept
    {
        active_ = true;
        idle_checks_ = 0;
    }

    void UdpConnection::write(const ::yuan::buffer::ByteBuffer &buffer)
    {
        if (buffer.empty() || closed_) {
            return;
        }

        if (adapter_) {
            if (!encode_with_adapter(buffer)) {
                notify_error_event();
                abort();
                return;
            }
        } else {
            (void)enqueue_datagram(buffer.copy_readable());
        }

        mark_active();
    }

    void UdpConnection::write_owned(::yuan::buffer::ByteBuffer buffer)
    {
        if (buffer.empty() || closed_) {
            return;
        }

        if (adapter_) {
            if (!encode_with_adapter(buffer)) {
                notify_error_event();
                abort();
                return;
            }
        } else {
            (void)enqueue_datagram(std::move(buffer));
        }

        mark_active();
    }

    void UdpConnection::write_and_flush(const ::yuan::buffer::ByteBuffer &buffer)
    {
        if (buffer.empty() || closed_) {
            return;
        }
        write(buffer);
        flush();
    }

    void UdpConnection::write_owned_and_flush(::yuan::buffer::ByteBuffer buffer)
    {
        if (buffer.empty() || closed_) {
            return;
        }
        write_owned(std::move(buffer));
        flush();
    }

    void UdpConnection::flush()
    {
        if (!instance_) {
            account_send_error();
            abort();
            return;
        }

        if (adapter_) {
            drain_adapter_pending();
            if (is_closing_) {
                return;
            }
            // Move any packets produced via Connection::append_output (e.g. KcpAdapter::on_send)
            // into the datagram send queue so they are sent with proper accounting.
            while (auto *front = output_buffer_.front()) {
                if (!front->empty()) {
                    (void)enqueue_datagram(front->copy_readable());
                }
                output_buffer_.pop_front();
            }
        }

        while (!send_queue_.empty()) {
            auto &front = send_queue_.front();
            if (front.empty()) {
                send_queue_.pop_front();
                continue;
            }

            const int sent = instance_->send_to_peer(remote_address_, front);
            if (sent > 0) {
                const auto datagram_bytes = front.readable_bytes();
                account_send(static_cast<std::size_t>(sent));
                pending_output_bytes_ = pending_output_bytes_ >= datagram_bytes ? pending_output_bytes_ - datagram_bytes : 0;
                send_queue_.pop_front();
                mark_active();
            } else if (sent < 0) {
                const int err = platform::GetLastNativeError();
                if (!platform::IsNativeRetryableError(err)) {
                    account_send_error();
                    abort();
                    return;
                }
                instance_->request_write(remote_address_);
                return;
            } else {
                instance_->request_write(remote_address_);
                return;
            }
        }

        if (send_queue_.empty() && closed_ && !is_closing_) {
            is_closing_ = true;
            do_close();
        }
    }

    void UdpConnection::abort()
    {
        if (is_closing_ || state_ == ConnectionState::closed) {
            return;
        }
        is_closing_ = true;
        closed_ = true;
        state_ = ConnectionState::closed;
        send_queue_.clear();
        adapter_pending_queue_.clear();
        output_buffer_.clear();
        pending_output_bytes_ = 0;
        do_close();
    }

    void UdpConnection::close()
    {
        if (is_closing_ || state_ == ConnectionState::closed) {
            return;
        }
        state_ = ConnectionState::closing;
        closed_ = true;
        if (adapter_) {
            drain_adapter_pending();
        }
        if (!send_queue_.empty()) {
            flush();
            return;
        }
        is_closing_ = true;
        do_close();
    }

    void UdpConnection::set_connection_handler(std::shared_ptr<ConnectionHandler> handler)
    {
        connection_handler_ = std::move(handler);
    }

    void UdpConnection::deliver_datagram(::yuan::buffer::ByteBuffer packet)
    {
        if (state_ != ConnectionState::connected || !instance_) {
            LOG_WARN("udp datagram ignored for invalid state, state: {}, has_instance: {}, ip: {}, port: {}",
                     static_cast<int>(state_), instance_ != nullptr,
                     remote_address_.get_ip(), remote_address_.get_port());
            abort();
            return;
        }

        if (adapter_) {
            if (adapter_->on_recv(packet) <= 0) {
                notify_error_event();
                abort();
                return;
            }
        }

        replace_input_buffer(std::move(packet));
        mark_active();
        notify_readable_event();
    }

    void UdpConnection::on_endpoint_writable()
    {
        if (adapter_) {
            drain_adapter_pending();
        }
        if (!send_queue_.empty()) {
            flush();
        }
        if (send_queue_.empty() && !is_closing_) {
            notify_writable_event();
        }
    }

    void UdpConnection::do_close()
    {
        if (cleanup_done_) {
            return;
        }
        cleanup_done_ = true;
        is_closing_ = true;
        alive_timer_.cancel();
        alive_timer_.reset();

        auto self = shared_from_this();
        if (!close_notified_) {
            close_notified_ = true;
            notify_closed_event();
        }
        connection_handler_.reset();
        if (instance_ && !instance_->is_closing()) {
            instance_->remove_connection(remote_address_);
        }
    }

    void UdpConnection::attach_instance(UdpInstance *instance)
    {
        instance_ = instance;
    }

    void UdpConnection::set_state(ConnectionState state)
    {
        if (state_ == state) {
            return;
        }

        state_ = state;
        if (state_ == ConnectionState::connected) {
            notify_connected_event();
            if (instance_ && instance_->get_timer_manager() && instance_->options().idle_check_interval_ms != 0) {
                std::weak_ptr<UdpConnection> weak = std::static_pointer_cast<UdpConnection>(shared_from_this());
                alive_timer_ = instance_->get_timer_manager()->every(
                    instance_->options().idle_check_interval_ms,
                    instance_->options().idle_check_interval_ms,
                    [weak]() {
                        if (auto self = weak.lock()) {
                            self->on_idle_check();
                        }
                    });
            }
        }
    }

    void UdpConnection::on_idle_check()
    {
        if (is_closing_ || state_ == ConnectionState::closed) {
            return;
        }

        if (active_) {
            active_ = false;
            idle_checks_ = 0;
            return;
        }

        if (send_queue_.empty()) {
            ++idle_checks_;
        }

        const auto timeout_checks = instance_ ? instance_->options().idle_timeout_checks : 2;
        if (timeout_checks != 0 && idle_checks_ >= timeout_checks) {
            close();
        }
    }

    void UdpConnection::set_ssl_handler(std::shared_ptr<SSLHandler> sslHandler)
    {
        (void)sslHandler;
        LOG_WARN("ssl handler is not supported by udp connection, ip: {}, port: {}",
                 remote_address_.get_ip(), remote_address_.get_port());
    }

    bool UdpConnection::encode_with_adapter(const ::yuan::buffer::ByteBuffer &buffer)
    {
        const int ret = adapter_->on_write(buffer);
        if (ret < 0) {
            return false;
        }

        if (ret < static_cast<int>(buffer.readable_bytes())) {
            auto remaining = buffer.copy_readable();
            remaining.consume(static_cast<std::size_t>(ret));
            const auto bytes = remaining.readable_bytes();
            if (!can_enqueue(bytes)) {
                account_drop(bytes);
                output_over_limit_ = true;
                return false;
            }
            pending_output_bytes_ += bytes;
            adapter_pending_queue_.push_back(std::move(remaining));
        }
        return true;
    }

    std::size_t UdpConnection::pending_output_datagrams() const noexcept
    {
        return send_queue_.size() + adapter_pending_queue_.size();
    }

    bool UdpConnection::enqueue_datagram(::yuan::buffer::ByteBuffer buffer)
    {
        if (buffer.empty()) {
            return true;
        }
        const auto bytes = buffer.readable_bytes();
        if (!can_enqueue(bytes)) {
            output_over_limit_ = true;
            account_drop(bytes);
            return false;
        }
        pending_output_bytes_ += bytes;
        send_queue_.push_back(std::move(buffer));
        return true;
    }

    bool UdpConnection::can_enqueue(std::size_t bytes) const noexcept
    {
        if (!instance_) {
            return true;
        }
        const auto &options = instance_->options();
        if (options.max_pending_output_bytes != 0 && pending_output_bytes_ + bytes > options.max_pending_output_bytes) {
            return false;
        }
        if (options.max_pending_output_datagrams != 0 && pending_output_datagrams() + 1 > options.max_pending_output_datagrams) {
            return false;
        }
        return true;
    }

    void UdpConnection::account_drop(std::size_t bytes)
    {
        if (instance_) {
            instance_->account_drop(bytes);
        }
    }

    void UdpConnection::account_send(std::size_t bytes)
    {
        if (instance_) {
            instance_->account_send(bytes);
        }
    }

    void UdpConnection::account_send_error()
    {
        if (instance_) {
            instance_->account_send_error();
        }
    }

    void UdpConnection::drain_adapter_pending()
    {
        const std::size_t count = adapter_pending_queue_.size();
        for (std::size_t i = 0; i < count && !adapter_pending_queue_.empty(); ++i) {
            auto front = std::move(adapter_pending_queue_.front());
            adapter_pending_queue_.pop_front();
            const auto bytes = front.readable_bytes();
            pending_output_bytes_ = pending_output_bytes_ >= bytes ? pending_output_bytes_ - bytes : 0;

            if (!encode_with_adapter(front)) {
                notify_error_event();
                abort();
                return;
            }
        }
    }
} // namespace yuan::net
