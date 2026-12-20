#pragma once

#include "formatter.h"
#include "yuan/redis/sync_client.h"

#include <memory>
#include <string>
#include <vector>

namespace yredis {

struct ReplState {
    std::shared_ptr<yuan::redis::SyncRedisClient> client;
    yuan::redis::RedisOptions options;
    FormatStyle format_style = FormatStyle::pretty;
    bool connected = false;
    bool should_exit = false;
};

void repl_loop(ReplState &state);
void print_banner();
std::vector<std::string> tokenize(const std::string &line);

} // namespace yredis
