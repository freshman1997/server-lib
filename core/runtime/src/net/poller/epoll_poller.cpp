#ifdef __linux__
#include "net/poller/epoll_poller.h"

#include "base/platform.h"
#include "base/time.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <sys/epoll.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace yuan::net
{
    class EpollPoller::HelperData
    {
    public:
        static constexpr std::size_t kDirectFdLimit = 65536;

        HelperData() = default;
        ~HelperData()
        {
            if (epoll_fd_ != -1) {
                ::close(epoll_fd_);
            }
        }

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

        bool set_watched(int fd, IoEvent events)
        {
            const auto idx = static_cast<std::size_t>(fd);
            if (idx < kDirectFdLimit) {
                if (idx >= watched_direct_.size()) {
                    watched_direct_.resize(idx + 1, IoEvent::none);
                }
                const bool existed = any_event(watched_direct_[idx]);
                watched_direct_[idx] = events;
                return existed;
            }
            const auto [it, inserted] = watched_overflow_.insert_or_assign(fd, events);
            (void)it;
            return !inserted;
        }

        bool erase_watched(int fd) noexcept
        {
            if (fd < 0) {
                return false;
            }
            const auto idx = static_cast<std::size_t>(fd);
            if (idx < kDirectFdLimit) {
                if (idx < watched_direct_.size() && any_event(watched_direct_[idx])) {
                    watched_direct_[idx] = IoEvent::none;
                    return true;
                }
                return false;
            }
            return watched_overflow_.erase(fd) > 0;
        }

        int epoll_fd_ = -1;
        std::vector<IoEvent> watched_direct_;
        std::unordered_map<int, IoEvent> watched_overflow_;
        std::vector<struct epoll_event> epoll_events_;
    };

    namespace
    {
        uint64_t encode_token(int fd, uint64_t generation) noexcept
        {
            return (generation << 32) | static_cast<uint32_t>(fd);
        }

        int decode_fd(uint64_t token) noexcept
        {
            return static_cast<int>(token & 0xffffffffULL);
        }

        uint64_t decode_generation(uint64_t token) noexcept
        {
            return token >> 32;
        }
    } // namespace

    EpollPoller::EpollPoller()
        : data_(std::make_unique<HelperData>())
    {
        data_->epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
        data_->epoll_events_.resize(64);
    }

    EpollPoller::~EpollPoller() = default;

    bool EpollPoller::init()
    {
        return data_->epoll_fd_ != -1;
    }

    uint64_t EpollPoller::poll(uint32_t timeout_ms, std::vector<PollEvent> &events)
    {
        int nevent = -1;
        do {
            nevent = ::epoll_wait(data_->epoll_fd_, data_->epoll_events_.data(),
                                  static_cast<int>(data_->epoll_events_.size()), static_cast<int>(timeout_ms));
        } while (nevent < 0 && platform::ClassifyNativeError(platform::GetLastNativeError()) == platform::NativeError::interrupted);

        const uint64_t tm = base::time::steady_now_ms();
        if (nevent <= 0) {
            return tm;
        }

        events.reserve(events.size() + static_cast<std::size_t>(nevent));
        for (int i = 0; i < nevent; ++i) {
            IoEvent ev = IoEvent::none;
            const uint32_t native_events = data_->epoll_events_[i].events;
            const uint64_t token = data_->epoll_events_[i].data.u64;
            const int fd = decode_fd(token);

            if (native_events & (EPOLLERR | EPOLLHUP | EPOLLRDHUP)) {
                const IoEvent watched = data_->find_watched(fd);
                ev |= (any_event(watched) ? watched : IoEvent::read) & (IoEvent::read | IoEvent::write);
                if (!any_event(ev)) {
                    ev = IoEvent::read;
                }
            } else if (native_events & EPOLLIN) {
                ev |= IoEvent::read;
            }

            if (native_events & EPOLLOUT) {
                ev |= IoEvent::write;
            }

            if (any_event(ev)) {
                events.push_back(PollEvent{ fd, ev, decode_generation(token) });
            }
        }

        if (nevent == static_cast<int>(data_->epoll_events_.size()) &&
            static_cast<int>(data_->epoll_events_.size()) < MAX_EVENT) {
            const auto next_size = data_->epoll_events_.size() * 2;
            data_->epoll_events_.resize(next_size >= static_cast<std::size_t>(MAX_EVENT) ? static_cast<std::size_t>(MAX_EVENT) : next_size);
        }

        return tm;
    }

    void EpollPoller::update(int fd, IoEvent events, uint64_t generation)
    {
        if (fd < 0) {
            return;
        }
        if (!any_event(events)) {
            remove(fd);
            return;
        }

        const bool existed = data_->set_watched(fd, events);
        const int op = existed ? EPOLL_CTL_MOD : EPOLL_CTL_ADD;
        ctl(op, fd, events, generation);
    }

    void EpollPoller::remove(int fd)
    {
        if (data_->erase_watched(fd)) {
            ctl(EPOLL_CTL_DEL, fd, IoEvent::none, 0);
        }
    }

    void EpollPoller::ctl(int op, int fd, IoEvent events, uint64_t generation)
    {
        if (op == EPOLL_CTL_DEL) {
            (void)::epoll_ctl(data_->epoll_fd_, op, fd, nullptr);
            return;
        }

        struct epoll_event event{};
        event.events = EPOLLET | EPOLLRDHUP;
        if (has_event(events, IoEvent::read)) {
            event.events |= EPOLLIN | EPOLLERR | EPOLLHUP;
        }
        if (has_event(events, IoEvent::write)) {
            event.events |= EPOLLOUT;
        }
        event.data.u64 = encode_token(fd, generation);
        (void)::epoll_ctl(data_->epoll_fd_, op, fd, &event);
    }
} // namespace yuan::net
#endif
