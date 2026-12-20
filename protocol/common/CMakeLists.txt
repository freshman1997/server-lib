cmake_minimum_required(VERSION 3.16)
project(ProtocolCommon)

add_library(ProtocolCommon
    src/protocol_server_host.cpp
    src/stream_relay.cpp
)

target_compile_features(ProtocolCommon PUBLIC cxx_std_20)
target_link_libraries(ProtocolCommon PUBLIC CoreRuntime)
target_include_directories(ProtocolCommon
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
