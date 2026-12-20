#ifndef __YUAN_NET_POLLER_H__
#define __YUAN_NET_POLLER_H__

#include <cstdint>
#include <memory>
#include <vector>

namespace yuan::net
{
    enum class IoEvent : uint32_t
    {
        none = 0,
        read = 1u << 0,
        write = 1u << 1,
        except = 1u << 2,
    };

    constexpr IoEvent operator|(IoEvent a, IoEvent b) noexcept
    {
        return static_cast<IoEvent>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
    }

    constexpr IoEvent operator&(IoEvent a, IoEvent b) noexcept
    {
        return static_cast<IoEvent>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
    }

    constexpr IoEvent operator~(IoEvent a) noexcept
    {
        return static_cast<IoEvent>(~static_cast<uint32_t>(a));
    }

    constexpr IoEvent &operator|=(IoEvent &a, IoEvent b) noexcept
    {
        a = a | b;
        return a;
    }

    constexpr IoEvent &operator&=(IoEvent &a, IoEvent b) noexcept
    {
        a = a & b;
        return a;
    }

    constexpr bool has_event(IoEvent mask, IoEvent flag) noexcept
    {
        return (mask & flag) != IoEvent::none;
    }

    constexpr bool any_event(IoEvent mask) noexcept
    {
        return mask != IoEvent::none;
    }

    struct PollEvent
    {
        int fd = -1;
        IoEvent revents = IoEvent::none;
        uint64_t generation = 0;
    };

    class Poller
    {
    public:
        static std::unique_ptr<Poller> create_default();

        virtual ~Poller() = default;

        virtual bool init() = 0;
        virtual uint64_t poll(uint32_t timeout_ms, std::vector<PollEvent> &events) = 0;
        virtual void update(int fd, IoEvent events, uint64_t generation) = 0;
        virtual void remove(int fd) = 0;
    };
} // namespace yuan::net

#endif
