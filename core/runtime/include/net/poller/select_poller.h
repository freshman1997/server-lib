#ifndef __YUAN_NET_POLLER_SELECT_POLLER_H__
#define __YUAN_NET_POLLER_SELECT_POLLER_H__

#include "net/poller/poller.h"

#include <memory>

namespace yuan::net
{
    class SelectPoller final : public Poller
    {
    public:
        SelectPoller();
        ~SelectPoller() override;

        bool init() override;
        uint64_t poll(uint32_t timeout_ms, std::vector<PollEvent> &events) override;
        void update(int fd, IoEvent events, uint64_t generation) override;
        void remove(int fd) override;

    private:
        class HelperData;
        std::unique_ptr<HelperData> data_;
    };
} // namespace yuan::net

#endif
