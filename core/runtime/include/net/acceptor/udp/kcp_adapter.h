#ifndef __YUAN_NET_ACCEPTOR_UDP_KCP_ADAPTER_H__
#define __YUAN_NET_ACCEPTOR_UDP_KCP_ADAPTER_H__

#include "ikcp.h"
#include "net/acceptor/udp/adapter.h"
#include "timer/timer_handle.h"

#include <cstdint>

namespace yuan::net
{
    class KcpAdapter final : public UdpAdapter
    {
    public:
        explicit KcpAdapter(uint32_t conv = 0x23fedacd);
        ~KcpAdapter() override;

        KcpAdapter(const KcpAdapter &) = delete;
        KcpAdapter &operator=(const KcpAdapter &) = delete;

        bool init(Connection *conn, timer::TimerManager *timerManager) override;
        int on_recv(yuan::buffer::ByteBuffer &buff) override;
        int on_write(const yuan::buffer::ByteBuffer &buff) override;
        void on_release() override;

        void update();

        static int on_send(const char *buf, int len, ikcpcb *kcp, void *user);

    private:
        uint32_t conv_ = 0x23fedacd;
        ikcpcb *kcp_ = nullptr;
        Connection *conn_ = nullptr;
        timer::TimerHandle update_timer_;
    };
} // namespace yuan::net

#endif
