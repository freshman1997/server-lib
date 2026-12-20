#ifndef __YUAN_NET_ASYNC_ASYNC_CONNECTION_CONTEXT_H__
#define __YUAN_NET_ASYNC_ASYNC_CONNECTION_CONTEXT_H__

#include "base/buffer/byte_buffer.h"
#include "coroutine/io_awaitable.h"
#include "coroutine/task.h"
#include "net/connection/connection.h"
#include "net/handler/connection_handler.h"
#include "net/socket/inet_address.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <utility>

namespace yuan::net
{
    class AsyncConnectionContext
    {
    public:
        AsyncConnectionContext() = default;

        AsyncConnectionContext(ConnectionPtr conn, coroutine::RuntimeView runtime) noexcept
            : conn_(std::move(conn)),
              runtime_(runtime)
        {
        }

        ~AsyncConnectionContext() = default;

        AsyncConnectionContext(const AsyncConnectionContext &) = delete;
        AsyncConnectionContext &operator=(const AsyncConnectionContext &) = delete;

        AsyncConnectionContext(AsyncConnectionContext &&other) noexcept
            : conn_(std::move(other.conn_)),
              runtime_(other.runtime_),
              closed_(other.closed_)
        {
            other.closed_ = true;
        }

        AsyncConnectionContext &operator=(AsyncConnectionContext &&other) noexcept
        {
            if (this != &other) {
                conn_ = std::move(other.conn_);
                runtime_ = other.runtime_;
                closed_ = other.closed_;
                other.closed_ = true;
            }
            return *this;
        }

        void install_default_handler()
        {
            if (conn_) {
                conn_->set_connection_handler(shared_default_handler());
            }
        }

        coroutine::Task<coroutine::ReadResult> read_async(uint32_t timeout_ms = 0)
        {
            if (!conn_ || closed_) {
                co_return coroutine::ReadResult::with_status(coroutine::IoStatus::invalid_state);
            }
            co_return co_await coroutine::async_read(runtime_, conn_, timeout_ms);
        }

        coroutine::Task<coroutine::ReadResult> read_async(
            uint32_t timeout_ms,
            bool complete_with_buffered_data_on_terminal_event)
        {
            if (!conn_ || closed_) {
                co_return coroutine::ReadResult::with_status(coroutine::IoStatus::invalid_state);
            }
            co_return co_await coroutine::async_read(runtime_, conn_, timeout_ms, complete_with_buffered_data_on_terminal_event);
        }

        coroutine::AsyncReadAwaiter read_awaiter(uint32_t timeout_ms = 0)
        {
            return coroutine::async_read(runtime_, conn_, timeout_ms);
        }

        coroutine::AsyncReadAwaiter read_awaiter(
            uint32_t timeout_ms,
            bool complete_with_buffered_data_on_terminal_event)
        {
            return coroutine::async_read(runtime_, conn_, timeout_ms, complete_with_buffered_data_on_terminal_event);
        }

        coroutine::Task<coroutine::WriteResult> write_async(const ::yuan::buffer::ByteBuffer &buffer, uint32_t timeout_ms = 0)
        {
            if (!conn_ || closed_) {
                co_return coroutine::WriteResult{ coroutine::IoStatus::invalid_state };
            }
            co_return co_await coroutine::async_write(runtime_, conn_, buffer, timeout_ms);
        }

        coroutine::Task<coroutine::WriteResult> flush_async(uint32_t timeout_ms = 0)
        {
            if (!conn_ || closed_) {
                co_return coroutine::WriteResult{ coroutine::IoStatus::invalid_state };
            }
            co_return co_await coroutine::async_flush(runtime_, conn_, timeout_ms);
        }

        coroutine::Task<coroutine::IoStatus> close_async()
        {
            if (!conn_ || closed_) {
                co_return coroutine::IoStatus::invalid_state;
            }
            closed_ = true;
            co_return co_await coroutine::async_close(runtime_, conn_);
        }

        coroutine::Task<coroutine::SslHandshakeResult> ssl_handshake_async(uint32_t timeout_ms = 0)
        {
            if (!conn_ || closed_) {
                co_return coroutine::SslHandshakeResult::invalid_state;
            }
            co_return co_await coroutine::async_ssl_handshake(runtime_, conn_, timeout_ms);
        }

        void write(const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (conn_) {
                conn_->write(buffer);
            }
        }

        void write_and_flush(const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (conn_) {
                conn_->write_and_flush(buffer);
            }
        }

        void append_output(std::string_view text)
        {
            if (conn_) {
                conn_->append_output(text);
                close_on_output_limit();
            }
        }

        void append_output(const char *data, std::size_t size)
        {
            if (conn_) {
                conn_->append_output(data, size);
                close_on_output_limit();
            }
        }

        void append_output(const ::yuan::buffer::ByteBuffer &buffer)
        {
            if (conn_) {
                conn_->append_output(buffer);
                close_on_output_limit();
            }
        }

        void flush()
        {
            if (conn_) {
                conn_->flush();
            }
        }

        void close()
        {
            if (conn_ && !closed_) {
                closed_ = true;
                conn_->close();
            }
        }

        void abort()
        {
            if (conn_ && !closed_) {
                closed_ = true;
                conn_->abort();
            }
        }

        ::yuan::buffer::ByteBuffer take_input_byte_buffer()
        {
            return conn_ ? conn_->take_input_byte_buffer() : ::yuan::buffer::ByteBuffer{};
        }

        ::yuan::buffer::ByteBuffer get_input_byte_buffer() const
        {
            return conn_ ? conn_->get_input_byte_buffer() : ::yuan::buffer::ByteBuffer{};
        }

        size_t input_readable_bytes() const
        {
            return conn_ ? conn_->input_readable_bytes() : 0;
        }

        bool is_connected() const
        {
            return conn_ && conn_->is_connected();
        }

        bool is_closed() const noexcept
        {
            return closed_;
        }

        const InetAddress &get_remote_address() const
        {
            return conn_->get_remote_address();
        }

        ConnectionState get_connection_state() const
        {
            return conn_ ? conn_->get_connection_state() : ConnectionState::closed;
        }

        uintptr_t connection_id() const noexcept
        {
            return conn_ ? conn_->connection_id() : 0;
        }

        ConnectionPtr connection() const noexcept
        {
            return conn_;
        }

        coroutine::RuntimeView runtime_view() const noexcept
        {
            return runtime_;
        }

        timer::TimerHandle schedule(uint32_t delay_ms, std::function<void()> callback)
        {
            return runtime_.schedule(delay_ms, std::move(callback));
        }

        timer::TimerHandle schedule_periodic(uint32_t delay_ms, uint32_t interval_ms,
                                             std::function<void()> callback, int repeat = -1)
        {
            return runtime_.schedule_periodic(delay_ms, interval_ms, std::move(callback), repeat);
        }

        void cancel_timer(const timer::TimerHandle &timer)
        {
            if (timer) {
                timer.cancel();
            }
        }

        explicit operator bool() const noexcept
        {
            return static_cast<bool>(conn_) && !closed_;
        }

    private:
        void close_on_output_limit()
        {
            if (conn_ && conn_->output_limit_exceeded() && !closed_) {
                closed_ = true;
                conn_->close();
            }
        }

        class DefaultHandler final : public NoopConnectionHandler
        {
        public:
            void on_error(Connection &conn) override { conn.close(); }
        };

        static std::shared_ptr<ConnectionHandler> shared_default_handler()
        {
            static auto instance = std::make_shared<DefaultHandler>();
            return instance;
        }

        ConnectionPtr conn_;
        coroutine::RuntimeView runtime_{};
        bool closed_ = false;
    };
} // namespace yuan::net

#endif
