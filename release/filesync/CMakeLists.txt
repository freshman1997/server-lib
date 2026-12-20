cmake_minimum_required(VERSION 3.12)
project(release_filesync)

find_package(Threads REQUIRED)

set(RELEASE_FILESYNC_OUTPUT_DIR "${CMAKE_BINARY_DIR}/release/filesync")

set(FILESYNC_SOURCES filesync_peer.cpp filesync_transfer.cpp filesync_delta.cpp filesync_digest.cpp filesync_config.cpp filesync_scan.cpp filesync_protocol.cpp)
add_executable(release_filesync_server ${FILESYNC_SOURCES})
target_compile_features(release_filesync_server PUBLIC cxx_std_20)
target_compile_definitions(release_filesync_server PRIVATE FILESYNC_DEFAULT_CONFIG="server_config.json")
target_include_directories(release_filesync_server PUBLIC
    "${CMAKE_SOURCE_DIR}/third_party/json/include"
    "${CMAKE_SOURCE_DIR}/core/runtime/include"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(release_filesync_server PUBLIC CoreRuntime)
if (WIN32)
    target_link_libraries(release_filesync_server PUBLIC ws2_32)
else()
    target_link_libraries(release_filesync_server PUBLIC Threads::Threads)
endif()
if (YUAN_GLOBAL_STATIC_LINK AND UNIX AND NOT APPLE)
    target_link_options(release_filesync_server PRIVATE "-static" "-static-libgcc" "-static-libstdc++")
endif()
set_target_properties(release_filesync_server PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${RELEASE_FILESYNC_OUTPUT_DIR}"
)

add_executable(release_filesync_client ${FILESYNC_SOURCES})
target_compile_features(release_filesync_client PUBLIC cxx_std_20)
target_compile_definitions(release_filesync_client PRIVATE FILESYNC_DEFAULT_CONFIG="client_config.json")
target_include_directories(release_filesync_client PUBLIC
    "${CMAKE_SOURCE_DIR}/third_party/json/include"
    "${CMAKE_SOURCE_DIR}/core/runtime/include"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(release_filesync_client PUBLIC CoreRuntime)
if (WIN32)
    target_link_libraries(release_filesync_client PUBLIC ws2_32)
else()
    target_link_libraries(release_filesync_client PUBLIC Threads::Threads)
endif()
if (YUAN_GLOBAL_STATIC_LINK AND UNIX AND NOT APPLE)
    target_link_options(release_filesync_client PRIVATE "-static" "-static-libgcc" "-static-libstdc++")
endif()
set_target_properties(release_filesync_client PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${RELEASE_FILESYNC_OUTPUT_DIR}"
)

add_executable(release_filesync_tests filesync_tests.cpp filesync_transfer.cpp filesync_delta.cpp filesync_digest.cpp filesync_config.cpp filesync_scan.cpp filesync_protocol.cpp)
target_compile_features(release_filesync_tests PUBLIC cxx_std_20)
target_include_directories(release_filesync_tests PUBLIC
    "${CMAKE_SOURCE_DIR}/third_party/json/include"
    "${CMAKE_SOURCE_DIR}/core/runtime/include"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
target_link_libraries(release_filesync_tests PUBLIC CoreRuntime)
if (WIN32)
    target_link_libraries(release_filesync_tests PUBLIC ws2_32)
else()
    target_link_libraries(release_filesync_tests PUBLIC Threads::Threads)
endif()
set_target_properties(release_filesync_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${RELEASE_FILESYNC_OUTPUT_DIR}"
)

if(BUILD_TESTING)
    add_test(NAME release_filesync_unit COMMAND release_filesync_tests)
    if(WIN32)
        find_program(FILESYNC_POWERSHELL NAMES pwsh powershell REQUIRED)
        add_test(
            NAME release_filesync_many_tree_e2e
            COMMAND "${FILESYNC_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass
                    -File "${CMAKE_CURRENT_SOURCE_DIR}/filesync_many_tree_e2e.ps1"
                    -ServerExe $<TARGET_FILE:release_filesync_server>
                    -ClientExe $<TARGET_FILE:release_filesync_client>
        )
        set_tests_properties(release_filesync_many_tree_e2e PROPERTIES TIMEOUT 150)
    endif()
endif()

add_custom_command(
    TARGET release_filesync_client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/client_config.json"
            "${RELEASE_FILESYNC_OUTPUT_DIR}/client_config.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/server_config.json"
            "${RELEASE_FILESYNC_OUTPUT_DIR}/server_config.json"
    COMMENT "Copy release filesync default configs"
)

add_custom_command(
    TARGET release_filesync_server POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/client_config.json"
            "${RELEASE_FILESYNC_OUTPUT_DIR}/client_config.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/server_config.json"
            "${RELEASE_FILESYNC_OUTPUT_DIR}/server_config.json"
    COMMENT "Copy release filesync default configs"
)
