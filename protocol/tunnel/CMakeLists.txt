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

    set(_YUAN_BUNDLED_OPENSSL_READY FALSE)
    if (EXISTS "${YUAN_TUNNEL_OPENSSL_ROOT}/include/openssl/ssl.h" AND
        (EXISTS "${YUAN_TUNNEL_OPENSSL_ROOT}/libssl.a" OR
         EXISTS "${YUAN_TUNNEL_OPENSSL_ROOT}/lib/libssl.a" OR
         EXISTS "${YUAN_TUNNEL_OPENSSL_ROOT}/lib64/libssl.a" OR
         EXISTS "${YUAN_TUNNEL_OPENSSL_ROOT}/lib/libssl.dylib" OR
         EXISTS "${YUAN_TUNNEL_OPENSSL_ROOT}/lib/libssl.so" OR
         EXISTS "${YUAN_TUNNEL_OPENSSL_ROOT}/lib64/libssl.so" OR
         EXISTS "${YUAN_TUNNEL_OPENSSL_ROOT}/lib/libssl.dll.a"))
        set(_YUAN_BUNDLED_OPENSSL_READY TRUE)
    endif()

    if (_YUAN_BUNDLED_OPENSSL_READY)
        target_include_directories(TunnelProto PUBLIC "${YUAN_TUNNEL_OPENSSL_ROOT}/include")
        target_link_directories(TunnelProto PUBLIC
            "${YUAN_TUNNEL_OPENSSL_ROOT}"
            "${YUAN_TUNNEL_OPENSSL_ROOT}/lib"
            "${YUAN_TUNNEL_OPENSSL_ROOT}/lib64")
        if (WIN32)
            target_link_libraries(TunnelProto PUBLIC ssl crypto ws2_32 crypt32)
        elseif (APPLE)
            find_package(Threads REQUIRED)
            target_link_libraries(TunnelProto PUBLIC ssl crypto Threads::Threads)
        else()
            target_link_libraries(TunnelProto PUBLIC ssl crypto dl pthread)
        endif()
    else()
        if (APPLE)
            list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/openssl@3" "/usr/local/opt/openssl@3")
        endif()
        find_package(OpenSSL REQUIRED)
        target_link_libraries(TunnelProto PUBLIC OpenSSL::SSL OpenSSL::Crypto)
        if (WIN32)
            target_link_libraries(TunnelProto PUBLIC ws2_32 crypt32)
        elseif (APPLE)
            find_package(Threads REQUIRED)
            target_link_libraries(TunnelProto PUBLIC Threads::Threads)
        else()
            target_link_libraries(TunnelProto PUBLIC dl pthread)
        endif()
    endif()
else()
    target_compile_definitions(TunnelProto PUBLIC YUAN_TUNNEL_HAS_OPENSSL=0)
endif()
