#ifndef __YUAN_NET_ACCEPTOR_DATAGRAM_ENDPOINT_H__
#define __YUAN_NET_ACCEPTOR_DATAGRAM_ENDPOINT_H__

#include "base/buffer/byte_buffer.h"

namespace yuan::timer
{
    class TimerManager;
}

namespace yuan::net
{
    class InetAddress;

    class DatagramEndpoint
    {
    public:
        virtual ~DatagramEndpoint() = default;

        virtual int send_datagram(const InetAddress &addr, const yuan::buffer::ByteBuffer &buff) = 0;
        virtual void request_write_event() = 0;
        virtual timer::TimerManager *endpoint_timer_manager() const = 0;
    };
} // namespace yuan::net

#endif
