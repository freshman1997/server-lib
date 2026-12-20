#include "repl.h"

#include <iostream>
#include <sstream>

namespace yredis {

std::vector<std::string> tokenize(const std::string &line)
{
    std::istringstream input(line);
    std::vector<std::string> result;
    std::string token;
    while (input >> token) result.push_back(std::move(token));
    return result;
}

void print_banner()
{
    std::cout << ansi_bold() << "yredis - Redis CLI Tool (yuan::redis)" << ansi_reset() << "\n";
}

void repl_loop(ReplState &state)
{
    std::string line;
    while (!state.should_exit && std::getline(std::cin, line)) {
        const auto tokens = tokenize(line);
        if (tokens.empty()) continue;
        if (tokens[0] == "quit" || tokens[0] == "exit") break;
        if (tokens[0] == "connect") {
            state.client = std::make_shared<yuan::redis::SyncRedisClient>(state.options);
            state.connected = state.client->connected();
            std::cout << (state.connected ? "Connected\n" : "Connection failed\n");
            continue;
        }
        if (!state.client || !state.connected) {
            std::cout << "Not connected. Use connect first.\n";
            continue;
        }
        std::vector<std::string> arguments(tokens.begin() + 1, tokens.end());
        const auto result = state.client->execute(tokens[0], std::move(arguments));
        if (!result) std::cout << ansi_red() << result.error().message << ansi_reset() << "\n";
        else std::cout << format_value(result.value(), state.format_style);
    }
}

} // namespace yredis
