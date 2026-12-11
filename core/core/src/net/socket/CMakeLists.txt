cmake_minimum_required(VERSION 3.12)
project(CoreSocket)

add_library(CoreSocket
    inet_address.cpp
    socket_ops.cpp
    udp_socket.cpp)
target_compile_features(CoreSocket PUBLIC cxx_std_20)
target_include_directories(CoreSocket PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/../../../include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
if (WIN32)
    target_link_libraries(CoreSocket PUBLIC ws2_32)
endif()
