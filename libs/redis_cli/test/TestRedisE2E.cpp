#include "yuan/redis/sync_client.h"

#include <cstdlib>
#include <iostream>

int main()
{
    yuan::redis::RedisOptions options;
    if (const char *host = std::getenv("REDIS_HOST")) options.host = host;
    if (const char *port = std::getenv("REDIS_PORT")) options.port = static_cast<std::uint16_t>(std::atoi(port));
    options.command_timeout_ms = 1000;

    try {
        yuan::redis::SyncRedisClient client(options);
        const auto result = client.ping();
        if (!result) {
            std::cout << "Redis e2e skipped: " << result.error().message << '\n';
            return 0;
        }
        if (result.value().is_error()) {
            std::cerr << "Redis PING returned an error\n";
            return 1;
        }
        client.close();
    } catch (const std::exception &error) {
        std::cout << "Redis e2e skipped: " << error.what() << '\n';
    }
    return 0;
}
