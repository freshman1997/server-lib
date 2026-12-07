cmake_minimum_required(VERSION 3.12)
project(UdpSocketProto)

add_library(UdpSocketProto
    "${CMAKE_CURRENT_LIST_DIR}/../../core/core/src/net/socket/inet_address.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../core/core/src/net/socket/udp_socket.cpp")
target_compile_features(UdpSocketProto PUBLIC cxx_std_20)
target_include_directories(UdpSocketProto PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/../../core/core/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
if (WIN32)
    target_link_libraries(UdpSocketProto PUBLIC ws2_32)
endif()

option(YUAN_UDP_SOCKET_BUILD_TESTS "Build UdpSocketProto tests" OFF)
if (YUAN_UDP_SOCKET_BUILD_TESTS)
    add_executable(udp_socket_loopback_test test/udp_socket_loopback_test.cpp)
    target_link_libraries(udp_socket_loopback_test PRIVATE UdpSocketProto)
    add_test(NAME udp_socket_loopback_test COMMAND udp_socket_loopback_test)
endif()
