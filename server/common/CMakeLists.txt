cmake_minimum_required(VERSION 3.12)
project(ServerCommon)

add_library(ServerCommon
    src/server_runtime_host.cpp
)
target_compile_features(ServerCommon PUBLIC cxx_std_20)
target_link_libraries(ServerCommon PUBLIC CoreBase CoreRuntime CoreApp)
target_include_directories(ServerCommon PUBLIC
    "${CMAKE_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
