#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace yuan::redis {

struct RedisOptions {
    std::string host = "localhost";
    std::uint16_t port = 6379;
    std::string username;
    std::string password;
    int database = 0;
    std::uint32_t connect_timeout_ms = 5000;
    std::uint32_t command_timeout_ms = 0;
    std::size_t max_response_bytes = 16 * 1024 * 1024;
    std::size_t max_pubsub_pending_messages = 65536;
    std::string name;
    bool reconnect = true;
    std::uint32_t max_reconnect_retries = 3;
    std::uint32_t reconnect_delay_ms = 100;
};

} // namespace yuan::redis
