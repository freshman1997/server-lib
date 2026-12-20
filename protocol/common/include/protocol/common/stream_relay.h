#ifndef __YUAN_PROTOCOL_COMMON_STREAM_RELAY_H__
#define __YUAN_PROTOCOL_COMMON_STREAM_RELAY_H__

#include "base/buffer/byte_buffer.h"
#include "coroutine/completion_event.h"
#include "coroutine/runtime_view.h"
#include "coroutine/task.h"
#include "net/connection/connection.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

namespace yuan::protocol::common
{
    enum class HalfClosePolicy
    {
        propagate_eof,
        close_both_on_eof,
    };

    class StreamRelay
    {
    public:
        using TransformHook = std::function<bool(::yuan::buffer::ByteBuffer &)>;

        StreamRelay(coroutine::RuntimeView runtime,
                    yuan::net::ConnectionPtr first,
                    yuan::net::ConnectionPtr second,
                    HalfClosePolicy half_close_policy = HalfClosePolicy::propagate_eof,
                    TransformHook transform = {},
                    uint32_t io_timeout_ms = 0);

        StreamRelay(const StreamRelay &) = delete;
        StreamRelay &operator=(const StreamRelay &) = delete;

        // Runs both directions and owns both child Tasks until they finish.
        // The caller must co_await this task; StreamRelay never detaches it.
        coroutine::Task<void> run();

        // Safe to call from a cancellation/error path. Closing both borrowed
        // connections wakes pending async reads and causes run() to finish.
        void cancel() noexcept;

    private:
        struct State
        {
            std::atomic_bool terminal{false};
            std::atomic_uint32_t eof_directions{0};
        };

        static coroutine::Task<void> pump(const std::shared_ptr<State> &state,
                                          coroutine::RuntimeView runtime,
                                          yuan::net::ConnectionPtr source,
                                          yuan::net::ConnectionPtr destination,
                                          HalfClosePolicy half_close_policy,
                                          TransformHook transform,
                                          uint32_t io_timeout_ms,
                                          coroutine::CompletionEvent *done);
        static void close_both(const yuan::net::ConnectionPtr &first,
                               const yuan::net::ConnectionPtr &second) noexcept;

        coroutine::RuntimeView runtime_{};
        yuan::net::ConnectionPtr first_;
        yuan::net::ConnectionPtr second_;
        HalfClosePolicy half_close_policy_;
        TransformHook transform_;
        uint32_t io_timeout_ms_ = 0;
        std::shared_ptr<State> state_ = std::make_shared<State>();
    };
}

#endif
