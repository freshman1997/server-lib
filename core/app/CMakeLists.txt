cmake_minimum_required(VERSION 3.16)
project(CoreApp)

add_library(CoreApp
    src/runtime_context.cpp
    src/service_registry.cpp
    src/worker_plan.cpp
    src/endpoint_manager.cpp
    src/worker_supervisor.cpp
    src/application.cpp
    src/bootstrap.cpp
    src/metrics/resource_usage_reporter.cpp
)

target_compile_features(CoreApp PUBLIC cxx_std_20)
target_link_libraries(CoreApp PUBLIC CoreRuntime CoreBase Logger)
target_include_directories(CoreApp PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
