#ifndef __YUAN_NET_UDP_ACCEPTOR_H__
#define __YUAN_NET_UDP_ACCEPTOR_H__

#include "event/event_loop.h"
#include "net/acceptor/datagram_acceptor.h"
#include "net/acceptor/udp/udp_instance.h"
#include "net/socket/socket.h"

#include <memory>

namespace yuan::timer
{
    class TimerManager;
}

namespace yuan::net
{
    class UdpAcceptor final : public DatagramAcceptor
    {
    public:
        UdpAcceptor(Socket socket, timer::TimerManager *timerManager);
        ~UdpAcceptor() override;

        bool listen() override;
        void close() override;

        void set_udp_options(UdpConnectionOptions options) override
        {
            udp_options_ = options;
            if (instance_) {
                instance_->set_options(options);
            }
        }

        [[nodiscard]] UdpConnectionMetrics metrics() const override;

        void set_event_loop(EventLoop *loop) override;
        void set_connection_handler(std::shared_ptr<ConnectionHandler> connHandler) override;
        std::shared_ptr<ConnectionHandler> connection_handler() const override
        {
            return conn_handler_;
        }
        void set_ssl_module(std::shared_ptr<SSLModule> module) override
        {
            (void)module;
        }

        int send_datagram(const InetAddress &addr, const ::yuan::buffer::ByteBuffer &buff) override;
        void request_write_event() override;
        timer::TimerManager *endpoint_timer_manager() const override
        {
            return timer_manager_;
        }

        UdpInstance *get_udp_instance() const override
        {
            return instance_.get();
        }

        std::shared_ptr<Connection> connect_peer(const InetAddress &peer,
                                                 std::shared_ptr<ConnectionHandler> handler) override;

    private:
        void on_io_event(IoEvent revents);
        void on_read_event();
        void on_write_event();

        Socket socket_;
        FdWatch watch_;
        EventLoop *loop_ = nullptr;
        std::shared_ptr<ConnectionHandler> conn_handler_;
        timer::TimerManager *timer_manager_ = nullptr;
        UdpConnectionOptions udp_options_{};
        std::unique_ptr<UdpInstance> instance_;
    };
} // namespace yuan::net

#endif
