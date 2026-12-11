#include "quic_internal.h"

namespace yuan::net::quic
{

    std::unique_ptr<Transport> make_transport()
    {
        return std::make_unique<ClientTransport>();
    }

    std::unique_ptr<Server> make_server()
    {
#if YUAN_QUIC_BACKEND_READY
        return std::make_unique<SingleServer>();
#else
        return {};
#endif
    }

    std::unique_ptr<ServerEndpoint> make_server_endpoint()
    {
#if YUAN_QUIC_BACKEND_READY
        return std::make_unique<MultiServerEndpoint>();
#else
        return {};
#endif
    }

} // namespace yuan::net::quic
