#ifndef __YUAN_NET_SESSION_CONNECTION_CONTEXT_H__
#define __YUAN_NET_SESSION_CONNECTION_CONTEXT_H__

#include "base/buffer/byte_buffer.h"
#include "net/connection/connection.h"
#include "net/socket/inet_address.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <utility>

namespace yuan::net
{
    class ConnectionContext
    {
    public:
        ConnectionContext() = default;

        explicit ConnectionContext(ConnectionPtr conn) noexcept
            : conn_(std::move(conn))
        {
        }

        ::yuan::buffer::ByteBuffer take_input_byte_buffer()
        {
            return conn_->take_input_byte_buffer();
        }

        ::yuan::buffer::ByteBuffer take_and_clear_input_byte_buffer()
        {
            return conn_->take_and_clear_input_byte_buffer();
        }

        ::yuan::buffer::ByteBuffer get_input_byte_buffer() const
        {
            return conn_->get_input_byte_buffer();
        }

        void clear_input_buffer()
        {
            conn_->clear_input_buffer();
        }

        void write(const ::yuan::buffer::ByteBuffer &buffer)
        {
            conn_->write(buffer);
        }

        void write_and_flush(const ::yuan::buffer::ByteBuffer &buffer)
        {
            conn_->write_and_flush(buffer);
        }

        void write_owned(::yuan::buffer::ByteBuffer buffer)
        {
            conn_->write_owned(std::move(buffer));
        }

        void write_owned_and_flush(::yuan::buffer::ByteBuffer buffer)
        {
            conn_->write_owned_and_flush(std::move(buffer));
        }

        void append_output(std::string_view text)
        {
            conn_->append_output(text);
        }

        void append_output(const char *data, std::size_t size)
        {
            conn_->append_output(data, size);
        }

        void append_output(const ::yuan::buffer::ByteBuffer &buffer)
        {
            conn_->append_output(buffer);
        }

        void flush()
        {
            conn_->flush();
        }

        void close()
        {
            conn_->close();
        }

        void abort()
        {
            conn_->abort();
        }

        bool is_connected() const
        {
            return conn_ && conn_->is_connected();
        }

        bool try_append_output(std::string_view text)
        {
            return conn_->try_append_output(text);
        }

        std::size_t output_readable_bytes() const noexcept
        {
            return conn_ ? conn_->output_readable_bytes() : 0;
        }

        bool is_in_owner_loop() const noexcept
        {
            return conn_ && conn_->is_in_owner_loop();
        }

        void dispatch_in_owner_loop(std::function<void()> callback)
        {
            if (conn_) {
                conn_->dispatch_in_owner_loop(std::move(callback));
            }
        }

        const InetAddress &get_remote_address() const
        {
            return conn_->get_remote_address();
        }

        uintptr_t connection_id() const noexcept
        {
            return conn_ ? conn_->connection_id() : 0;
        }

        void set_max_packet_size(size_t size)
        {
            conn_->set_max_packet_size(size);
        }

        ConnectionState get_connection_state() const
        {
            return conn_ ? conn_->get_connection_state() : ConnectionState::closed;
        }

        ConnectionPtr connection() const noexcept
        {
            return conn_;
        }

        explicit operator bool() const noexcept
        {
            return static_cast<bool>(conn_);
        }

    private:
        ConnectionPtr conn_;
    };
} // namespace yuan::net

#endif
