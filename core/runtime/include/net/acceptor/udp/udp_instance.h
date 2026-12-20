#ifndef __YUAN_NET_UDP_INSTANCE_H__
#define __YUAN_NET_UDP_INSTANCE_H__

#include "base/buffer/byte_buffer.h"
#include "net/connection/udp_connection.h"
#include "net/socket/inet_address.h"
#include "timer/timer_manager.h"

#include <deque>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace yuan::net
{
    class DatagramEndpoint;
    class EventLoop;
    class ConnectionHandler;

    inline constexpr std::size_t UDP_DATA_LIMIT = 1472;

    enum class UdpAdapterType
    {
        none = 0,
        kcp = 1,
    };

    enum class UdpMode
    {
        normal = 0,
        broadcast = 1,
        multicast = 2,
    };

    class UdpInstance
    {
    public:
        explicit UdpInstance(DatagramEndpoint *endpoint = nullptr);
        ~UdpInstance();

        UdpInstance(const UdpInstance &) = delete;
        UdpInstance &operator=(const UdpInstance &) = delete;

        std::shared_ptr<UdpConnection> get_or_create_peer(const InetAddress &address, bool *is_new = nullptr);
        void dispatch_datagram(const InetAddress &address,
                               ::yuan::buffer::ByteBuffer packet,
                               const std::shared_ptr<ConnectionHandler> &handler,
                               EventLoop *loop);
        void flush_pending_writes();
        int send_to_peer(const InetAddress &address, const ::yuan::buffer::ByteBuffer &buff);

        void account_read(std::size_t bytes);
        void account_drop(std::size_t bytes);
        void account_send(std::size_t bytes);
        void account_send_error();
        void account_receive_error();

        [[nodiscard]] UdpConnectionMetrics metrics() const;

        void set_options(UdpConnectionOptions options)
        {
            options_ = options;
            if (options_.max_datagram_size == 0) {
                options_.max_datagram_size = UDP_DATA_LIMIT;
            }
        }

        [[nodiscard]] const UdpConnectionOptions &options() const noexcept
        {
            return options_;
        }

        void remove_connection(const InetAddress &address);

        void set_endpoint(DatagramEndpoint *endpoint)
        {
            endpoint_ = endpoint;
        }

        DatagramEndpoint *endpoint() const noexcept
        {
            return endpoint_;
        }

        timer::TimerManager *get_timer_manager() const;

        void request_write(const InetAddress &address);
        bool has_pending_writes() const noexcept
        {
            return !pending_write_addrs_.empty();
        }

        bool is_closing() const noexcept
        {
            return is_closing_;
        }

        void set_adapter_type(UdpAdapterType type) noexcept
        {
            adapter_type_ = type;
        }

    private:
        bool is_closing_ = false;
        UdpAdapterType adapter_type_ = UdpAdapterType::none;
        DatagramEndpoint *endpoint_ = nullptr;
        UdpConnectionOptions options_{};
        UdpConnectionMetrics metrics_{};
        std::unordered_map<InetAddress, std::shared_ptr<UdpConnection>> conns_;
        std::deque<InetAddress> pending_write_addrs_;
        std::unordered_set<InetAddress> pending_write_set_;
    };
} // namespace yuan::net

#endif
