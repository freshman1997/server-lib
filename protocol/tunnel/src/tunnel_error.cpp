#include "tunnel_error.h"

#include <utility>

namespace yuan::net::tunnel
{

    std::string TunnelError::to_string() const
    {
        const char *name = ErrorUtils::code_name(code);
        if (message.empty()) {
            return name;
        }
        return std::string(name) + ": " + message;
    }

    const char *ErrorUtils::code_name(ErrorCode code) noexcept
    {
        switch (code) {
            case ErrorCode::ok:
                return "ok";
            case ErrorCode::invalid_argument:
                return "invalid_argument";
            case ErrorCode::io_error:
                return "io_error";
            case ErrorCode::eof:
                return "eof";
            case ErrorCode::timeout:
                return "timeout";
            case ErrorCode::tls_handshake_failed:
                return "tls_handshake_failed";
            case ErrorCode::tls_verify_failed:
                return "tls_verify_failed";
            case ErrorCode::frame_too_large:
                return "frame_too_large";
            case ErrorCode::frame_malformed:
                return "frame_malformed";
            case ErrorCode::auth_failed:
                return "auth_failed";
            case ErrorCode::unauthorized:
                return "unauthorized";
            case ErrorCode::session_not_found:
                return "session_not_found";
            case ErrorCode::device_offline:
                return "device_offline";
            case ErrorCode::route_unavailable:
                return "route_unavailable";
            case ErrorCode::stream_limit_exceeded:
                return "stream_limit_exceeded";
            case ErrorCode::quota_exceeded:
                return "quota_exceeded";
            case ErrorCode::target_connect_failed:
                return "target_connect_failed";
            case ErrorCode::transport_unavailable:
                return "transport_unavailable";
            case ErrorCode::internal_error:
                return "internal_error";
        }
        return "internal_error";
    }

    ErrorCode ErrorUtils::parse_code(std::string_view name) noexcept
    {
        if (name == "ok")
            return ErrorCode::ok;
        if (name == "invalid_argument")
            return ErrorCode::invalid_argument;
        if (name == "io_error")
            return ErrorCode::io_error;
        if (name == "eof")
            return ErrorCode::eof;
        if (name == "timeout")
            return ErrorCode::timeout;
        if (name == "tls_handshake_failed")
            return ErrorCode::tls_handshake_failed;
        if (name == "tls_verify_failed")
            return ErrorCode::tls_verify_failed;
        if (name == "frame_too_large")
            return ErrorCode::frame_too_large;
        if (name == "frame_malformed")
            return ErrorCode::frame_malformed;
        if (name == "auth_failed")
            return ErrorCode::auth_failed;
        if (name == "unauthorized")
            return ErrorCode::unauthorized;
        if (name == "session_not_found")
            return ErrorCode::session_not_found;
        if (name == "device_offline")
            return ErrorCode::device_offline;
        if (name == "route_unavailable")
            return ErrorCode::route_unavailable;
        if (name == "stream_limit_exceeded")
            return ErrorCode::stream_limit_exceeded;
        if (name == "quota_exceeded")
            return ErrorCode::quota_exceeded;
        if (name == "target_connect_failed")
            return ErrorCode::target_connect_failed;
        if (name == "transport_unavailable")
            return ErrorCode::transport_unavailable;
        return ErrorCode::internal_error;
    }

    TunnelError ErrorUtils::make(ErrorCode code, std::string message)
    {
        return TunnelError{code, std::move(message)};
    }

    void ErrorUtils::assign(TunnelError *out, ErrorCode code, std::string message)
    {
        if (out) {
            out->code = code;
            out->message = std::move(message);
        }
    }

} // namespace yuan::net::tunnel
