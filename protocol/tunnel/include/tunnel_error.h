#ifndef YUAN_NET_TUNNEL_ERROR_H
#define YUAN_NET_TUNNEL_ERROR_H

#include <cstdint>
#include <string>
#include <string_view>

namespace yuan::net::tunnel {

enum class ErrorCode : uint32_t {
    ok = 0,
    invalid_argument = 1,
    io_error = 2,
    eof = 3,
    timeout = 4,
    tls_handshake_failed = 5,
    tls_verify_failed = 6,
    frame_too_large = 7,
    frame_malformed = 8,
    auth_failed = 9,
    unauthorized = 10,
    session_not_found = 11,
    device_offline = 12,
    route_unavailable = 13,
    stream_limit_exceeded = 14,
    quota_exceeded = 15,
    target_connect_failed = 16,
    transport_unavailable = 17,
    internal_error = 18,
};

struct TunnelError {
    ErrorCode code = ErrorCode::ok;
    std::string message;

    bool ok() const noexcept { return code == ErrorCode::ok; }
    explicit operator bool() const noexcept { return !ok(); }
    std::string to_string() const;
};

class ErrorUtils {
public:
    ErrorUtils() = delete;

    static const char *code_name(ErrorCode code) noexcept;
    static ErrorCode parse_code(std::string_view name) noexcept;
    static TunnelError make(ErrorCode code, std::string message = {});
    static void assign(TunnelError *out, ErrorCode code, std::string message);
};

} // namespace yuan::net::tunnel

#endif
