#pragma once

#include <string>
#include <string_view>
#include <utility>

namespace yuan::base
{

    inline void set_error(std::string *out, std::string_view msg)
    {
        if (out) {
            *out = std::string(msg);
        }
    }

    inline void set_error(std::string *out, std::string &&msg)
    {
        if (out) {
            *out = std::move(msg);
        }
    }

    inline void set_error(std::string *out, const std::string &msg)
    {
        if (out) {
            *out = msg;
        }
    }

    inline void set_error(std::string *out, const char *msg)
    {
        if (out) {
            *out = (msg != nullptr) ? msg : "";
        }
    }

} // namespace yuan::base
