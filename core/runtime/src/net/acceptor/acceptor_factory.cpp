#include "net/acceptor/acceptor_factory.h"

#include "coroutine/runtime_view.h"
#include "net/acceptor/iocp_stream_acceptor.h"
#include "net/acceptor/tcp_acceptor.h"
#include "net/acceptor/udp_acceptor.h"
#include "net/runtime/network_runtime.h"

#include <utility>

namespace yuan::net
{
    std::unique_ptr<StreamAcceptor> create_stream_acceptor(Socket socket)
    {
        return std::make_unique<TcpAcceptor>(std::move(socket));
    }

    std::unique_ptr<StreamAcceptor> create_iocp_stream_acceptor(const std::string &host,
                                                                uint16_t port,
                                                                NetworkRuntime &runtime,
                                                                const ListenOptions &options)
    {
#ifdef _WIN32
        return std::make_unique<IocpStreamAcceptor>(host, port, runtime, options);
#else
        (void)host;
        (void)port;
        (void)runtime;
        (void)options;
        return nullptr;
#endif
    }

    std::unique_ptr<DatagramAcceptor> create_datagram_acceptor(Socket socket, yuan::timer::TimerManager *timer_manager)
    {
        return std::make_unique<UdpAcceptor>(std::move(socket), timer_manager);
    }

    std::unique_ptr<DatagramAcceptor> create_datagram_acceptor(Socket socket, coroutine::RuntimeView runtime)
    {
        auto tm = runtime.timer_manager();
        return std::make_unique<UdpAcceptor>(std::move(socket), tm ? &*tm : nullptr);
    }

    std::unique_ptr<DatagramAcceptor> create_datagram_acceptor(Socket socket, NetworkRuntime &runtime)
    {
        return std::make_unique<UdpAcceptor>(std::move(socket), &runtime.timer_manager());
    }
} // namespace yuan::net
