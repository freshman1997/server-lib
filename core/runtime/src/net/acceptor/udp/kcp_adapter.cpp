#include "net/acceptor/udp/kcp_adapter.h"

#include "base/time.h"
#include "net/connection/connection.h"
#include "timer/timer_manager.h"

#include <cassert>

namespace yuan::net
{
    namespace
    {
        constexpr std::size_t kKcpDecodeBufferSize = 1472;
    }

    KcpAdapter::KcpAdapter(uint32_t conv)
        : conv_(conv)
    {
    }

    KcpAdapter::~KcpAdapter()
    {
        on_release();
    }

    bool KcpAdapter::init(Connection *conn, timer::TimerManager *timerManager)
    {
        if (!conn || !timerManager) {
            return false;
        }
        conn_ = conn;
        kcp_ = ikcp_create(conv_, conn);
        if (!kcp_) {
            return false;
        }
        kcp_->output = &KcpAdapter::on_send;
        ikcp_wndsize(kcp_, 128, 128);
        ikcp_nodelay(kcp_, 1, 10, 1, 1);
        update_timer_ = timerManager->every(0, timerManager->get_time_unit(), [this]() {
            update();
        });
        return true;
    }

    int KcpAdapter::on_recv(yuan::buffer::ByteBuffer &buff)
    {
        if (!kcp_) {
            return -1;
        }
        int ret = ikcp_input(kcp_, buff.read_ptr(), static_cast<long>(buff.readable_bytes()));
        if (ret < 0) {
            return ret;
        }

        buff.clear();
        buff.ensure_writable(kKcpDecodeBufferSize);
        ret = ikcp_recv(kcp_, buff.write_ptr(), static_cast<int>(buff.writable_bytes()));
        if (ret < 0) {
            return ret;
        }

        buff.commit(static_cast<std::size_t>(ret));
        return ret;
    }

    int KcpAdapter::on_write(const yuan::buffer::ByteBuffer &buff)
    {
        if (!kcp_) {
            return -1;
        }
        return ikcp_send(kcp_, buff.read_ptr(), static_cast<int>(buff.readable_bytes()));
    }

    void KcpAdapter::on_release()
    {
        update_timer_.cancel();
        update_timer_.reset();
        if (kcp_) {
            ikcp_release(kcp_);
            kcp_ = nullptr;
        }
        conn_ = nullptr;
    }

    void KcpAdapter::update()
    {
        if (kcp_) {
            ikcp_update(kcp_, static_cast<uint32_t>(base::time::steady_now_ms()));
        }
    }

    int KcpAdapter::on_send(const char *buf, int len, ikcpcb *kcp, void *user)
    {
        (void)kcp;
        assert(user && len > 0);
        auto *conn = static_cast<Connection *>(user);
        conn->append_output(buf, static_cast<std::size_t>(len));
        conn->flush();
        return len;
    }
} // namespace yuan::net
