cmake_minimum_required(VERSION 3.12)
project(QuicProto)

option(YUAN_QUIC_ENABLE_NGTCP2 "Build the ngtcp2-backed QUIC adapter" OFF)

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
else()
    target_compile_definitions(QuicProto PUBLIC YUAN_QUIC_HAS_NGTCP2=0)
endif()
