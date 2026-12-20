#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#include "net/poller/kqueue_poller.h"

#include "base/platform.h"
#include "base/time.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <signal.h>
#include <sys/event.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace yuan::net
{
    class KQueuePoller::HelperData
    {
    public:
        static constexpr std::size_t kDirectFdLimit = 65536;

        IoEvent find_watched(int fd) const noexcept
        {
            if (fd < 0) {
                return IoEvent::none;
            }
            const auto idx = static_cast<std::size_t>(fd);
            if (idx < watched_direct_.size()) {
                return watched_direct_[idx];
            }
            if (idx >= kDirectFdLimit && !watched_overflow_.empty()) {
                const auto it = watched_overflow_.find(fd);
                if (it != watched_overflow_.end()) {
                    return it->second;
                }
            }
            return IoEvent::none;
        }

        IoEvent set_watched(int fd, IoEvent events)
        {
            const auto idx = static_cast<std::size_t>(fd);
            if (idx < kDirectFdLimit) {
                if (idx >= watched_direct_.size()) {
                    watched_direct_.resize(idx + 1, IoEvent::none);
                }
                const IoEvent prev = watched_direct_[idx];
                watched_direct_[idx] = events;
                return prev;
            }
            auto it = watched_overflow_.find(fd);
            const IoEvent prev = it != watched_overflow_.end() ? it->second : IoEvent::none;
            watched_overflow_[fd] = events;
            return prev;
        }

        IoEvent erase_watched(int fd) noexcept
        {
            if (fd < 0) {
                return IoEvent::none;
            }
            const auto idx = static_cast<std::size_t>(fd);
            if (idx < kDirectFdLimit) {
                if (idx < watched_direct_.size()) {
                    const IoEvent prev = watched_direct_[idx];
                    watched_direct_[idx] = IoEvent::none;
                    return prev;
                }
                return IoEvent::none;
            }
            auto it = watched_overflow_.find(fd);
            if (it == watched_overflow_.end()) {
                return IoEvent::none;
            }
            const IoEvent prev = it->second;
            watched_overflow_.erase(it);
            return prev;
        }

        void begin_merge_batch()
        {
            ++merge_stamp_;
            if (merge_stamp_ == 0) {
                std::fill(merge_stamps_.begin(), merge_stamps_.end(), 0u);
                merge_stamp_ = 1;
            }
            if (!merge_overflow_.empty()) {
                merge_overflow_.clear();
            }
        }

        void append_merged_event(std::vector<PollEvent> &events, int fd, IoEvent ev, uint64_t generation)
        {
            if (fd >= 0 && static_cast<std::size_t>(fd) < kDirectFdLimit) {
                const auto idx = static_cast<std::size_t>(fd);
                if (idx >= merge_stamps_.size()) {
                    merge_stamps_.resize(idx + 1, 0u);
                    merge_slots_.resize(idx + 1, 0u);
                }
                if (merge_stamps_[idx] != merge_stamp_) {
                    merge_stamps_[idx] = merge_stamp_;
                    merge_slots_[idx] = events.size();
                    events.push_back(PollEvent{ fd, ev, generation });
                } else {
                    auto &pe = events[merge_slots_[idx]];
                    pe.generation = generation;
                    pe.revents |= ev;
                }
                return;
            }

            const auto found = merge_overflow_.find(fd);
            if (found == merge_overflow_.end()) {
                merge_overflow_.emplace(fd, events.size());
                events.push_back(PollEvent{ fd, ev, generation });
                return;
            }
            auto &pe = events[found->second];
            pe.generation = generation;
            pe.revents |= ev;
        }

        int kqueuefd_ = -1;
        std::vector<IoEvent> watched_direct_;
        std::unordered_map<int, IoEvent> watched_overflow_;
        std::vector<struct kevent> kqueue_events_;
        std::vector<uint32_t> merge_stamps_;
        std::vector<std::size_t> merge_slots_;
        uint32_t merge_stamp_ = 0;
        std::unordered_map<int, std::size_t> merge_overflow_;
    };

    namespace
    {
        uintptr_t encode_kqueue_token(int fd, uint64_t generation) noexcept
        {
            return (static_cast<uintptr_t>(generation) << 32) | static_cast<uint32_t>(fd);
        }

        int decode_kqueue_fd(uintptr_t token) noexcept
        {
            return static_cast<int>(token & 0xffffffffULL);
        }

        uint64_t decode_kqueue_generation(uintptr_t token) noexcept
        {
            return static_cast<uint64_t>(token >> 32);
        }
    } // namespace

    KQueuePoller::KQueuePoller()
        : data_(std::make_unique<HelperData>())
    {
        signal(SIGPIPE, SIG_IGN);
        data_->kqueuefd_ = ::kqueue();
        data_->kqueue_events_.resize(64);
    }

    KQueuePoller::~KQueuePoller()
    {
        if (data_->kqueuefd_ != -1) {
            ::close(data_->kqueuefd_);
        }
    }

    bool KQueuePoller::init()
    {
        return data_->kqueuefd_ != -1;
    }

    uint64_t KQueuePoller::poll(uint32_t timeout_ms, std::vector<PollEvent> &events)
    {
        timespec time{};
        time.tv_sec = static_cast<time_t>(timeout_ms / 1000);
        time.tv_nsec = static_cast<long>((timeout_ms % 1000) * 1000 * 1000);

        int count = -1;
        do {
            count = ::kevent(data_->kqueuefd_,
                             nullptr,
                             0,
                             data_->kqueue_events_.data(),
                             static_cast<int>(data_->kqueue_events_.size()),
                             &time);
        } while (count < 0 && platform::ClassifyNativeError(platform::GetLastNativeError()) == platform::NativeError::interrupted);
        const uint64_t tm = base::time::steady_now_ms();
        if (count <= 0) {
            return tm;
        }

        events.reserve(events.size() + static_cast<std::size_t>(count));
        data_->begin_merge_batch();

        for (int i = 0; i < count; ++i) {
            IoEvent ev = IoEvent::none;
            const auto &event = data_->kqueue_events_[i];
            const uintptr_t token = reinterpret_cast<uintptr_t>(event.udata);
            const int fd = decode_kqueue_fd(token);

            if (event.flags & (EV_EOF | EV_ERROR)) {
                const IoEvent watched = data_->find_watched(fd);
                ev |= (any_event(watched) ? watched : IoEvent::read) & (IoEvent::read | IoEvent::write);
                if (!any_event(ev)) {
                    ev = IoEvent::read;
                }
            }
            if (event.filter == EVFILT_READ) {
                ev |= IoEvent::read;
            }
            if (event.filter == EVFILT_WRITE) {
                ev |= IoEvent::write;
            }

            if (any_event(ev)) {
                data_->append_merged_event(events, fd, ev, decode_kqueue_generation(token));
            }
        }

        if (count == static_cast<int>(data_->kqueue_events_.size()) &&
            static_cast<int>(data_->kqueue_events_.size()) < MAX_EVENT) {
            const auto next_size = data_->kqueue_events_.size() * 2;
            data_->kqueue_events_.resize(next_size >= static_cast<std::size_t>(MAX_EVENT) ? static_cast<std::size_t>(MAX_EVENT) : next_size);
        }

        return tm;
    }

    void KQueuePoller::update(int fd, IoEvent events, uint64_t generation)
    {
        if (fd < 0) {
            return;
        }
        if (!any_event(events)) {
            remove(fd);
            return;
        }

        const IoEvent prev_events = data_->set_watched(fd, events);
        const uintptr_t token = encode_kqueue_token(fd, generation);

        struct kevent kevents[2];
        int count = 0;
        if (has_event(events, IoEvent::read)) {
            EV_SET(&kevents[count++], fd, EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, reinterpret_cast<void *>(token));
        } else if (has_event(prev_events, IoEvent::read)) {
            EV_SET(&kevents[count++], fd, EVFILT_READ, EV_DELETE, 0, 0, nullptr);
        }

        if (has_event(events, IoEvent::write)) {
            EV_SET(&kevents[count++], fd, EVFILT_WRITE, EV_ADD | EV_ENABLE, 0, 0, reinterpret_cast<void *>(token));
        } else if (has_event(prev_events, IoEvent::write)) {
            EV_SET(&kevents[count++], fd, EVFILT_WRITE, EV_DELETE, 0, 0, nullptr);
        }

        if (count > 0) {
            (void)::kevent(data_->kqueuefd_, kevents, count, nullptr, 0, nullptr);
        }
    }

    void KQueuePoller::remove(int fd)
    {
        const IoEvent prev_events = data_->erase_watched(fd);
        if (!any_event(prev_events)) {
            return;
        }
        struct kevent kevents[2];
        int count = 0;
        if (has_event(prev_events, IoEvent::read)) {
            EV_SET(&kevents[count++], fd, EVFILT_READ, EV_DELETE, 0, 0, nullptr);
        }
        if (has_event(prev_events, IoEvent::write)) {
            EV_SET(&kevents[count++], fd, EVFILT_WRITE, EV_DELETE, 0, 0, nullptr);
        }
        if (count > 0) {
            (void)::kevent(data_->kqueuefd_, kevents, count, nullptr, 0, nullptr);
        }
    }
} // namespace yuan::net
#endif
