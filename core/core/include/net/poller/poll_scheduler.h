#ifndef __YUAN_NET_POLLER_POLL_SCHEDULER_H__
#define __YUAN_NET_POLLER_POLL_SCHEDULER_H__

#include "net/channel/channel.h"
#include "net/poller/poller.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace yuan::timer
{
    class TimerManager;
}

namespace yuan::net
{
    struct PollSchedulerOptions
    {
        uint32_t busy_poll_rounds = 2;
        uint32_t initial_idle_timeout_ms = 1;
        uint32_t max_idle_timeout_ms = 50;
        uint32_t active_timer_cap_ms = 50;
    };

    class PollScheduler
    {
    public:
        explicit PollScheduler(PollSchedulerOptions options = {});
        ~PollScheduler();

        PollScheduler(const PollScheduler &) = delete;
        PollScheduler &operator=(const PollScheduler &) = delete;

        bool init();
        // Detach from the poller before closing or destroying the scheduler.
        void close();

        bool attach(Poller &poller);
        void detach(Poller &poller);

        void wakeup() noexcept;
        void mark_busy() noexcept;
        void reset_idle() noexcept;

        uint32_t next_timeout_ms(timer::TimerManager *timer_manager = nullptr,
                                 bool force_nonblocking = false) noexcept;

        uint64_t poll(Poller &poller,
                      std::vector<PollEvent> &events,
                      timer::TimerManager *timer_manager = nullptr,
                      bool force_nonblocking = false);

        bool filter_events(std::vector<PollEvent> &events) noexcept;

        bool is_wakeup_fd(int fd) const noexcept;
        bool valid() const noexcept;

    private:
        struct WakeupImpl;
        void drain_wakeup_locked() noexcept;

        PollSchedulerOptions options_;
        mutable std::mutex wakeup_mutex_;
        std::unique_ptr<WakeupImpl> wakeup_;
        std::unique_ptr<Channel> wakeup_channel_;
        bool wakeup_pending_ = false;
        bool attached_ = false;
        uint32_t busy_rounds_ = 0;
        uint32_t idle_streak_ = 0;
    };
} // namespace yuan::net

#endif
