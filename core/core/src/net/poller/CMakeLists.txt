cmake_minimum_required(VERSION 3.12)
project(CorePoller)

add_library(CorePoller
    poller.cpp
    poll_poller.cpp
    poll_scheduler.cpp
    select_poller.cpp
    epoll_poller.cpp
    kqueue_poller.cpp
    ../channel/channel.cpp)
target_compile_features(CorePoller PUBLIC cxx_std_20)
target_link_libraries(CorePoller PUBLIC CoreBase Logger)
target_link_libraries(CorePoller PRIVATE CoreSocket)
if (WIN32)
    target_link_libraries(CorePoller PUBLIC ws2_32)
endif()
target_include_directories(CorePoller PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/../../../include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
