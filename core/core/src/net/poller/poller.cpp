#include "net/poller/poller.h"
#include "net/poller/epoll_poller.h"
#include "net/poller/kqueue_poller.h"
#include "net/poller/poll_poller.h"

namespace yuan::net
{
    std::unique_ptr<Poller> Poller::create_default()
    {
#if defined(__linux__)
        return std::make_unique<EpollPoller>();
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
        return std::make_unique<KQueuePoller>();
#else
        return std::make_unique<PollPoller>();
#endif
    }
}
