#ifndef __YUAN_NET_ACCEPTOR_DATAGRAM_ACCEPTOR_H__
#define __YUAN_NET_ACCEPTOR_DATAGRAM_ACCEPTOR_H__

#include "net/acceptor/acceptor.h"
#include "net/acceptor/datagram_endpoint.h"
#include "net/connection/udp_connection.h"

#include <memory>

namespace yuan::net
{
    class UdpInstance;
    class InetAddress;

    class DatagramAcceptor : public Acceptor, public DatagramEndpoint
    {
    public:
        ~DatagramAcceptor() override = default;

        virtual UdpInstance *get_udp_instance() const = 0;
        virtual void set_udp_options(UdpConnectionOptions options) = 0;
        [[nodiscard]] virtual UdpConnectionMetrics metrics() const = 0;
        virtual std::shared_ptr<Connection> connect_peer(const InetAddress &peer,
                                                         std::shared_ptr<ConnectionHandler> handler) = 0;
    };
} // namespace yuan::net

#endif
