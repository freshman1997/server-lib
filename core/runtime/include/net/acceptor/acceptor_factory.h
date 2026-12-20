#ifndef __YUAN_NET_ACCEPTOR_FACTORY_H__
#define __YUAN_NET_ACCEPTOR_FACTORY_H__

#include "net/socket/socket.h"

#include <cstdint>
#include <memory>
#include <string>

namespace yuan::timer
{
    class TimerManager;
}

namespace yuan::coroutine
{
    class RuntimeView;
}

namespace yuan::net
{
    struct ListenOptions;
    class StreamAcceptor;
    class DatagramAcceptor;
    class NetworkRuntime;

    std::unique_ptr<StreamAcceptor> create_stream_acceptor(Socket socket);
    std::unique_ptr<StreamAcceptor> create_iocp_stream_acceptor(const std::string &host,
                                                                uint16_t port,
                                                                NetworkRuntime &runtime,
                                                                const ListenOptions &options);
    std::unique_ptr<DatagramAcceptor> create_datagram_acceptor(Socket socket, yuan::timer::TimerManager *timer_manager);
    std::unique_ptr<DatagramAcceptor> create_datagram_acceptor(Socket socket, coroutine::RuntimeView runtime);
    std::unique_ptr<DatagramAcceptor> create_datagram_acceptor(Socket socket, NetworkRuntime &runtime);
} // namespace yuan::net

#endif
