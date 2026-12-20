#ifndef __YUAN_NET_TCP_CONNECTOR_H__
#define __YUAN_NET_TCP_CONNECTOR_H__

#include "net/connector/connector.h"
#include "net/handler/connection_handler.h"

#include <memory>

namespace yuan::net
{
    class TcpConnector final : public Connector
    {
    public:
        class ConnectAttemptHandler;

        TcpConnector();
        ~TcpConnector() override;

        bool connect(const InetAddress &address, int timeout = 10 * 1000, int retryCount = 3) override;

        void set_data(timer::TimerManager *timerManager,
                      std::shared_ptr<ConnectorHandler> connectorHandler,
                      EventLoop *eventLoop) override;

        void set_ssl_module(std::shared_ptr<SSLModule> module) override;

        int get_retry_count() const override;

        void cancel() override;

        void on_connect_timeout();

    private:
        class TcpConnectorData;
        std::shared_ptr<TcpConnectorData> data_;
    };
} // namespace yuan::net

#endif
