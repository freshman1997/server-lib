#ifndef __YUAN_COROUTINE_IO_AWAITABLE_H__
#define __YUAN_COROUTINE_IO_AWAITABLE_H__

#include <array>
#include <atomic>
#include <coroutine>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include "coroutine/io_result.h"
#include "coroutine/runtime_view.h"
#include "net/acceptor/datagram_endpoint.h"
#include "net/acceptor/stream_acceptor.h"
#include "net/connection/connection.h"
#include "net/connection/connection_factory.h"
#include "net/socket/inet_address.h"
#include "net/socket/socket.h"

namespace yuan::coroutine
{
    namespace detail
    {
        inline void post_or_resume(net::EventLoop *loop, std::coroutine_handle<> handle, bool allow_inline = false) noexcept
        {
            if (!loop || !handle) {
                return;
            }
            if (allow_inline && loop->is_in_loop_thread()) {
                handle.resume();
            } else {
                loop->post_coroutine(handle);
            }
        }

        struct AsyncOpState : std::enable_shared_from_this<AsyncOpState>
        {
            RuntimeView runtime{};
            net::ConnectionPtr connection{};
            std::coroutine_handle<> handle{};
            timer::TimerHandle timer{};
            std::array<uint64_t, 4> waiter_ids{};
            std::size_t waiter_count = 0;
            std::atomic_bool completed{false};
            std::atomic_bool cleaned{false};
            std::atomic_bool suspending{false};
            IoStatus status = IoStatus::success;
            bool timed_out = false;
            bool allow_inline_resume = false;
            bool complete_with_buffered_data_on_terminal = true;

            void cleanup() noexcept
            {
                if (cleaned.exchange(true, std::memory_order_acq_rel)) {
                    return;
                }
                if (waiter_count > 0) {
                    if (auto *conn = connection.get()) {
                        conn->remove_event_waiters(waiter_ids.data(), waiter_count);
                    }
                    waiter_count = 0;
                }
                timer.cancel();
                timer.reset();
            }

            void cancel() noexcept
            {
                completed.store(true, std::memory_order_release);
                cleanup();
            }

            void complete(IoStatus result_status, bool is_timeout = false) noexcept
            {
                if (completed.exchange(true, std::memory_order_acq_rel)) {
                    return;
                }
                status = result_status;
                timed_out = is_timeout;
                cleanup();
                if (!suspending.load(std::memory_order_acquire) && handle) {
                    post_or_resume(runtime.event_loop() ? &*runtime.event_loop() : nullptr, handle, allow_inline_resume);
                }
            }

            void arm_timeout(uint32_t timeout_ms)
            {
                if (timeout_ms == 0 || !runtime.timer_manager()) {
                    return;
                }
                auto weak = weak_from_this();
                timer = runtime.timer_manager()->after(timeout_ms, [weak = std::move(weak)]() {
                    if (auto self = weak.lock()) {
                        self->complete(IoStatus::timed_out, true);
                    }
                });
            }
        };
    } // namespace detail

    class AsyncReadAwaiter
    {
    public:
        AsyncReadAwaiter(RuntimeView runtime,
                         std::shared_ptr<net::Connection> connection,
                         uint32_t timeout_ms = 0,
                         bool complete_with_buffered_data_on_terminal_event = true) noexcept
            : runtime_(runtime),
              connection_(std::move(connection)),
              timeout_ms_(timeout_ms),
              complete_with_buffered_data_on_terminal_(complete_with_buffered_data_on_terminal_event)
        {
        }

        ~AsyncReadAwaiter()
        {
            if (state_) {
                state_->cancel();
            }
        }

        AsyncReadAwaiter(const AsyncReadAwaiter &) = delete;
        AsyncReadAwaiter &operator=(const AsyncReadAwaiter &) = delete;
        AsyncReadAwaiter(AsyncReadAwaiter &&) noexcept = default;
        AsyncReadAwaiter &operator=(AsyncReadAwaiter &&) noexcept = default;

        bool await_ready() const noexcept
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                return true;
            }
            if (conn->get_connection_state() == net::ConnectionState::closed) {
                return true;
            }
            return conn->input_readable_bytes() > 0 || conn->input_shutdown();
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                result_.status = IoStatus::invalid_state;
                return false;
            }
            if (conn->get_connection_state() == net::ConnectionState::closed) {
                result_.status = IoStatus::connection_closed;
                return false;
            }
            if (conn->input_readable_bytes() > 0) {
                return false;
            }
            if (conn->input_shutdown()) {
                result_.status = IoStatus::connection_closed;
                return false;
            }
            if (conn->has_event_waiter(net::ConnectionEvent::readable)) {
                result_.status = IoStatus::invalid_state;
                return false;
            }

            state_ = std::make_shared<detail::AsyncOpState>();
            state_->runtime = runtime_;
            state_->connection = connection_;
            state_->handle = handle;
            state_->complete_with_buffered_data_on_terminal = complete_with_buffered_data_on_terminal_;

            auto weak = std::weak_ptr<detail::AsyncOpState>(state_);
            auto on_terminal = [weak](net::Connection &c) {
                auto st = weak.lock();
                if (!st) {
                    return;
                }
                if (st->complete_with_buffered_data_on_terminal && c.input_readable_bytes() > 0) {
                    st->complete(IoStatus::success);
                } else {
                    st->complete(IoStatus::connection_closed);
                }
            };

            net::Connection::EventWaiterRegistration regs[] = {
                { net::ConnectionEvent::readable, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::success);
                    }
                } },
                { net::ConnectionEvent::error, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_error);
                    }
                } },
                { net::ConnectionEvent::closed, on_terminal },
                { net::ConnectionEvent::input_shutdown, std::move(on_terminal) },
            };
            state_->waiter_count = conn->add_event_waiters(regs, 4, state_->waiter_ids.data(), state_->waiter_ids.size());

            if (conn->input_readable_bytes() > 0) {
                result_.status = IoStatus::success;
                state_->cancel();
                state_.reset();
                return false;
            }
            if (conn->input_shutdown() || conn->get_connection_state() != net::ConnectionState::connected) {
                result_.status = IoStatus::connection_closed;
                state_->cancel();
                state_.reset();
                return false;
            }

            state_->arm_timeout(timeout_ms_);
            return true;
        }

        ReadResult await_resume() noexcept
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                if (state_) {
                    state_->cancel();
                }
                return ReadResult::with_status(IoStatus::invalid_state);
            }

            if (state_) {
                result_.status = state_->status;
                state_->cancel();
            }

            if (result_.status == IoStatus::success) {
                result_.data = conn->take_and_clear_input_byte_buffer();
                const bool empty_read = result_.data.readable_bytes() == 0;
                if (empty_read && (conn->input_shutdown() || conn->get_connection_state() == net::ConnectionState::closed)) {
                    result_.status = IoStatus::connection_closed;
                }
            }
            return result_;
        }

    private:
        RuntimeView runtime_{};
        net::ConnectionPtr connection_{};
        uint32_t timeout_ms_ = 0;
        bool complete_with_buffered_data_on_terminal_ = true;
        std::shared_ptr<detail::AsyncOpState> state_{};
        ReadResult result_{};
    };

    class AsyncWriteAwaiter
    {
    public:
        AsyncWriteAwaiter(RuntimeView runtime,
                          std::shared_ptr<net::Connection> connection,
                          ::yuan::buffer::ByteBuffer buffer,
                          uint32_t timeout_ms = 0) noexcept
            : runtime_(runtime),
              connection_(std::move(connection)),
              buffer_(std::move(buffer)),
              timeout_ms_(timeout_ms)
        {
        }

        ~AsyncWriteAwaiter()
        {
            if (state_) {
                state_->cancel();
            }
        }

        AsyncWriteAwaiter(const AsyncWriteAwaiter &) = delete;
        AsyncWriteAwaiter &operator=(const AsyncWriteAwaiter &) = delete;
        AsyncWriteAwaiter(AsyncWriteAwaiter &&) noexcept = default;
        AsyncWriteAwaiter &operator=(AsyncWriteAwaiter &&) noexcept = default;

        bool await_ready() const noexcept
        {
            return !connection_ || !runtime_.event_loop();
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                result_.status = IoStatus::invalid_state;
                return false;
            }
            if (conn->get_connection_state() == net::ConnectionState::closed) {
                result_.status = IoStatus::connection_closed;
                return false;
            }

            state_ = std::make_shared<detail::AsyncOpState>();
            state_->runtime = runtime_;
            state_->connection = connection_;
            state_->handle = handle;
            state_->allow_inline_resume = true;
            state_->suspending.store(true, std::memory_order_release);

            auto weak = std::weak_ptr<detail::AsyncOpState>(state_);
            net::Connection::EventWaiterRegistration regs[] = {
                { net::ConnectionEvent::writable, [weak](net::Connection &c) {
                    if (auto st = weak.lock(); st && c.output_readable_bytes() == 0) {
                        st->complete(IoStatus::success);
                    }
                } },
                { net::ConnectionEvent::error, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_error);
                    }
                } },
                { net::ConnectionEvent::closed, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_closed);
                    }
                } },
            };
            state_->waiter_count = conn->add_event_waiters(regs, 3, state_->waiter_ids.data(), state_->waiter_ids.size());
            conn->write_and_flush(buffer_);
            state_->suspending.store(false, std::memory_order_release);

            if (state_->completed.load(std::memory_order_acquire)) {
                result_.status = state_->status;
                state_->cancel();
                state_.reset();
                return false;
            }
            if (conn->output_readable_bytes() == 0) {
                result_.status = IoStatus::success;
                state_->cancel();
                state_.reset();
                return false;
            }

            state_->arm_timeout(timeout_ms_);
            return true;
        }

        WriteResult await_resume() noexcept
        {
            if (state_) {
                result_.status = state_->status;
                state_->cancel();
            }
            return result_;
        }

    private:
        RuntimeView runtime_{};
        net::ConnectionPtr connection_{};
        ::yuan::buffer::ByteBuffer buffer_{};
        uint32_t timeout_ms_ = 0;
        std::shared_ptr<detail::AsyncOpState> state_{};
        WriteResult result_{};
    };

    class AsyncFlushAwaiter
    {
    public:
        AsyncFlushAwaiter(RuntimeView runtime,
                          std::shared_ptr<net::Connection> connection,
                          uint32_t timeout_ms = 0) noexcept
            : runtime_(runtime),
              connection_(std::move(connection)),
              timeout_ms_(timeout_ms)
        {
        }

        ~AsyncFlushAwaiter()
        {
            if (state_) {
                state_->cancel();
            }
        }

        AsyncFlushAwaiter(const AsyncFlushAwaiter &) = delete;
        AsyncFlushAwaiter &operator=(const AsyncFlushAwaiter &) = delete;
        AsyncFlushAwaiter(AsyncFlushAwaiter &&) noexcept = default;
        AsyncFlushAwaiter &operator=(AsyncFlushAwaiter &&) noexcept = default;

        bool await_ready() const noexcept
        {
            return !connection_ || !runtime_.event_loop();
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                result_.status = IoStatus::invalid_state;
                return false;
            }
            if (conn->get_connection_state() == net::ConnectionState::closed) {
                result_.status = IoStatus::connection_closed;
                return false;
            }

            state_ = std::make_shared<detail::AsyncOpState>();
            state_->runtime = runtime_;
            state_->connection = connection_;
            state_->handle = handle;
            state_->allow_inline_resume = true;
            state_->suspending.store(true, std::memory_order_release);

            auto weak = std::weak_ptr<detail::AsyncOpState>(state_);
            net::Connection::EventWaiterRegistration regs[] = {
                { net::ConnectionEvent::writable, [weak](net::Connection &c) {
                    if (auto st = weak.lock(); st && c.output_readable_bytes() == 0) {
                        st->complete(IoStatus::success);
                    }
                } },
                { net::ConnectionEvent::error, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_error);
                    }
                } },
                { net::ConnectionEvent::closed, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_closed);
                    }
                } },
            };
            state_->waiter_count = conn->add_event_waiters(regs, 3, state_->waiter_ids.data(), state_->waiter_ids.size());
            conn->flush();
            state_->suspending.store(false, std::memory_order_release);

            if (state_->completed.load(std::memory_order_acquire)) {
                result_.status = state_->status;
                state_->cancel();
                state_.reset();
                return false;
            }
            if (conn->output_readable_bytes() == 0) {
                result_.status = IoStatus::success;
                state_->cancel();
                state_.reset();
                return false;
            }

            state_->arm_timeout(timeout_ms_);
            return true;
        }

        WriteResult await_resume() noexcept
        {
            if (state_) {
                result_.status = state_->status;
                state_->cancel();
            }
            return result_;
        }

    private:
        RuntimeView runtime_{};
        net::ConnectionPtr connection_{};
        uint32_t timeout_ms_ = 0;
        std::shared_ptr<detail::AsyncOpState> state_{};
        WriteResult result_{};
    };

    class AsyncCloseAwaiter
    {
    public:
        AsyncCloseAwaiter(RuntimeView runtime, std::shared_ptr<net::Connection> connection) noexcept
            : runtime_(runtime),
              connection_(std::move(connection))
        {
        }

        ~AsyncCloseAwaiter()
        {
            if (state_) {
                state_->cancel();
            }
        }

        AsyncCloseAwaiter(const AsyncCloseAwaiter &) = delete;
        AsyncCloseAwaiter &operator=(const AsyncCloseAwaiter &) = delete;
        AsyncCloseAwaiter(AsyncCloseAwaiter &&) noexcept = default;
        AsyncCloseAwaiter &operator=(AsyncCloseAwaiter &&) noexcept = default;

        bool await_ready() const noexcept
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                return true;
            }
            return conn->get_connection_state() == net::ConnectionState::closed;
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                result_ = IoStatus::invalid_state;
                return false;
            }

            state_ = std::make_shared<detail::AsyncOpState>();
            state_->runtime = runtime_;
            state_->connection = connection_;
            state_->handle = handle;
            state_->allow_inline_resume = true;
            state_->suspending.store(true, std::memory_order_release);

            auto weak = std::weak_ptr<detail::AsyncOpState>(state_);
            net::Connection::EventWaiterRegistration regs[] = {
                { net::ConnectionEvent::closed, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::success);
                    }
                } },
                { net::ConnectionEvent::error, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_error);
                    }
                } },
                { net::ConnectionEvent::input_shutdown, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_closed);
                    }
                } },
            };
            state_->waiter_count = conn->add_event_waiters(regs, 3, state_->waiter_ids.data(), state_->waiter_ids.size());
            conn->close();
            state_->suspending.store(false, std::memory_order_release);

            if (state_->completed.load(std::memory_order_acquire)) {
                result_ = state_->status;
                state_->cancel();
                state_.reset();
                return false;
            }
            if (conn->get_connection_state() == net::ConnectionState::closed) {
                result_ = IoStatus::success;
                state_->cancel();
                state_.reset();
                return false;
            }
            return true;
        }

        IoStatus await_resume() noexcept
        {
            if (state_) {
                result_ = state_->status;
                state_->cancel();
            }
            return result_;
        }

    private:
        RuntimeView runtime_{};
        net::ConnectionPtr connection_{};
        std::shared_ptr<detail::AsyncOpState> state_{};
        IoStatus result_ = IoStatus::success;
    };

    class AsyncSslHandshakeAwaiter
    {
    public:
        AsyncSslHandshakeAwaiter(RuntimeView runtime,
                                 std::shared_ptr<net::Connection> connection,
                                 uint32_t timeout_ms = 0) noexcept
            : runtime_(runtime),
              connection_(std::move(connection)),
              timeout_ms_(timeout_ms)
        {
        }

        ~AsyncSslHandshakeAwaiter()
        {
            cleanup();
        }

        AsyncSslHandshakeAwaiter(const AsyncSslHandshakeAwaiter &) = delete;
        AsyncSslHandshakeAwaiter &operator=(const AsyncSslHandshakeAwaiter &) = delete;
        AsyncSslHandshakeAwaiter(AsyncSslHandshakeAwaiter &&) noexcept = default;
        AsyncSslHandshakeAwaiter &operator=(AsyncSslHandshakeAwaiter &&) noexcept = default;

        bool await_ready() const noexcept
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop() || !conn->get_ssl_handler()) {
                result_ = SslHandshakeResult::invalid_state;
                return true;
            }
            return false;
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                result_ = SslHandshakeResult::invalid_state;
                return false;
            }
            auto ssl = conn->get_ssl_handler();
            if (!ssl) {
                result_ = SslHandshakeResult::invalid_state;
                return false;
            }

            if (!conn->is_ssl_handshaking()) {
                const int ret = ssl->ssl_init_action();
                if (ret > 0) {
                    result_ = SslHandshakeResult::success;
                    return false;
                }
                if (!ssl->ssl_want_read() && !ssl->ssl_want_write()) {
                    result_ = SslHandshakeResult::failed;
                    return false;
                }
                conn->set_ssl_handshaking(true);
            }

            state_ = std::make_shared<detail::AsyncOpState>();
            state_->runtime = runtime_;
            state_->connection = connection_;
            state_->handle = handle;
            state_->allow_inline_resume = true;

            auto weak = std::weak_ptr<detail::AsyncOpState>(state_);
            conn->set_ssl_handshake_callback([weak](bool success) {
                if (auto st = weak.lock()) {
                    st->complete(success ? IoStatus::success : IoStatus::connection_error);
                }
            });
            state_->arm_timeout(timeout_ms_);
            return true;
        }

        SslHandshakeResult await_resume() noexcept
        {
            if (state_) {
                if (state_->status == IoStatus::success) {
                    result_ = SslHandshakeResult::success;
                } else if (state_->status == IoStatus::timed_out) {
                    result_ = SslHandshakeResult::timed_out;
                } else {
                    result_ = SslHandshakeResult::failed;
                }
            }
            cleanup();
            return result_;
        }

    private:
        void cleanup() noexcept
        {
            if (state_) {
                state_->cancel();
            }
            if (auto *conn = connection_.get()) {
                conn->set_ssl_handshake_callback(nullptr);
                conn->set_ssl_handshaking(false);
            }
        }

        RuntimeView runtime_{};
        net::ConnectionPtr connection_{};
        uint32_t timeout_ms_ = 0;
        std::shared_ptr<detail::AsyncOpState> state_{};
        mutable SslHandshakeResult result_ = SslHandshakeResult::failed;
    };

    inline DatagramSendResult async_send_to(
        net::DatagramEndpoint *endpoint,
        const net::InetAddress &addr,
        const ::yuan::buffer::ByteBuffer &buffer) noexcept
    {
        if (!endpoint) {
            return { 0, IoStatus::invalid_state };
        }
        const int sent = endpoint->send_datagram(addr, buffer);
        if (sent < 0) {
            return { 0, IoStatus::connection_error };
        }
        return { sent, IoStatus::success };
    }

    class AsyncReceiveFromAwaiter
    {
    public:
        AsyncReceiveFromAwaiter(RuntimeView runtime,
                                std::shared_ptr<net::Connection> connection,
                                uint32_t timeout_ms = 0) noexcept
            : runtime_(runtime),
              connection_(std::move(connection)),
              timeout_ms_(timeout_ms)
        {
        }

        ~AsyncReceiveFromAwaiter()
        {
            if (state_) {
                state_->cancel();
            }
        }

        AsyncReceiveFromAwaiter(const AsyncReceiveFromAwaiter &) = delete;
        AsyncReceiveFromAwaiter &operator=(const AsyncReceiveFromAwaiter &) = delete;
        AsyncReceiveFromAwaiter(AsyncReceiveFromAwaiter &&) noexcept = default;
        AsyncReceiveFromAwaiter &operator=(AsyncReceiveFromAwaiter &&) noexcept = default;

        bool await_ready() const noexcept
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                return true;
            }
            return conn->input_readable_bytes() > 0;
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            auto *conn = connection_.get();
            if (!conn || !runtime_.event_loop()) {
                result_.status = IoStatus::invalid_state;
                return false;
            }
            if (conn->input_readable_bytes() > 0) {
                return false;
            }

            state_ = std::make_shared<detail::AsyncOpState>();
            state_->runtime = runtime_;
            state_->connection = connection_;
            state_->handle = handle;

            auto weak = std::weak_ptr<detail::AsyncOpState>(state_);
            net::Connection::EventWaiterRegistration regs[] = {
                { net::ConnectionEvent::readable, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::success);
                    }
                } },
                { net::ConnectionEvent::error, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_error);
                    }
                } },
                { net::ConnectionEvent::closed, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_closed);
                    }
                } },
            };
            state_->waiter_count = conn->add_event_waiters(regs, 3, state_->waiter_ids.data(), state_->waiter_ids.size());
            state_->arm_timeout(timeout_ms_);
            return true;
        }

        ReadResult await_resume() noexcept
        {
            if (state_) {
                result_.status = state_->status;
                state_->cancel();
            }
            auto *conn = connection_.get();
            if (result_.status == IoStatus::success && conn) {
                result_.data = conn->take_input_byte_buffer();
            }
            return result_;
        }

    private:
        RuntimeView runtime_{};
        net::ConnectionPtr connection_{};
        uint32_t timeout_ms_ = 0;
        std::shared_ptr<detail::AsyncOpState> state_{};
        ReadResult result_{};
    };

    class ConnectAwaitable
    {
    public:
        ConnectAwaitable(RuntimeView runtime,
                         std::string host,
                         uint16_t port,
                         uint32_t timeout_ms = 0) noexcept
            : runtime_(runtime),
              host_(std::move(host)),
              port_(port),
              timeout_ms_(timeout_ms)
        {
        }

        ~ConnectAwaitable()
        {
            if (state_) {
                state_->cancel();
            }
        }

        ConnectAwaitable(const ConnectAwaitable &) = delete;
        ConnectAwaitable &operator=(const ConnectAwaitable &) = delete;
        ConnectAwaitable(ConnectAwaitable &&) noexcept = default;
        ConnectAwaitable &operator=(ConnectAwaitable &&) noexcept = default;

        bool await_ready() const noexcept
        {
            return false;
        }

        bool await_suspend(std::coroutine_handle<> handle)
        {
            net::InetAddress addr{ host_.c_str(), port_ };
            if (addr.get_ip().empty()) {
                result_.result = ConnectResult::invalid_address;
                return false;
            }

            net::Socket sock(addr.get_ip(), port_);
            if (!sock.valid()) {
                result_.result = ConnectResult::socket_error;
                return false;
            }

            sock.set_non_blocking(true);
            if (!sock.connect()) {
                result_.result = ConnectResult::connect_failed;
                return false;
            }

            conn_ = net::create_stream_connection(std::move(sock));
            if (!conn_) {
                result_.result = ConnectResult::socket_error;
                return false;
            }

            state_ = std::make_shared<detail::AsyncOpState>();
            state_->runtime = runtime_;
            state_->connection = conn_;
            state_->handle = handle;

            auto weak = std::weak_ptr<detail::AsyncOpState>(state_);
            net::Connection::EventWaiterRegistration regs[] = {
                { net::ConnectionEvent::connected, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::success);
                    }
                } },
                { net::ConnectionEvent::error, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_error);
                    }
                } },
                { net::ConnectionEvent::closed, [weak](net::Connection &) {
                    if (auto st = weak.lock()) {
                        st->complete(IoStatus::connection_closed);
                    }
                } },
            };
            state_->waiter_count = conn_->add_event_waiters(regs, 3, state_->waiter_ids.data(), state_->waiter_ids.size());
            auto loop = runtime_.event_loop();
            conn_->set_event_loop(loop ? &*loop : nullptr);
            if (loop) {
                loop->on_new_connection(conn_);
            }
            state_->arm_timeout(timeout_ms_);
            return true;
        }

        ConnectAwaitableResult await_resume() noexcept
        {
            if (state_) {
                const auto status = state_->status;
                state_->cancel();
                if (status == IoStatus::success) {
                    result_.result = ConnectResult::success;
                    result_.connection = std::move(conn_);
                    return result_;
                }
                if (status == IoStatus::timed_out) {
                    result_.result = ConnectResult::timed_out;
                } else {
                    result_.result = ConnectResult::connection_error;
                }
            }
            if (conn_) {
                conn_->abort();
                conn_.reset();
            }
            return result_;
        }

    private:
        RuntimeView runtime_{};
        std::string host_;
        uint16_t port_ = 0;
        uint32_t timeout_ms_ = 0;
        std::shared_ptr<net::Connection> conn_{};
        std::shared_ptr<detail::AsyncOpState> state_{};
        ConnectAwaitableResult result_{};
    };

    class AcceptAwaitable
    {
    public:
        AcceptAwaitable(RuntimeView runtime, net::StreamAcceptor *acceptor) noexcept
            : state_(std::make_shared<State>())
        {
            state_->runtime = runtime;
            state_->acceptor = acceptor;
        }

        ~AcceptAwaitable()
        {
            cancel_waiter();
        }

        AcceptAwaitable(const AcceptAwaitable &) = delete;
        AcceptAwaitable &operator=(const AcceptAwaitable &) = delete;
        AcceptAwaitable(AcceptAwaitable &&) noexcept = default;
        AcceptAwaitable &operator=(AcceptAwaitable &&) noexcept = default;

        bool await_ready() const noexcept
        {
            if (!state_ || !state_->acceptor || !state_->runtime.event_loop()) {
                return true;
            }
            return state_->acceptor->has_pending_connections();
        }

        bool await_suspend(std::coroutine_handle<> handle) noexcept
        {
            if (await_ready()) {
                return false;
            }
            state_->handle = handle;
            auto weak = std::weak_ptr<State>(state_);
            state_->waiter_id = state_->acceptor->add_accept_waiter(
                [weak = std::move(weak)](const std::shared_ptr<net::Connection> &conn) {
                    auto st = weak.lock();
                    if (!st) {
                        return;
                    }
                    if (!conn) {
                        st->acceptor = nullptr;
                    }
                    if (st->completed.exchange(true, std::memory_order_acq_rel)) {
                        if (st->acceptor && conn) {
                            st->acceptor->enqueue_pending_connection(conn);
                        }
                        return;
                    }
                    st->accepted_conn = conn;
                    st->waiter_id = 0;
                    if (st->runtime.event_loop() && st->handle) {
                        st->runtime.event_loop()->post_coroutine(st->handle);
                    }
                });
            return true;
        }

        std::shared_ptr<net::Connection> await_resume() noexcept
        {
            cancel_waiter();
            if (state_ && state_->acceptor && state_->acceptor->has_pending_connections()) {
                return state_->acceptor->dequeue_pending_connection();
            }
            return state_ ? std::move(state_->accepted_conn) : std::shared_ptr<net::Connection>{};
        }

    private:
        struct State
        {
            RuntimeView runtime{};
            net::StreamAcceptor *acceptor = nullptr;
            std::shared_ptr<net::Connection> accepted_conn;
            std::coroutine_handle<> handle{};
            uint64_t waiter_id = 0;
            std::atomic_bool completed{false};
        };

        void cancel_waiter() noexcept
        {
            if (state_ && state_->acceptor && state_->waiter_id != 0) {
                state_->acceptor->remove_accept_waiter(state_->waiter_id);
                state_->waiter_id = 0;
            }
        }

        std::shared_ptr<State> state_{};
    };

    inline AsyncReadAwaiter async_read(RuntimeView runtime,
                                       const std::shared_ptr<net::Connection> &connection,
                                       uint32_t timeout_ms = 0,
                                       bool complete_with_buffered_data_on_terminal_event = true) noexcept
    {
        return AsyncReadAwaiter(runtime, connection, timeout_ms, complete_with_buffered_data_on_terminal_event);
    }

    inline AsyncWriteAwaiter async_write(RuntimeView runtime,
                                         const std::shared_ptr<net::Connection> &connection,
                                         ::yuan::buffer::ByteBuffer buffer,
                                         uint32_t timeout_ms = 0) noexcept
    {
        return AsyncWriteAwaiter(runtime, connection, std::move(buffer), timeout_ms);
    }

    inline AsyncFlushAwaiter async_flush(RuntimeView runtime,
                                         const std::shared_ptr<net::Connection> &connection,
                                         uint32_t timeout_ms = 0) noexcept
    {
        return AsyncFlushAwaiter(runtime, connection, timeout_ms);
    }

    inline AsyncCloseAwaiter async_close(RuntimeView runtime,
                                         const std::shared_ptr<net::Connection> &connection) noexcept
    {
        return AsyncCloseAwaiter(runtime, connection);
    }

    inline AsyncSslHandshakeAwaiter async_ssl_handshake(RuntimeView runtime,
                                                        const std::shared_ptr<net::Connection> &connection,
                                                        uint32_t timeout_ms = 0) noexcept
    {
        return AsyncSslHandshakeAwaiter(runtime, connection, timeout_ms);
    }

    inline AsyncReceiveFromAwaiter async_receive_from(RuntimeView runtime,
                                                      const std::shared_ptr<net::Connection> &connection,
                                                      uint32_t timeout_ms = 0) noexcept
    {
        return AsyncReceiveFromAwaiter(runtime, connection, timeout_ms);
    }

    inline ConnectAwaitable async_connect(RuntimeView runtime,
                                          const std::string &host,
                                          uint16_t port,
                                          uint32_t timeout_ms = 0) noexcept
    {
        return ConnectAwaitable(runtime, host, port, timeout_ms);
    }

    inline AcceptAwaitable async_accept(RuntimeView runtime,
                                        net::StreamAcceptor *acceptor) noexcept
    {
        return AcceptAwaitable(runtime, acceptor);
    }

} // namespace yuan::coroutine

#endif
