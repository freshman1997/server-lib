#include "formatter.h"

#include <cstdlib>
#include <sstream>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace yredis {
namespace {
bool terminal()
{
    if (std::getenv("NO_COLOR")) return false;
#ifdef _WIN32
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(STDOUT_FILENO) != 0;
#endif
}

std::string pretty(const yuan::redis::RedisValue &value, std::size_t depth)
{
    if (depth > 32) return "(too deeply nested)\n";
    if (value.is_null()) return std::string(ansi_gray()) + "(nil)\n" + ansi_reset();
    if (value.is_error()) return std::string(ansi_red()) + "(error) " + value.to_string() + "\n" + ansi_reset();
    if (value.is_array()) {
        std::ostringstream out;
        const auto *array = value.as_array();
        if (array->empty()) return std::string(ansi_gray()) + "(empty array)\n" + ansi_reset();
        for (std::size_t i = 0; i < array->size(); ++i) {
            out << (depth * 2) << std::string(depth * 2, ' ') << i + 1 << ") " << pretty((*array)[i], depth + 1);
        }
        return out.str();
    }
    if (value.is_map()) {
        std::ostringstream out;
        for (const auto &[key, item] : *value.as_map()) out << key.to_string() << " -> " << pretty(item, depth + 1);
        return out.str();
    }
    return value.to_string() + "\n";
}
}

const char *ansi_reset() { return terminal() ? "\033[0m" : ""; }
const char *ansi_bold() { return terminal() ? "\033[1m" : ""; }
const char *ansi_red() { return terminal() ? "\033[31m" : ""; }
const char *ansi_green() { return terminal() ? "\033[32m" : ""; }
const char *ansi_yellow() { return terminal() ? "\033[33m" : ""; }
const char *ansi_cyan() { return terminal() ? "\033[36m" : ""; }
const char *ansi_gray() { return terminal() ? "\033[90m" : ""; }
const char *ansi_magenta() { return terminal() ? "\033[35m" : ""; }

std::string format_value(const yuan::redis::RedisValue &value, FormatStyle style)
{
    if (style == FormatStyle::raw) return value.to_string() + "\n";
    return pretty(value, 0);
}

} // namespace yredis
