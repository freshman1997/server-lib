cmake_minimum_required(VERSION 3.12)
project(CoreThread)

find_package(Threads REQUIRED)

add_library(CoreThread
    thread_pool.cpp)
target_compile_features(CoreThread PUBLIC cxx_std_20)
target_link_libraries(CoreThread PUBLIC Logger Threads::Threads)
target_include_directories(CoreThread PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/../../include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
