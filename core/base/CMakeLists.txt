cmake_minimum_required(VERSION 3.16)
project(CoreBase)

add_library(CoreBase
    src/encoding/base64.cpp
    src/encoding/base128.cpp
    src/encoding/utf.cpp
    src/encoding/string_converter.cpp
    src/container/compressed_trie.cpp
    src/system/resource_usage.cpp
    src/thread/thread_pool.cpp
    src/eventbus/event_bus.cpp
)

target_compile_features(CoreBase PUBLIC cxx_std_20)
target_link_libraries(CoreBase PUBLIC Threads::Threads)
if (WIN32)
    target_link_libraries(CoreBase PUBLIC ws2_32 iphlpapi psapi)
endif()

target_include_directories(CoreBase PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
