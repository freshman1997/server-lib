#pragma once

#include "yuan/redis/value.h"

#include <string>

namespace yredis {

enum class FormatStyle { raw, pretty, json };
std::string format_value(const yuan::redis::RedisValue &value, FormatStyle style = FormatStyle::pretty);
const char *ansi_reset();
const char *ansi_bold();
const char *ansi_red();
const char *ansi_green();
const char *ansi_yellow();
const char *ansi_cyan();
const char *ansi_gray();
const char *ansi_magenta();

} // namespace yredis
