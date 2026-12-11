#include "net/poller/poll_scheduler.h"

#include "net/socket/socket_ops.h"
#include "net/socket/udp_socket.h"
#include "platform/native_platform.h"
#include "timer/timer_manager.h"

namespace yuan::net
{
    namespace
    {
        constexpr uint32_t kMaxBackoffShift = 6;
    }

    struct PollScheduler::WakeupImpl
    {
        WakeupImpl()
            : socket(InetAddress("127.0.0.1", 0))
        {
        }

        UdpSocket socket;
        InetAddress address;
    };

    PollScheduler::PollScheduler(PollSchedulerOptions options)
        : options_(options)
    {
        if (options_.initial_idle_timeout_ms == 0) {
            options_.initial_idle_timeout_ms = 1;
        }

        if (options_.max_idle_timeout_ms < options_.initial_idle_timeout_ms) {
            options_.max_idle_timeout_ms = options_.initial_idle_timeout_ms;
        }

        if (options_.active_timer_cap_ms == 0) {
            options_.active_timer_cap_ms = options_.max_idle_timeout_ms;
        }
    }

    PollScheduler::~PollScheduler()
    {
        close();
    }

    bool PollScheduler::init()
    {
        std::lock_guard lock(wakeup_mutex_);
        if (wakeup_) {
            return true;
        }

        auto impl = std::make_unique<WakeupImpl>();
        if (!impl->socket.bind() || !impl->socket.set_nonblocking(true)) {
            return false;
        }

        impl->address = impl->socket.local_address();
        wakeup_channel_ = std::make_unique<Channel>(impl->socket.native_handle());
        wakeup_channel_->enable_read();
        wakeup_ = std::move(impl);
        wakeup_pending_ = false;

        return true;
    }

    void PollScheduler::close()
    {
        std::lock_guard lock(wakeup_mutex_);
        attached_ = false;
        wakeup_channel_.reset();

        if (!wakeup_) {
            return;
        }

        wakeup_.reset();
        wakeup_pending_ = false;
    }

    bool PollScheduler::attach(Poller &poller)
    {
        if (!init()) {
            return false;
        }

        std::lock_guard lock(wakeup_mutex_);
        if (!wakeup_channel_) {
            return false;
        }

        if (!attached_) {
            poller.update_channel(wakeup_channel_.get());
            attached_ = true;
        }

        return true;
    }

    void PollScheduler::detach(Poller &poller)
    {
        std::lock_guard lock(wakeup_mutex_);
        if (attached_ && wakeup_channel_) {
            poller.remove_channel(wakeup_channel_.get());
            attached_ = false;
        }
    }

    void PollScheduler::wakeup() noexcept
    {
        std::lock_guard lock(wakeup_mutex_);
        if (!wakeup_ || wakeup_pending_) {
            return;
        }

        const uint8_t byte = 1;
        for (;;) {
            const int n = socket::send_to(wakeup_->socket.native_handle(), wakeup_->address, &byte, sizeof(byte));
            if (n == 1) {
                wakeup_pending_ = true;
                return;
            }

            if (platform::ClassifyNativeError(socket::get_last_error()) == platform::NativeError::interrupted) {
                continue;
            }
            return;
        }
    }

    void PollScheduler::mark_busy() noexcept
    {
        busy_rounds_ = options_.busy_poll_rounds;
        idle_streak_ = 0;
    }

    void PollScheduler::reset_idle() noexcept
    {
        busy_rounds_ = 0;
        idle_streak_ = 0;
    }

    uint32_t PollScheduler::next_timeout_ms(timer::TimerManager *timer_manager, bool force_nonblocking) noexcept
    {
        if (force_nonblocking) {
            idle_streak_ = 0;
            return 0U;
        }

        if (busy_rounds_ > 0) {
            --busy_rounds_;
            return 0U;
        }

        const uint32_t shift = idle_streak_ < kMaxBackoffShift ? idle_streak_ : kMaxBackoffShift;
        const uint64_t raw_idle = static_cast<uint64_t>(options_.initial_idle_timeout_ms) << shift;
        const uint32_t idle_ms = raw_idle > options_.max_idle_timeout_ms ? options_.max_idle_timeout_ms : static_cast<uint32_t>(raw_idle);

        if (!timer_manager) {
            return idle_ms;
        }

        return timer_manager->get_poll_timeout_ms(idle_ms, options_.active_timer_cap_ms);
    }

    void PollScheduler::drain_wakeup_locked() noexcept
    {
        if (!wakeup_) {
            return;
        }

        uint8_t buffer[128];
        for (;;) {
            const int n = socket::recv_from(wakeup_->socket.native_handle(), buffer, sizeof(buffer));
            if (n >= 0) {
                continue;
            }
            if (platform::ClassifyNativeError(socket::get_last_error()) == platform::NativeError::interrupted) {
                continue;
            }
            break;
        }

        wakeup_pending_ = false;
    }

    bool PollScheduler::filter_events(std::vector<PollEvent> &events) noexcept
    {
        bool had_wakeup = false;
        std::lock_guard lock(wakeup_mutex_);
        const int wfd = wakeup_ ? wakeup_->socket.native_handle() : -1;

        if (wfd != -1 && !events.empty()) {
            auto out = events.begin();
            for (auto it = events.begin(); it != events.end(); ++it) {
                if (it->fd == wfd) {
                    had_wakeup = true;
                } else {
                    if (out != it) {
                        *out = *it;
                    }
                    ++out;
                }
            }

            if (had_wakeup) {
                events.erase(out, events.end());
                drain_wakeup_locked();
            }
        }

        return had_wakeup;
    }

    uint64_t PollScheduler::poll(Poller &poller, std::vector<PollEvent> &events, timer::TimerManager *timer_manager, bool force_nonblocking)
    {
        const uint32_t timeout_ms = next_timeout_ms(timer_manager, force_nonblocking);
        const uint64_t tm = poller.poll(timeout_ms, events);
        const bool had_wakeup = filter_events(events);
        if (!events.empty() || had_wakeup) {
            mark_busy();
        } else if (timeout_ms > 0 && idle_streak_ < kMaxBackoffShift) {
            ++idle_streak_;
        }

        return tm;
    }

    bool PollScheduler::is_wakeup_fd(int fd) const noexcept
    {
        std::lock_guard lock(wakeup_mutex_);
        if (!wakeup_) {
            return false;
        }
        return wakeup_->socket.valid() && fd == wakeup_->socket.native_handle();
    }

    bool PollScheduler::valid() const noexcept
    {
        std::lock_guard lock(wakeup_mutex_);
        if (!wakeup_) {
            return false;
        }
        return wakeup_->socket.valid();
    }
} // namespace yuan::net
