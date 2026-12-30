#include "net/connection/tcp_connection.h"

#include "base/platform.h"
#include "base/sync/spinlock.h"
#include "event/event_loop.h"
#include "logger.h"
#include "net/handler/connection_handler.h"
#include "net/profiling.h"
#include "net/security/ssl_handler.h"
#include "net/socket/socket_ops.h"

#include <algorithm>
#include <cassert>
#include <cerrno>
#include <climits>
#include <utility>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace yuan::net
{
    namespace
    {
        bool is_connect_completed(int fd)
        {
            int so_error = 0;
#ifdef _WIN32
            int len = static_cast<int>(sizeof(so_error));
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&so_error), &len) != 0) {
                return false;
            }
            return so_error == 0 || so_error == WSAEISCONN;
#else
            socklen_t len = static_cast<socklen_t>(sizeof(so_error));
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) != 0) {
                return false;
            }
            return so_error == 0 || so_error == EISCONN;
#endif
        }

        bool is_transient_error(const int err) noexcept
        {
            return platform::IsNativeRetryableError(err);
        }

        int socket_error_code(const int fd) noexcept
        {
            if (fd < 0) {
#ifdef _WIN32
                return WSAENOTSOCK;
#else
                return EBADF;
#endif
            }

            int so_error = 0;
#ifdef _WIN32
            int len = static_cast<int>(sizeof(so_error));
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&so_error), &len) != 0) {
                return platform::GetLastNativeError();
            }
#else
            socklen_t len = static_cast<socklen_t>(sizeof(so_error));
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) != 0) {
                return platform::GetLastNativeError();
            }
#endif
            return so_error;
        }
    } // namespace

    TcpConnection::TcpConnection(std::string ip, int port, int fd)
        : Connection(),
          socket_(ip, port, false, fd)
    {
        init();
        state_ = ConnectionState::connected;
        watched_events_ = IoEvent::read;
    }

    TcpConnection::TcpConnection(Socket socket)
        : Connection(),
          socket_(std::move(socket))
    {
        init();
    }

    void TcpConnection::init()
    {
        if (socket_.valid()) {
            socket_.set_non_blocking(true);
            socket_.set_keep_alive(true);
            socket_.set_no_delay(true);
            local_address_ = socket_.local_address();
        }

        watched_events_ = IoEvent::read | IoEvent::write;
        state_ = ConnectionState::connecting;
        is_closing_ = false;
        input_shutdown_ = false;
        output_shutdown_ = false;
        pending_output_shutdown_ = false;
    }

    TcpConnection::~TcpConnection()
    {
        state_ = ConnectionState::closed;
        watched_events_ = IoEvent::none;
        watch_.reset();

        if (connection_handler_ && !close_notified_) {
            LOG_WARN("tcp connection destroyed without close notification, ip: {}, port: {}, fd: {}",
                     socket_.address().get_ip(),
                     socket_.address().get_port(),
                     socket_.fd());
        }

        connection_handler_.reset();

        if (socket_.valid() || !socket_.address().get_ip().empty()) {
            LOG_INFO("connection closed, ip: {}, port: {}, fd: {}",
                     socket_.address().get_ip(),
                     socket_.address().get_port(),
                     socket_.fd());
        }

        ssl_handler_.reset();
        socket_.close();
    }

    ConnectionState TcpConnection::get_connection_state() const
    {
        return state_;
    }

    bool TcpConnection::is_connected() const
    {
        return state_ == ConnectionState::connected;
    }

    const InetAddress &TcpConnection::get_remote_address() const
    {
        return socket_.address();
    }

    const InetAddress &TcpConnection::get_local_address() const
    {
        return local_address_;
    }

    int TcpConnection::native_fd() const noexcept
    {
        return socket_.fd();
    }

    void TcpConnection::set_watch_events(IoEvent events)
    {
        watched_events_ = events;
        if (watch_) {
            watch_.set_events(events);
        }
    }

    void TcpConnection::enable_watch_event(IoEvent event)
    {
        set_watch_events(watched_events_ | event);
    }

    void TcpConnection::disable_watch_event(IoEvent event)
    {
        const IoEvent next = watched_events_ & ~event;
        if (next != watched_events_) {
            set_watch_events(next);
        }
    }

    void TcpConnection::enable_ssl_handshake_events()
    {
        enable_watch_event(IoEvent::read | IoEvent::write);
    }

    void TcpConnection::set_event_loop(EventLoop *loop)
    {
        if (loop && loop->is_running() && !loop->is_in_loop_thread()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            if (loop_) {
                dispatch_in_owner_loop([self, loop]() { self->set_event_loop(loop); });
            } else {
                loop->run_in_loop_sync([self, loop]() { self->set_event_loop(loop); });
            }
            return;
        }

        if (loop_ == loop) {
            if (watch_) {
                watch_.set_events(watched_events_);
            }
            return;
        }

        if (loop_ && loop_ != loop) {
            LOG_WARN("tcp connection event loop switched, fd: {}", socket_.fd());
            watch_.reset();
        }

        loop_ = loop;
        set_owner_event_loop(loop_);
        if (loop_ && socket_.valid()) {
            cleanup_done_ = false;
            std::weak_ptr<TcpConnection> weak = std::static_pointer_cast<TcpConnection>(shared_from_this());
            watch_ = loop_->watch_fd(socket_.fd(), watched_events_, [weak](IoEvent revents) {
                if (auto self = weak.lock()) {
                    self->on_io_event(revents);
                }
            });
        } else {
            watch_.reset();
        }
    }

    void TcpConnection::on_io_event(IoEvent revents)
    {
        if (has_event(revents, IoEvent::read) && has_event(watched_events_, IoEvent::read)) {
            on_read_event();
        }
        if (has_event(revents, IoEvent::write) && has_event(watched_events_, IoEvent::write)) {
            on_write_event();
        }
    }

    void TcpConnection::write(const ::yuan::buffer::ByteBuffer &buffer)
    {
        if (buffer.empty()) {
            return;
        }

        if (!is_in_owner_loop()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            auto owned = buffer;
            dispatch_in_owner_loop([self, owned = std::move(owned)]() mutable {
                self->write_owned(std::move(owned));
            });
            return;
        }

        if (state_ != ConnectionState::connected || is_closing_ || output_shutdown_) {
            LOG_WARN("write dropped: state={}, output_shutdown={}, fd={}", static_cast<int>(state_), output_shutdown_, socket_.fd());
            return;
        }

        append_output(buffer);
        if (output_limit_exceeded()) {
            do_close();
            return;
        }

        enable_watch_event(IoEvent::write);
    }

    void TcpConnection::write_owned(::yuan::buffer::ByteBuffer buffer)
    {
        if (buffer.empty()) {
            return;
        }

        if (!is_in_owner_loop()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            dispatch_in_owner_loop([self, buffer = std::move(buffer)]() mutable {
                self->write_owned(std::move(buffer));
            });
            return;
        }

        if (state_ != ConnectionState::connected || is_closing_ || output_shutdown_) {
            return;
        }

        bool overflow = false;
        {
            std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
            const auto bytes = buffer.readable_bytes();
            const auto limit = max_output_buffer_size();
            if (limit != 0 && (bytes > limit || output_buffer_.readable_bytes() > limit - bytes)) {
                output_limit_exceeded_.store(true, std::memory_order_release);
                overflow = true;
            } else {
                output_buffer_.push_back(std::make_unique<::yuan::buffer::ByteBuffer>(std::move(buffer)));
            }
        }

        if (overflow) {
            do_close();
            return;
        }

        enable_watch_event(IoEvent::write);
    }

    void TcpConnection::write_and_flush(const ::yuan::buffer::ByteBuffer &buffer)
    {
        if (!buffer.empty() && !is_in_owner_loop()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            auto owned = buffer;
            dispatch_in_owner_loop([self, owned = std::move(owned)]() mutable {
                self->write_owned_and_flush(std::move(owned));
            });
            return;
        }

        if (buffer.empty() || state_ != ConnectionState::connected || is_closing_) {
            if (!buffer.empty()) {
                LOG_WARN("write_and_flush dropped: state={}, fd={}", static_cast<int>(state_), socket_.fd());
            }
            return;
        }

        append_output(buffer);
        if (output_limit_exceeded()) {
            do_close();
            return;
        }

        enable_watch_event(IoEvent::write);
        flush();
    }

    void TcpConnection::write_owned_and_flush(::yuan::buffer::ByteBuffer buffer)
    {
        YUAN_NET_PROFILE_ZONE("core.tcp.write_owned_and_flush");
        if (!buffer.empty() && !is_in_owner_loop()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            dispatch_in_owner_loop([self, buffer = std::move(buffer)]() mutable {
                self->write_owned_and_flush(std::move(buffer));
            });
            return;
        }

        if (buffer.empty() || state_ != ConnectionState::connected || is_closing_) {
            return;
        }

        bool sent_directly = false;
        bool queued = false;
        bool send_failed = false;
        bool overflow = false;
        bool direct_attempted = false;

        if (YUAN_ENABLE_TCP_DIRECT_SEND && !ssl_handler_ && is_in_owner_loop()) {
            bool output_empty = false;
            {
                YUAN_NET_PROFILE_ZONE("core.tcp.direct_reserve_lock");
                std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
                output_empty = output_buffer_.empty() && !direct_output_pending_;
                if (output_empty) {
                    direct_output_pending_ = true;
                    direct_attempted = true;
                }
            }
            if (output_empty) {
                const auto limit = max_output_buffer_size();
                if (limit != 0 && buffer.readable_bytes() > limit) {
                    output_limit_exceeded_.store(true, std::memory_order_release);
                    overflow = true;
                } else {
                    YUAN_NET_PROFILE_ZONE("core.tcp.direct_send");
                    const auto readable = buffer.readable_bytes();
                    int ret = 0;
                    int write_error = 0;
#ifdef _WIN32
                    const auto send_size = static_cast<int>((std::min)(readable, static_cast<std::size_t>(INT_MAX)));
                    ret = ::send(socket_.fd(), buffer.read_ptr(), send_size, 0);
                    write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#elif defined(MSG_NOSIGNAL)
                    ret = ::send(socket_.fd(), buffer.read_ptr(), readable, MSG_NOSIGNAL);
                    write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#else
                    ret = ::send(socket_.fd(), buffer.read_ptr(), readable, 0);
                    write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#endif
                    YUAN_NET_PROFILE_TCP_SEND(true, readable, ret, ret < 0 && is_transient_error(write_error));
                    if (ret > 0) {
                        buffer.consume(static_cast<std::size_t>(ret));
                    } else if (ret < 0 && !is_transient_error(write_error)) {
                        send_failed = true;
                    }
                    sent_directly = buffer.empty();
                }
            }
        }

        if (direct_attempted) {
            YUAN_NET_PROFILE_ZONE("core.tcp.direct_finish_lock");
            std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
            direct_output_pending_ = false;
            if (!sent_directly && !send_failed && !overflow) {
                const auto remaining = buffer.readable_bytes();
                const auto limit = max_output_buffer_size();
                if (limit != 0 && (remaining > limit || output_buffer_.readable_bytes() > limit - remaining)) {
                    output_limit_exceeded_.store(true, std::memory_order_release);
                    overflow = true;
                } else {
                    output_buffer_.push_front(std::make_unique<::yuan::buffer::ByteBuffer>(std::move(buffer)));
                    queued = true;
                }
            }
        }

        if (!sent_directly && !queued && !send_failed && !overflow) {
            YUAN_NET_PROFILE_ZONE("core.tcp.queue_output_lock");
            std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
            const auto bytes = buffer.readable_bytes();
            const auto limit = max_output_buffer_size();
            if (limit != 0 && (bytes > limit || output_buffer_.readable_bytes() > limit - bytes)) {
                output_limit_exceeded_.store(true, std::memory_order_release);
                overflow = true;
            } else {
                output_buffer_.push_back(std::make_unique<::yuan::buffer::ByteBuffer>(std::move(buffer)));
            }
        }

        if (send_failed) {
            notify_error_event();
            do_close();
            return;
        }

        if (overflow) {
            do_close();
            return;
        }

        if (sent_directly) {
            finish_output_drained();
            return;
        }

        enable_watch_event(IoEvent::write);
        flush();
    }

    void TcpConnection::write_raw_and_flush(std::string_view data)
    {
        if (!is_in_owner_loop()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            std::string owned(data);
            dispatch_in_owner_loop([self, owned = std::move(owned)]() mutable {
                self->write_raw_and_flush(owned);
            });
            return;
        }

        if (data.empty() || state_ != ConnectionState::connected || is_closing_ || output_shutdown_) {
            return;
        }

        if (ssl_handler_ || output_buffer_.front()) {
            append_output(data);
            if (output_limit_exceeded()) {
                do_close();
                return;
            }
            flush();
            return;
        }

        int ret = 0;
        int write_error = 0;
#ifdef _WIN32
        ret = ::send(socket_.fd(), data.data(), static_cast<int>(data.size()), 0);
        write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#elif defined(MSG_NOSIGNAL)
        ret = ::send(socket_.fd(), data.data(), data.size(), MSG_NOSIGNAL);
        write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#else
        ret = ::send(socket_.fd(), data.data(), data.size(), 0);
        write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#endif

        if (ret == static_cast<int>(data.size())) {
            finish_output_drained();
            return;
        }

        if (ret > 0) {
            data.remove_prefix(static_cast<std::size_t>(ret));
        } else if (ret < 0) {
            bool transient_write_error = is_transient_error(write_error);
            if (transient_write_error) {
                const int socket_error = socket_error_code(socket_.fd());
                if (socket_error != 0) {
                    write_error = socket_error;
                    transient_write_error = false;
                }
            }

            if (!transient_write_error) {
                notify_error_event();
                do_close();
                return;
            }
        }

        append_output(data);
        if (output_limit_exceeded()) {
            do_close();
            return;
        }

        enable_watch_event(IoEvent::write);
    }

    void TcpConnection::flush()
    {
        if (!is_in_owner_loop()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            dispatch_in_owner_loop([self]() { self->flush(); });
            return;
        }

        YUAN_NET_PROFILE_ZONE("core.tcp.flush");

        if (state_ == ConnectionState::closed || is_closing_) {
            return;
        }

        {
            YUAN_NET_PROFILE_ZONE("core.tcp.flush_lock");
            std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
            if (direct_output_pending_) {
                return;
            }
        }

        assert(state_ == ConnectionState::connected || state_ == ConnectionState::closing);

        if (finish_output_drained()) {
            return;
        }

        auto *front = output_buffer_.front();
        if (!front || front->empty()) {
            return;
        }

        YUAN_NET_PROFILE_TCP_FLUSH(output_buffer_.size(), output_buffer_.readable_bytes());
        LOG_TRACE("flush: fd={}, output_chunks={}, first_chunk_readable={}", socket_.fd(), output_buffer_.size(), front->readable_bytes());

        const std::size_t sz = output_buffer_.size();
        for (std::size_t i = 0; i < sz;) {
            int ret = 0;
            int write_error = 0;
            bool transient_write_error = false;
            front = output_buffer_.front();
            if (!front || front->empty()) {
                break;
            }

            if (ssl_handler_) {
                ret = ssl_handler_->ssl_write(front->read_ptr(), front->readable_bytes());
                write_error = ret < 0 ? platform::GetLastNativeError() : 0;
                transient_write_error = ret < 0 && is_transient_error(write_error);
            } else {
                YUAN_NET_PROFILE_ZONE("core.tcp.flush_send");
#ifdef _WIN32
                ret = ::send(socket_.fd(), front->read_ptr(), static_cast<int>(front->readable_bytes()), 0);
                write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#elif defined(MSG_NOSIGNAL)
                ret = ::send(socket_.fd(), front->read_ptr(), front->readable_bytes(), MSG_NOSIGNAL);
                write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#else
                ret = ::send(socket_.fd(), front->read_ptr(), front->readable_bytes(), 0);
                write_error = ret < 0 ? platform::GetLastNativeError() : 0;
#endif
                YUAN_NET_PROFILE_TCP_SEND(false, front->readable_bytes(), ret, ret < 0 && is_transient_error(write_error));
                transient_write_error = ret < 0 && is_transient_error(write_error);
            }

            if (ret < 0 && transient_write_error && !ssl_handler_) {
                const int socket_error = socket_error_code(socket_.fd());
                if (socket_error != 0) {
                    write_error = socket_error;
                    transient_write_error = false;
                }
            }

            if (ret < 0 && !transient_write_error) {
                LOG_DEBUG("flush send failed: fd={}, ret={}, readable={}, error={}",
                          socket_.fd(), ret, front->readable_bytes(), write_error);
            } else {
                LOG_TRACE("flush send: fd={}, ret={}, readable={}", socket_.fd(), ret, front->readable_bytes());
            }

            if (ret > 0) {
                if (ret >= static_cast<int>(front->readable_bytes())) {
                    output_buffer_.pop_front();
                    ++i;
                } else {
                    output_buffer_.consume_front(static_cast<std::size_t>(ret));
                }
            } else if (ret < 0) {
                if (!transient_write_error) {
                    notify_error_event();
                    do_close();
                    return;
                }
                if ((!ssl_handler_ || true) && platform::ClassifyNativeError(write_error) == platform::NativeError::interrupted) {
                    continue;
                }
                if (ssl_handler_) {
                    update_ssl_handshake_interest(*ssl_handler_);
                } else {
                    enable_watch_event(IoEvent::write);
                }
                break;
            } else {
                break;
            }
        }

        finish_output_drained();
    }

    void TcpConnection::abort()
    {
        do_close();
    }

    bool TcpConnection::shutdown_write()
    {
        if (!is_in_owner_loop()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            dispatch_in_owner_loop([self]() { (void)self->shutdown_write(); });
            return true;
        }

        if (!socket_.valid() || output_shutdown_) {
            return false;
        }

        auto *front = output_buffer_.front();
        if (front && front->readable_bytes() > 0) {
            pending_output_shutdown_ = true;
            enable_watch_event(IoEvent::write);
            return true;
        }

        output_shutdown_ = socket_.shutdown_write();
        pending_output_shutdown_ = false;
        if (output_shutdown_ && input_shutdown_) {
            do_close();
        }
        return output_shutdown_;
    }

    bool TcpConnection::input_shutdown() const
    {
        return input_shutdown_;
    }

    void TcpConnection::close()
    {
        if (!is_in_owner_loop()) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            dispatch_in_owner_loop([self]() { self->close(); });
            return;
        }

        if (state_ == ConnectionState::closed || is_closing_) {
            return;
        }

        const ConnectionState last_state = state_;
        state_ = ConnectionState::closing;
        auto *front = output_buffer_.front();
        if (last_state == ConnectionState::connecting) {
            do_close();
            return;
        }

        if (front && front->readable_bytes() > 0) {
            set_watch_events(IoEvent::write);
            return;
        }
        do_close();
    }

    void TcpConnection::set_connection_handler(std::shared_ptr<ConnectionHandler> handler)
    {
        connection_handler_ = std::move(handler);
    }

    void TcpConnection::on_read_event()
    {
        if (state_ == ConnectionState::connecting) {
            if (!is_connect_completed(socket_.fd())) {
                notify_error_event();
                close();
                return;
            }
            state_ = ConnectionState::connected;
            local_address_ = socket_.local_address();
            notify_connected_event();
        }

        if (ssl_handshaking_) {
            if (!ssl_handler_) {
                ssl_handshaking_ = false;
                if (ssl_handshake_callback_) {
                    auto cb = std::move(ssl_handshake_callback_);
                    ssl_handshake_callback_ = nullptr;
                    cb(false);
                }
                return;
            }

            const int ret = ssl_handler_->ssl_init_action();
            if (ret > 0) {
                ssl_handshaking_ = false;
                if (ssl_handshake_callback_) {
                    auto cb = std::move(ssl_handshake_callback_);
                    ssl_handshake_callback_ = nullptr;
                    cb(true);
                }
            } else if (ssl_handler_->ssl_want_read() || ssl_handler_->ssl_want_write()) {
                update_ssl_handshake_interest(*ssl_handler_);
                return;
            } else {
                ssl_handshaking_ = false;
                if (ssl_handshake_callback_) {
                    auto cb = std::move(ssl_handshake_callback_);
                    ssl_handshake_callback_ = nullptr;
                    cb(false);
                }
                close();
                return;
            }
        }

        bool read_any = false;
        bool close_flag = false;
        int bytes = 0;

        for (;;) {
            if (read_any && input_buffer_.writable_bytes() == 0) {
                if (drain_grow_input_buffer()) {
                    continue;
                }
                break;
            }

            if (input_buffer_.writable_bytes() == 0) {
                if (!grow_input_buffer()) {
                    notify_error_event();
                    close_flag = true;
                    break;
                }
                continue;
            }

            if (ssl_handler_) {
                bytes = ssl_handler_->ssl_read(input_buffer_.write_ptr(), input_buffer_.writable_bytes());
            } else {
#ifndef _WIN32
                bytes = static_cast<int>(::read(socket_.fd(), input_buffer_.write_ptr(), input_buffer_.writable_bytes()));
#else
                bytes = ::recv(socket_.fd(), input_buffer_.write_ptr(), static_cast<int>(input_buffer_.writable_bytes()), 0);
#endif
            }

            if (bytes <= 0) {
                if (bytes == 0) {
                    close_flag = true;
                    break;
                }
                const int err = platform::GetLastNativeError();
                if (!platform::IsNativeRetryableError(err)) {
                    LOG_ERROR("{} error: {}", ssl_handler_ ? "ssl read" : "read", err);
                    notify_error_event();
                    close_flag = true;
                    break;
                }
                if (platform::ClassifyNativeError(err) == platform::NativeError::interrupted) {
                    continue;
                }
                enable_watch_event(IoEvent::read);
                break;
            }

            read_any = true;
            input_buffer_.commit(static_cast<std::size_t>(bytes));
        }

        if (read_any && state_ == ConnectionState::connected) {
            notify_readable_event();
        }

        if (close_flag) {
            if (state_ == ConnectionState::closed || is_closing_) {
                return;
            }

            LOG_INFO("{}connection closed by peer, ip: {}, port: {}",
                     ssl_handler_ ? "ssl " : "",
                     socket_.address().get_ip(),
                     socket_.address().get_port());

            input_shutdown_ = true;
            disable_watch_event(IoEvent::read);
            notify_input_shutdown_event();

            auto *front = output_buffer_.front();
            const bool has_pending_output = front && front->readable_bytes() > 0;
            if (output_shutdown_ || (state_ == ConnectionState::closing && !has_pending_output)) {
                do_close();
            }
        }
    }

    void TcpConnection::on_write_event()
    {
        if (state_ == ConnectionState::connecting) {
            if (!is_connect_completed(socket_.fd())) {
                notify_error_event();
                close();
                return;
            }
            state_ = ConnectionState::connected;
            local_address_ = socket_.local_address();
            notify_connected_event();
        }

        if (ssl_handshaking_) {
            if (!ssl_handler_) {
                ssl_handshaking_ = false;
                if (ssl_handshake_callback_) {
                    auto cb = std::move(ssl_handshake_callback_);
                    ssl_handshake_callback_ = nullptr;
                    cb(false);
                }
                return;
            }

            const int ret = ssl_handler_->ssl_init_action();
            if (ret > 0) {
                ssl_handshaking_ = false;
                if (ssl_handshake_callback_) {
                    auto cb = std::move(ssl_handshake_callback_);
                    ssl_handshake_callback_ = nullptr;
                    cb(true);
                }
            } else if (ssl_handler_->ssl_want_read() || ssl_handler_->ssl_want_write()) {
                update_ssl_handshake_interest(*ssl_handler_);
                return;
            } else {
                ssl_handshaking_ = false;
                if (ssl_handshake_callback_) {
                    auto cb = std::move(ssl_handshake_callback_);
                    ssl_handshake_callback_ = nullptr;
                    cb(false);
                }
                close();
                return;
            }
        }

        if (state_ == ConnectionState::connected || state_ == ConnectionState::closing) {
            flush();
            if (output_readable_bytes() == 0) {
                notify_writable_event();
                if (output_readable_bytes() > 0) {
                    flush();
                }
                if (state_ == ConnectionState::closing && output_readable_bytes() == 0) {
                    do_close();
                }
            }
        }
    }

    void TcpConnection::do_close()
    {
        if (is_closing_) {
            state_ = ConnectionState::closed;
            output_buffer_.clear();
            set_watch_events(IoEvent::none);
            return;
        }

        is_closing_ = true;
        state_ = ConnectionState::closed;
        input_shutdown_ = true;
        output_shutdown_ = true;
        pending_output_shutdown_ = false;
        output_buffer_.clear();
        set_watch_events(IoEvent::none);

        if (!close_notified_) {
            close_notified_ = true;
            notify_closed_event();
        }

        connection_handler_.reset();

        if (loop_ && watch_) {
            auto self = std::static_pointer_cast<TcpConnection>(shared_from_this());
            loop_->queue_in_loop([self]() {
                if (!self->cleanup_done_) {
                    self->watch_.reset();
                    self->cleanup_done_ = true;
                }
                self->socket_.close();
            });
            return;
        }

        watch_.reset();
        cleanup_done_ = true;
        socket_.close();
    }

    bool TcpConnection::finish_output_drained()
    {
        while (auto *front = output_buffer_.front()) {
            if (!front->empty()) {
                break;
            }
            output_buffer_.pop_front();
        }

        if (output_buffer_.size() != 0) {
            return false;
        }

        if (pending_output_shutdown_ && !output_shutdown_) {
            output_shutdown_ = socket_.valid() && socket_.shutdown_write();
            pending_output_shutdown_ = false;
            if (output_shutdown_ && input_shutdown_) {
                do_close();
                return true;
            }
        }

        if (state_ == ConnectionState::closing) {
            do_close();
            return true;
        }

        disable_watch_event(IoEvent::write);
        return true;
    }

    void TcpConnection::update_ssl_handshake_interest(SSLHandler &ssl)
    {
        IoEvent next = watched_events_;
        if (ssl.ssl_want_read()) {
            next |= IoEvent::read;
        }
        if (ssl.ssl_want_write()) {
            next |= IoEvent::write;
        } else {
            next &= ~IoEvent::write;
        }
        set_watch_events(next);
    }

    void TcpConnection::set_ssl_handler(std::shared_ptr<SSLHandler> sslHandler)
    {
        ssl_handler_ = std::move(sslHandler);
    }
} // namespace yuan::net
