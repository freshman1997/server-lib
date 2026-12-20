#include "protocol/common/stream_relay.h"

#include "coroutine/io_awaitable.h"

#include <utility>

namespace yuan::protocol::common
{
    StreamRelay::StreamRelay(coroutine::RuntimeView runtime,
                             yuan::net::ConnectionPtr first,
                             yuan::net::ConnectionPtr second,
                             HalfClosePolicy half_close_policy,
                             TransformHook transform,
                             uint32_t io_timeout_ms)
        : runtime_(runtime),
          first_(std::move(first)),
          second_(std::move(second)),
          half_close_policy_(half_close_policy),
          transform_(std::move(transform)),
          io_timeout_ms_(io_timeout_ms)
    {
    }

    void StreamRelay::close_both(const yuan::net::ConnectionPtr &first,
                                 const yuan::net::ConnectionPtr &second) noexcept
    {
        if (first) {
            first->close();
        }
        if (second && second != first) {
            second->close();
        }
    }

    void StreamRelay::cancel() noexcept
    {
        if (!state_->terminal.exchange(true, std::memory_order_acq_rel)) {
            close_both(first_, second_);
        }
    }

    coroutine::Task<void> StreamRelay::run()
    {
        if (!runtime_ || !first_ || !second_) {
            cancel();
            co_return;
        }

        coroutine::CompletionEvent first_done;
        coroutine::CompletionEvent second_done;
        first_done.reset(runtime_.event_loop());
        second_done.reset(runtime_.event_loop());

        auto first_to_second = pump(state_, runtime_, first_, second_, half_close_policy_, transform_,
                                    io_timeout_ms_, &first_done);
        auto second_to_first = pump(state_, runtime_, second_, first_, half_close_policy_, transform_,
                                    io_timeout_ms_, &second_done);
        first_to_second.resume();
        second_to_first.resume();

        // Child Tasks stay owned by this frame until both pumps report done.
        // No pump is detached and neither task is resumed a second time here.
        co_await first_done.wait();
        co_await second_done.wait();
    }

    coroutine::Task<void> StreamRelay::pump(const std::shared_ptr<State> &state,
                                            coroutine::RuntimeView runtime,
                                            yuan::net::ConnectionPtr source,
                                            yuan::net::ConnectionPtr destination,
                                            HalfClosePolicy half_close_policy,
                                            TransformHook transform,
                                            uint32_t io_timeout_ms,
                                            coroutine::CompletionEvent *done)
    {
        while (!state->terminal.load(std::memory_order_acquire)) {
            auto result = co_await coroutine::async_read(runtime, source, io_timeout_ms);
            if (result.status == coroutine::IoStatus::success) {
                if (result.data.readable_bytes() == 0) {
                    continue;
                }
                try {
                    if (transform && !transform(result.data)) {
                        if (!state->terminal.exchange(true, std::memory_order_acq_rel)) {
                            close_both(source, destination);
                        }
                        if (done) {
                            done->notify();
                        }
                        co_return;
                    }
                } catch (...) {
                    if (!state->terminal.exchange(true, std::memory_order_acq_rel)) {
                        close_both(source, destination);
                    }
                    if (done) {
                        done->notify();
                    }
                    co_return;
                }

                auto write_result = co_await coroutine::async_write(
                    runtime, destination, std::move(result.data), io_timeout_ms);
                if (write_result.status != coroutine::IoStatus::success) {
                    if (!state->terminal.exchange(true, std::memory_order_acq_rel)) {
                        close_both(source, destination);
                    }
                    if (done) {
                        done->notify();
                    }
                    co_return;
                }
                continue;
            }

            if (result.status == coroutine::IoStatus::connection_closed) {
                if (half_close_policy == HalfClosePolicy::close_both_on_eof) {
                    if (!state->terminal.exchange(true, std::memory_order_acq_rel)) {
                        close_both(source, destination);
                    }
                    if (done) {
                        done->notify();
                    }
                    co_return;
                }

                destination->shutdown_write();
                const auto ended = state->eof_directions.fetch_add(1, std::memory_order_acq_rel) + 1;
                if (ended >= 2 && !state->terminal.exchange(true, std::memory_order_acq_rel)) {
                    close_both(source, destination);
                }
                if (done) {
                    done->notify();
                }
                co_return;
            }

            if (!state->terminal.exchange(true, std::memory_order_acq_rel)) {
                close_both(source, destination);
            }
            if (done) {
                done->notify();
            }
            co_return;
        }

        if (done) {
            done->notify();
        }
    }
}
