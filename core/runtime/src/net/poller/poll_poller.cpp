#include "net/poller/poll_poller.h"

#include "base/platform.h"
#include "base/time.h"
#include "logger.h"

#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <poll.h>
#endif

namespace yuan::net
{
    namespace
    {
#ifdef _WIN32
        using NativePollFd = WSAPOLLFD;
        constexpr short READ_MASK = POLLRDNORM;
        constexpr short WRITE_MASK = POLLWRNORM;
        constexpr short REQUEST_MASK = READ_MASK | WRITE_MASK;
        constexpr short ERROR_MASK = POLLERR | POLLHUP | POLLNVAL;
#else
        using NativePollFd = struct pollfd;
        constexpr short READ_MASK = POLLIN;
        constexpr short WRITE_MASK = POLLOUT;
        constexpr short REQUEST_MASK = READ_MASK | WRITE_MASK;
        constexpr short ERROR_MASK = POLLERR | POLLHUP | POLLNVAL;
#ifdef POLLRDHUP
        constexpr short READ_HUP_MASK = POLLRDHUP;
#else
        constexpr short READ_HUP_MASK = 0;
#endif
#endif

        short to_poll_mask(IoEvent events) noexcept
        {
            short mask = 0;
            if (has_event(events, IoEvent::read)) {
                mask |= READ_MASK;
            }
            if (has_event(events, IoEvent::write)) {
                mask |= WRITE_MASK;
            }
            return static_cast<short>(mask & REQUEST_MASK);
        }
    } // namespace

    class PollPoller::HelperData
    {
    public:
        struct EntryMeta
        {
            IoEvent events = IoEvent::none;
            uint64_t generation = 0;
        };

        void erase_fd(int fd)
        {
            auto index_it = fd_indices_.find(fd);
            if (index_it == fd_indices_.end()) {
                return;
            }

            const std::size_t index = index_it->second;
            const std::size_t last_index = fds_.size() - 1;
            if (index != last_index) {
                fds_[index] = fds_[last_index];
                metas_[index] = metas_[last_index];
                fd_indices_[static_cast<int>(fds_[index].fd)] = index;
            }
            fds_.pop_back();
            metas_.pop_back();
            fd_indices_.erase(index_it);
        }

        std::vector<NativePollFd> fds_;
        std::vector<EntryMeta> metas_;
        std::unordered_map<int, std::size_t> fd_indices_;
        uint64_t consecutive_poll_failures_ = 0;
    };

    PollPoller::PollPoller()
        : data_(std::make_unique<HelperData>())
    {
    }

    PollPoller::~PollPoller() = default;

    bool PollPoller::init()
    {
        return true;
    }

    uint64_t PollPoller::poll(uint32_t timeout_ms, std::vector<PollEvent> &events)
    {
        if (data_->fds_.empty()) {
            return base::time::steady_now_ms();
        }

        int ret = -1;
#ifdef _WIN32
        ret = ::WSAPoll(data_->fds_.data(), static_cast<ULONG>(data_->fds_.size()), static_cast<INT>(timeout_ms));
#else
        do {
            ret = ::poll(data_->fds_.data(), static_cast<nfds_t>(data_->fds_.size()), static_cast<int>(timeout_ms));
        } while (ret < 0 && platform::ClassifyNativeError(platform::GetLastNativeError()) == platform::NativeError::interrupted);
#endif
        const uint64_t tm = base::time::steady_now_ms();
        if (ret < 0) {
            ++data_->consecutive_poll_failures_;
            const bool should_log = data_->consecutive_poll_failures_ == 1 ||
                                    data_->consecutive_poll_failures_ % 1024 == 0;
            if (should_log) {
#ifdef _WIN32
                LOG_WARN("poll poller failed, ret: {}, wsa_error: {}, fds: {}, consecutive_failures: {}",
                         ret, platform::GetLastNativeError(), data_->fds_.size(), data_->consecutive_poll_failures_);
#else
                LOG_WARN("poll poller failed, ret: {}, errno: {}, fds: {}, consecutive_failures: {}",
                         ret, platform::GetLastNativeError(), data_->fds_.size(), data_->consecutive_poll_failures_);
#endif
            }
            return tm;
        }
        data_->consecutive_poll_failures_ = 0;
        if (ret == 0) {
            return tm;
        }

        events.reserve(events.size() + static_cast<std::size_t>(ret));
        int remaining = ret;
        for (std::size_t i = 0; i < data_->fds_.size() && remaining > 0; ++i) {
            const auto revents = data_->fds_[i].revents;
            if (revents == 0) {
                continue;
            }
            --remaining;

            const auto &meta = data_->metas_[i];
            const int fd = static_cast<int>(data_->fds_[i].fd);
            const bool has_error = (revents & ERROR_MASK)
#ifndef _WIN32
                                   || (revents & READ_HUP_MASK)
#endif
                ;

            IoEvent ev = IoEvent::none;
            if (has_error) {
                ev |= meta.events & (IoEvent::read | IoEvent::write);
                if (!any_event(ev)) {
                    ev = IoEvent::read;
                }
            } else {
                if (revents & READ_MASK) {
                    ev |= IoEvent::read;
                }
                if (revents & WRITE_MASK) {
                    ev |= IoEvent::write;
                }
            }

            if (any_event(ev)) {
                events.push_back(PollEvent{ fd, ev, meta.generation });
            }
        }

        return tm;
    }

    void PollPoller::update(int fd, IoEvent events, uint64_t generation)
    {
        if (fd < 0) {
            return;
        }

        if (!any_event(events)) {
            remove(fd);
            return;
        }

        auto index_it = data_->fd_indices_.find(fd);
        if (index_it == data_->fd_indices_.end()) {
            NativePollFd pfd{};
            pfd.fd = static_cast<decltype(pfd.fd)>(fd);
            pfd.events = to_poll_mask(events);
            pfd.revents = 0;
            data_->fds_.push_back(pfd);
            data_->metas_.push_back(HelperData::EntryMeta{ events, generation });
            data_->fd_indices_[fd] = data_->fds_.size() - 1;
        } else {
            const std::size_t index = index_it->second;
            data_->metas_[index] = HelperData::EntryMeta{ events, generation };
            data_->fds_[index].events = to_poll_mask(events);
            data_->fds_[index].revents = 0;
        }
    }

    void PollPoller::remove(int fd)
    {
        data_->erase_fd(fd);
    }
} // namespace yuan::net
