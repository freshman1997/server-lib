cmake_minimum_required(VERSION 3.12)
project(StunProto)

add_library(StunProto src/stun_message.cpp src/stun_probe.cpp)
target_compile_features(StunProto PUBLIC cxx_std_20)
target_include_directories(StunProto PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
if (WIN32)
    target_link_libraries(StunProto PUBLIC ws2_32)
endif()
