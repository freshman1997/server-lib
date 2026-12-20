#ifndef __YUAN_NET_ACCEPTOR_UDP_ADAPTER_H__
#define __YUAN_NET_ACCEPTOR_UDP_ADAPTER_H__

#include "base/buffer/byte_buffer.h"

namespace yuan::timer
{
    class TimerManager;
}

namespace yuan::net
{
    class Connection;

    class UdpAdapter
    {
    public:
        virtual ~UdpAdapter() = default;

        virtual bool init(Connection *conn, timer::TimerManager *timerManager) = 0;
        virtual int on_recv(yuan::buffer::ByteBuffer &buff) = 0;
        virtual int on_write(const yuan::buffer::ByteBuffer &buff) = 0;
        virtual void on_release() = 0;
    };
} // namespace yuan::net

#endif
