cmake_minimum_required(VERSION 3.12)
project(TunnelProto)

option(YUAN_TUNNEL_ENABLE_OPENSSL "Build OpenSSL secure channel support" ON)

add_library(TunnelProto
    src/tunnel_error.cpp
    src/tunnel_frame.cpp
    src/tunnel_stream.cpp)
target_compile_features(TunnelProto PUBLIC cxx_std_20)
target_include_directories(TunnelProto PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

if (YUAN_TUNNEL_ENABLE_OPENSSL)
    get_filename_component(YUAN_TUNNEL_SERVER_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
    set(YUAN_TUNNEL_OPENSSL_ROOT "${YUAN_TUNNEL_SERVER_ROOT}/third_party/openssl-3.5.6" CACHE PATH
        "OpenSSL root used by TunnelProto")
    target_sources(TunnelProto PRIVATE src/secure_channel.cpp)
    target_compile_definitions(TunnelProto PUBLIC YUAN_TUNNEL_HAS_OPENSSL=1)
    target_include_directories(TunnelProto PUBLIC "${YUAN_TUNNEL_OPENSSL_ROOT}/include")
    target_link_directories(TunnelProto PUBLIC
        "${YUAN_TUNNEL_OPENSSL_ROOT}"
        "${YUAN_TUNNEL_OPENSSL_ROOT}/lib"
        "${YUAN_TUNNEL_OPENSSL_ROOT}/lib64")
    if (WIN32)
        target_link_libraries(TunnelProto PUBLIC ssl crypto ws2_32 crypt32)
    else()
        target_link_libraries(TunnelProto PUBLIC ssl crypto dl pthread)
    endif()
else()
    target_compile_definitions(TunnelProto PUBLIC YUAN_TUNNEL_HAS_OPENSSL=0)
endif()
