#ifndef __YUAN_NET_POLLER_EPOLL_POLLER_H__
#define __YUAN_NET_POLLER_EPOLL_POLLER_H__

#include "net/poller/poller.h"

#include <memory>

namespace yuan::net
{
    class EpollPoller final : public Poller
    {
        static constexpr int MAX_EVENT = 4096;

    public:
        EpollPoller();
        ~EpollPoller() override;

        bool init() override;
        uint64_t poll(uint32_t timeout_ms, std::vector<PollEvent> &events) override;
        void update(int fd, IoEvent events, uint64_t generation) override;
        void remove(int fd) override;

    private:
        void ctl(int op, int fd, IoEvent events, uint64_t generation);

        class HelperData;
        std::unique_ptr<HelperData> data_;
    };
} // namespace yuan::net

#endif
