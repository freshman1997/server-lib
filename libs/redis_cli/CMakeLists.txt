cmake_minimum_required(VERSION 3.12)
project(redis_cli)

set(REDIS_CLI_SRC
    src/value.cpp
    src/resp_codec.cpp
    src/async_client.cpp
    src/sync_client.cpp
    src/subscriber.cpp
    src/client_pool.cpp
)

add_library(redisCli ${REDIS_CLI_SRC})
target_link_libraries(redisCli PUBLIC CoreRuntime)
target_include_directories(redisCli
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_LIST_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
)
target_compile_features(redisCli PUBLIC cxx_std_20)

if (YUAN_BUILD_TESTS)
    add_executable(redisCliParsingTest ./test/TestRedisParsing.cpp)
    target_link_libraries(redisCliParsingTest PUBLIC redisCli)
    add_test(NAME redis_cli_parsing COMMAND redisCliParsingTest)

    add_executable(redisCliCommandsTest ./test/TestRedisCommands.cpp)
    target_link_libraries(redisCliCommandsTest PUBLIC redisCli)
    add_test(NAME redis_cli_commands COMMAND redisCliCommandsTest)

    add_executable(redisCliE2ETest ./test/TestRedisE2E.cpp)
    target_link_libraries(redisCliE2ETest PUBLIC redisCli)
    add_test(NAME redis_cli_e2e COMMAND redisCliE2ETest)

    add_executable(redisCliStressTest ./test/TestRedisStress.cpp)
    target_link_libraries(redisCliStressTest PUBLIC redisCli)
    if (WIN32)
        target_link_libraries(redisCliStressTest PUBLIC psapi)
    endif()
    add_test(NAME redis_cli_stress COMMAND redisCliStressTest)
endif()

option(YREDIS_BUILD_CLI "Build the yredis CLI tool" ON)
if (YREDIS_BUILD_CLI)
    add_subdirectory(cli)
endif()

