cmake_minimum_required(VERSION 3.16)
project(CoreRuntime)

add_library(CoreRuntime
    # Event loop
    src/event/event_loop.cpp

    # Timers
    src/timer/basic_timer.cpp
    src/timer/heap_timer_manager.cpp
    src/timer/timer_manager.cpp
    src/timer/timer_manager_factory.cpp
    src/timer/wheel_timer.cpp
    src/timer/wheel_timer_manager.cpp

    # Net - Socket
    src/net/socket/inet_address.cpp
    src/net/socket/socket.cpp
    src/net/socket/socket_ops.cpp
    src/net/socket/udp_socket.cpp

    # Net - Poller
    src/net/poller/poller.cpp
    src/net/poller/poll_poller.cpp
    src/net/poller/select_poller.cpp
    src/net/poller/epoll_poller.cpp
    src/net/poller/kqueue_poller.cpp

    # Net - IOCP
    src/net/iocp/iocp_accept.cpp
    src/net/iocp/iocp_completion_port.cpp
    src/net/iocp/iocp_connect.cpp
    src/net/iocp/iocp_dispatcher.cpp
    src/net/iocp/iocp_socket_context.cpp
    src/net/iocp/iocp_tcp_engine.cpp
    src/net/iocp/iocp_tcp_io.cpp

    # Net - Security
    src/net/security/openssl.cpp

    # Net - Connection / Acceptor / Connector
    src/net/connection/connection_factory.cpp
    src/net/connection/tcp_connection.cpp
    src/net/connection/udp_connection.cpp
    src/net/acceptor/acceptor_factory.cpp
    src/net/acceptor/iocp_stream_acceptor.cpp
    src/net/acceptor/tcp_acceptor.cpp
    src/net/acceptor/udp_acceptor.cpp
    src/net/acceptor/udp/kcp_adapter.cpp
    src/net/acceptor/udp/udp_instance.cpp
    src/net/connector/tcp_connector.cpp

    # Net - Runtime / Session / Async
    src/net/runtime/network_runtime.cpp
    src/net/session/kcp_client_session.cpp
    src/net/session/kcp_server_session.cpp
    src/net/async/sharded_async_listener.cpp
    src/net/async/iocp_sharded_async_listener.cpp
)

target_compile_features(CoreRuntime PUBLIC cxx_std_20)
target_compile_definitions(CoreRuntime PRIVATE
    YUAN_ENABLE_TCP_DIRECT_SEND=$<BOOL:${YUAN_ENABLE_TCP_DIRECT_SEND}>
    YUAN_ENABLE_IOCP_SEND_BATCH=$<BOOL:${YUAN_ENABLE_IOCP_SEND_BATCH}>
)

if (YUAN_ENABLE_TRACY)
    target_compile_definitions(CoreRuntime PUBLIC YUAN_ENABLE_TRACY=1)
    target_link_libraries(CoreRuntime PUBLIC Tracy::TracyClient)
endif()

if (UNIX OR APPLE)
    if (YUAN_GLOBAL_STATIC_LINK AND
        EXISTS "${YUAN_OPENSSL_ROOT}/lib/libssl.a" AND
        EXISTS "${YUAN_OPENSSL_ROOT}/lib/libcrypto.a")
        target_link_libraries(CoreRuntime PUBLIC
            CoreBase kcp
            "${YUAN_OPENSSL_ROOT}/lib/libssl.a"
            "${YUAN_OPENSSL_ROOT}/lib/libcrypto.a"
            dl -pthread Logger)
    else()
        target_link_directories(CoreRuntime PUBLIC "${YUAN_OPENSSL_ROOT}")
        target_link_libraries(CoreRuntime PUBLIC CoreBase kcp ssl crypto dl -pthread Logger)
    endif()
elseif (MINGW)
    if (EXISTS "${YUAN_OPENSSL_ROOT}/libssl.a" AND
        EXISTS "${YUAN_OPENSSL_ROOT}/libcrypto.a")
        target_link_libraries(CoreRuntime PUBLIC
            CoreBase
            kcp
            "${YUAN_OPENSSL_ROOT}/libssl.a"
            "${YUAN_OPENSSL_ROOT}/libcrypto.a"
            ws2_32
            crypt32
            Logger)
    else()
        target_link_libraries(CoreRuntime PUBLIC CoreBase kcp ssl crypto ws2_32 crypt32 Logger)
    endif()
elseif (WIN32)
    target_link_libraries(CoreRuntime PUBLIC CoreBase kcp libssl libcrypto ws2_32 crypt32 Logger)
endif()

target_include_directories(CoreRuntime PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/../../third_party/kcp>"
    "$<BUILD_INTERFACE:${YUAN_OPENSSL_ROOT}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
