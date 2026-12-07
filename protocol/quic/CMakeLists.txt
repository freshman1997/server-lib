cmake_minimum_required(VERSION 3.12)
project(QuicProto)

option(YUAN_QUIC_ENABLE_NGTCP2 "Build the ngtcp2-backed QUIC adapter" OFF)
option(YUAN_QUIC_ENABLE_OPENSSL_BACKEND "Enable the ngtcp2 OpenSSL crypto backend" OFF)

add_library(QuicProto src/quic_transport.cpp)
target_compile_features(QuicProto PUBLIC cxx_std_20)
target_include_directories(QuicProto PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

if (YUAN_QUIC_ENABLE_NGTCP2)
    set(YUAN_NGTCP2_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../third_party/ngtcp2" CACHE PATH
        "ngtcp2 source tree")
    if (NOT EXISTS "${YUAN_NGTCP2_ROOT}/lib/includes/ngtcp2/ngtcp2.h")
        message(FATAL_ERROR "YUAN_QUIC_ENABLE_NGTCP2 requires third_party/ngtcp2")
    endif()
    target_compile_definitions(QuicProto PUBLIC YUAN_QUIC_HAS_NGTCP2=1)
    target_include_directories(QuicProto PUBLIC "${YUAN_NGTCP2_ROOT}/lib/includes")
    if (YUAN_QUIC_ENABLE_OPENSSL_BACKEND)
        find_package(OpenSSL 3.5 QUIET COMPONENTS SSL Crypto)
        if (NOT OpenSSL_FOUND)
            message(FATAL_ERROR "YUAN_QUIC_ENABLE_OPENSSL_BACKEND requires OpenSSL >= 3.5 with SSL and Crypto")
        endif()
        target_compile_definitions(QuicProto PUBLIC YUAN_QUIC_HAS_OPENSSL_BACKEND=1)
        target_link_libraries(QuicProto PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    else()
        target_compile_definitions(QuicProto PUBLIC YUAN_QUIC_HAS_OPENSSL_BACKEND=0)
    endif()
else()
    target_compile_definitions(QuicProto PUBLIC YUAN_QUIC_HAS_NGTCP2=0)
    target_compile_definitions(QuicProto PUBLIC YUAN_QUIC_HAS_OPENSSL_BACKEND=0)
endif()
