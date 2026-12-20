#ifndef __YUAN_NET_CONNECTION_H__
#define __YUAN_NET_CONNECTION_H__

#include "base/buffer/buffer_chain.h"
#include "base/buffer/byte_buffer.h"
#include "base/sync/spinlock.h"
#include "event/event_loop.h"
#include "net/connection/connection_waiter_set.h"
#include "net/handler/connection_handler.h"
#include "net/security/ssl_handler.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>

namespace yuan::net
{
    namespace buffer
    {
        using ::yuan::buffer::BufferChain;
    }

    class InetAddress;
    class Socket;

    enum class ConnectionState
    {
        connecting,
        connected,
        closing,
        closed
    };

    static constexpr size_t DEFAULT_INPUT_BUFFER_SIZE = 16 * 1024;
    static constexpr size_t DEFAULT_MAX_PACKET_SIZE = 1024 * 1024 * 5;
    static constexpr size_t ET_DRAIN_MAX_BUFFER_SIZE = 4 * 1024 * 1024;

    using SslHandshakeCallback = std::function<void(bool success)>;

    class Connection : public std::enable_shared_from_this<Connection>
    {
    public:
        using EventWaiter = ConnectionWaiterSet::EventWaiter;
        using EventWaiterRegistration = ConnectionWaiterSet::Registration;

        Connection()
            : connection_id_(allocate_connection_id()),
              max_packet_size_(DEFAULT_MAX_PACKET_SIZE),
              input_buffer_(DEFAULT_INPUT_BUFFER_SIZE)
        {
        }

        virtual ~Connection() = default;

        Connection(const Connection &) = delete;
        Connection &operator=(const Connection &) = delete;
        Connection(Connection &&) = delete;
        Connection &operator=(Connection &&) = delete;

        virtual ConnectionState get_connection_state() const = 0;
        virtual bool is_connected() const = 0;
        virtual const InetAddress &get_remote_address() const = 0;
        virtual const InetAddress &get_local_address() const = 0;

        virtual int native_fd() const noexcept
        {
            return -1;
        }

        uintptr_t connection_id() const noexcept
        {
            return static_cast<uintptr_t>(connection_id_);
        }

        virtual void set_event_loop(EventLoop *loop)
        {
            set_owner_event_loop(loop);
        }

        virtual void write(const ::yuan::buffer::ByteBuffer &buffer) = 0;

        virtual void write_owned(::yuan::buffer::ByteBuffer buffer)
        {
            write(buffer);
        }

        virtual void write_and_flush(const ::yuan::buffer::ByteBuffer &buffer) = 0;

        virtual void write_owned_and_flush(::yuan::buffer::ByteBuffer buffer)
        {
            write_owned(std::move(buffer));
            flush();
        }

        virtual void write_raw_and_flush(std::string_view data)
        {
            append_output(data);
            flush();
        }

        virtual void flush() = 0;
        virtual void abort() = 0;
        virtual void close() = 0;

        virtual bool shutdown_write()
        {
            return false;
        }

        virtual bool input_shutdown() const
        {
            return false;
        }

        virtual void set_connection_handler(std::shared_ptr<ConnectionHandler> handler) = 0;
        virtual std::shared_ptr<ConnectionHandler> connection_handler() const = 0;

        virtual bool has_connection_handler() const
        {
            return static_cast<bool>(connection_handler());
        }

        virtual void set_ssl_handler(std::shared_ptr<SSLHandler> sslHandler) = 0;

        virtual std::shared_ptr<SSLHandler> get_ssl_handler() const
        {
            return nullptr;
        }

        virtual bool is_ssl_handshaking() const
        {
            return false;
        }

        virtual void set_ssl_handshaking(bool handshaking)
        {
            (void)handshaking;
        }

        virtual void set_ssl_handshake_callback(SslHandshakeCallback callback)
        {
            (void)callback;
        }

        virtual void enable_ssl_handshake_events()
        {
        }

        uint64_t add_event_waiter(ConnectionEvent event, EventWaiter waiter)
        {
            return waiters_.add(event, std::move(waiter));
        }

        bool has_event_waiter(ConnectionEvent event) const
        {
            return waiters_.has(event);
        }

        bool has_event_observer(ConnectionEvent event, bool external_callback = false) const
        {
            return external_callback || has_connection_handler() || has_event_waiter(event);
        }

        void remove_event_waiter(uint64_t id)
        {
            waiters_.remove(id);
        }

        void add_event_waiters(EventWaiterRegistration *registrations,
                               std::size_t count,
                               std::vector<uint64_t> &ids)
        {
            waiters_.add_batch(registrations, count, ids);
        }

        std::size_t add_event_waiters(EventWaiterRegistration *registrations,
                                      std::size_t count,
                                      uint64_t *ids,
                                      std::size_t ids_capacity)
        {
            return waiters_.add_batch(registrations, count, ids, ids_capacity);
        }

        void remove_event_waiters(const std::vector<uint64_t> &ids)
        {
            waiters_.remove_batch(ids);
        }

        void remove_event_waiters(const uint64_t *ids, std::size_t count)
        {
            waiters_.remove_batch(ids, count);
        }

        EventLoop *owner_event_loop() const noexcept
        {
            return owner_event_loop_.load(std::memory_order_acquire);
        }

        void detach_owner_event_loop() noexcept
        {
            set_owner_event_loop(nullptr);
        }

        bool is_in_owner_loop() const noexcept
        {
            auto *loop = owner_event_loop();
            return !loop || loop->is_in_loop_thread();
        }

        void dispatch_in_owner_loop(std::function<void()> fn)
        {
            if (!fn) {
                return;
            }

            auto *loop = owner_event_loop();
            if (loop && !loop->is_in_loop_thread()) {
                loop->queue_in_loop(std::move(fn));
                return;
            }
            fn();
        }

        ::yuan::buffer::ByteBuffer get_input_byte_buffer() const
        {
            std::lock_guard<yuan::base::Spinlock> lock(input_buffer_mutex_);
            return input_buffer_.copy_readable();
        }

        size_t input_readable_bytes() const noexcept
        {
            std::lock_guard<yuan::base::Spinlock> lock(input_buffer_mutex_);
            return input_buffer_.readable_bytes();
        }

        ::yuan::buffer::ByteBuffer take_input_byte_buffer()
        {
            std::lock_guard<yuan::base::Spinlock> lock(input_buffer_mutex_);
            auto byte_buffer = input_buffer_.copy_readable();
            input_buffer_.clear();
            shrink_input_buffer_if_idle();
            return byte_buffer;
        }

        ::yuan::buffer::ByteBuffer take_and_clear_input_byte_buffer()
        {
            std::lock_guard<yuan::base::Spinlock> lock(input_buffer_mutex_);
            auto byte_buffer = std::move(input_buffer_);
            input_buffer_.clear();
            shrink_input_buffer_if_idle();
            return byte_buffer;
        }

        void clear_input_buffer()
        {
            std::lock_guard<yuan::base::Spinlock> lock(input_buffer_mutex_);
            input_buffer_.clear();
            shrink_input_buffer_if_idle();
        }

        std::size_t output_readable_bytes() const noexcept
        {
            std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
            return output_buffer_.readable_bytes();
        }

        void set_max_output_buffer_size(std::size_t size) noexcept
        {
            max_output_buffer_size_.store(size, std::memory_order_release);
        }

        std::size_t max_output_buffer_size() const noexcept
        {
            return max_output_buffer_size_.load(std::memory_order_acquire);
        }

        bool output_limit_exceeded() const noexcept
        {
            return output_limit_exceeded_.load(std::memory_order_acquire);
        }

        void clear_output_limit_exceeded() noexcept
        {
            output_limit_exceeded_.store(false, std::memory_order_release);
        }

        void append_output(std::string_view text)
        {
            if (!text.empty()) {
                std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
                if (!can_append_output_locked(text.size())) {
                    return;
                }
                ensure_output_chunk(text.size())->append(text);
                output_buffer_.account_append(text.size());
            }
        }

        bool try_append_output(std::string_view text)
        {
            if (text.empty()) {
                return true;
            }
            std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
            if (!can_append_output_locked(text.size())) {
                return false;
            }
            ensure_output_chunk(text.size())->append(text);
            output_buffer_.account_append(text.size());
            return true;
        }

        void append_output(const char *data, std::size_t size)
        {
            if (data && size > 0) {
                std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
                if (!can_append_output_locked(size)) {
                    return;
                }
                ensure_output_chunk(size)->append(data, size);
                output_buffer_.account_append(size);
            }
        }

        void append_output(const ::yuan::buffer::ByteBuffer &buffer)
        {
            const auto span = buffer.readable_span();
            if (!span.empty()) {
                std::lock_guard<yuan::base::Spinlock> lock(output_buffer_mutex_);
                if (!can_append_output_locked(span.size())) {
                    return;
                }
                ensure_output_chunk(span.size())->append(span);
                output_buffer_.account_append(span.size());
            }
        }

        void set_max_packet_size(size_t size)
        {
            assert(size > 0 && size <= 1024 * 1024 * 100);
            if (size == max_packet_size_) {
                return;
            }

            std::lock_guard<yuan::base::Spinlock> lock(input_buffer_mutex_);
            max_packet_size_ = size;
            if (input_buffer_.readable_bytes() == 0) {
                shrink_input_buffer_if_idle();
            }
        }

    protected:
        void set_owner_event_loop(EventLoop *loop) noexcept
        {
            owner_event_loop_.store(loop, std::memory_order_release);
        }

        void notify_connected_event()
        {
            auto handler = connection_handler();
            if (!handler && !waiters_.has(ConnectionEvent::connected)) {
                return;
            }
            waiters_.notify(ConnectionEvent::connected, *this);
            if (handler) {
                handler->on_connected(*this);
            }
        }

        void notify_readable_event()
        {
            auto handler = connection_handler();
            waiters_.notify(ConnectionEvent::readable, *this);
            if (handler) {
                handler->on_read(*this);
            }
        }

        void notify_writable_event()
        {
            auto handler = connection_handler();
            if (!handler && !waiters_.has(ConnectionEvent::writable)) {
                return;
            }
            waiters_.notify(ConnectionEvent::writable, *this);
            if (handler) {
                handler->on_write(*this);
            }
        }

        void notify_error_event()
        {
            auto handler = connection_handler();
            if (!handler && !waiters_.has(ConnectionEvent::error)) {
                return;
            }
            waiters_.notify(ConnectionEvent::error, *this);
            if (handler) {
                handler->on_error(*this);
            }
        }

        void notify_input_shutdown_event()
        {
            auto handler = connection_handler();
            if (!handler && !waiters_.has(ConnectionEvent::input_shutdown)) {
                return;
            }
            waiters_.notify(ConnectionEvent::input_shutdown, *this);
            if (handler) {
                handler->on_input_shutdown(*this);
            }
        }

        void notify_closed_event()
        {
            auto handler = connection_handler();
            if (!handler && !waiters_.has(ConnectionEvent::closed)) {
                waiters_.clear();
                return;
            }
            waiters_.notify(ConnectionEvent::closed, *this);
            if (handler) {
                handler->on_close(*this);
            }
            waiters_.clear();
        }

        size_t preferred_input_buffer_capacity() const noexcept
        {
            return std::min<size_t>(DEFAULT_INPUT_BUFFER_SIZE, max_packet_size_);
        }

        void shrink_input_buffer_if_idle()
        {
            const size_t preferred_capacity = preferred_input_buffer_capacity();
            if (input_buffer_.readable_bytes() == 0 && input_buffer_.capacity() > preferred_capacity) {
                input_buffer_ = ::yuan::buffer::ByteBuffer(preferred_capacity);
            }
        }

        bool grow_input_buffer()
        {
            if (input_buffer_.writable_bytes() > 0) {
                return true;
            }
            if (input_buffer_.read_offset() > 0) {
                input_buffer_.compact();
                if (input_buffer_.writable_bytes() > 0) {
                    return true;
                }
            }
            if (input_buffer_.capacity() >= max_packet_size_) {
                return false;
            }
            const size_t doubled = input_buffer_.capacity() * 2;
            const size_t next_capacity = std::min<size_t>(max_packet_size_, std::max<size_t>(doubled, preferred_input_buffer_capacity()));
            input_buffer_.reserve(next_capacity);
            return input_buffer_.writable_bytes() > 0;
        }

        bool drain_grow_input_buffer()
        {
            if (input_buffer_.writable_bytes() > 0) {
                return true;
            }
            if (input_buffer_.read_offset() > 0) {
                input_buffer_.compact();
                if (input_buffer_.writable_bytes() > 0) {
                    return true;
                }
            }
            if (input_buffer_.capacity() >= ET_DRAIN_MAX_BUFFER_SIZE) {
                return false;
            }
            const size_t next_capacity = std::min<size_t>(ET_DRAIN_MAX_BUFFER_SIZE, input_buffer_.capacity() * 2);
            input_buffer_.reserve(next_capacity);
            return input_buffer_.writable_bytes() > 0;
        }

        ::yuan::buffer::ByteBuffer *ensure_output_chunk(std::size_t capacity = ::yuan::buffer::ByteBuffer::kDefaultCapacity)
        {
            auto *chunk = output_buffer_.back();
            if (!chunk || chunk->writable_bytes() < capacity) {
                chunk = output_buffer_.emplace_back(std::max(capacity, ::yuan::buffer::ByteBuffer::kDefaultCapacity));
            }
            return chunk;
        }

        bool can_append_output_locked(std::size_t bytes)
        {
            const auto limit = max_output_buffer_size_.load(std::memory_order_acquire);
            if (limit == 0) {
                return true;
            }
            if (bytes > limit || output_buffer_.readable_bytes() > limit - bytes) {
                output_limit_exceeded_.store(true, std::memory_order_release);
                return false;
            }
            return true;
        }

        void replace_input_buffer(::yuan::buffer::ByteBuffer buffer)
        {
            std::lock_guard<yuan::base::Spinlock> lock(input_buffer_mutex_);
            input_buffer_ = std::move(buffer);
            max_packet_size_ = std::max<size_t>(max_packet_size_, input_buffer_.capacity());
        }

    protected:
        size_t max_packet_size_;
        mutable yuan::base::Spinlock input_buffer_mutex_;
        ::yuan::buffer::ByteBuffer input_buffer_;
        mutable yuan::base::Spinlock output_buffer_mutex_;
        ::yuan::buffer::BufferChain output_buffer_;
        bool direct_output_pending_ = false;
        std::atomic_size_t max_output_buffer_size_{0};
        std::atomic_bool output_limit_exceeded_{false};

    private:
        static uint64_t allocate_connection_id() noexcept
        {
            static std::atomic<uint64_t> next_id{1};
            return next_id.fetch_add(1, std::memory_order_relaxed);
        }

        uint64_t connection_id_ = 0;
        ConnectionWaiterSet waiters_;
        std::atomic<EventLoop *> owner_event_loop_{nullptr};
    };

    using ConnectionPtr = std::shared_ptr<Connection>;
} // namespace yuan::net

#endif
