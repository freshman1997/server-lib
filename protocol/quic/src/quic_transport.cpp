#include "quic_transport.h"

#ifndef YUAN_QUIC_HAS_NGTCP2
#define YUAN_QUIC_HAS_NGTCP2 0
#endif
#ifndef YUAN_QUIC_HAS_OPENSSL_BACKEND
#define YUAN_QUIC_HAS_OPENSSL_BACKEND 0
#endif

#if YUAN_QUIC_HAS_NGTCP2
#include <ngtcp2/ngtcp2.h>
#endif

namespace yuan::net::quic {
namespace {
class Adapter final : public Transport {
public:
    bool configure(const Options &options, std::string *error) override {
        if (options.server_name.empty() || options.port == 0) { if (error) *error = "QUIC server name and port are required"; return false; }
        options_ = options; state_ = State::configured; return true;
    }
    bool connect(std::string *error) override {
#if YUAN_QUIC_HAS_NGTCP2
        // The socket/event-loop/crypto callbacks are intentionally implemented
        // in the next adapter step. Keeping this boundary separate prevents
        // QUIC internals from leaking into tunnel or product code.
        (void) error; state_ = State::connecting; return false;
#else
        if (error) *error = "ngtcp2 adapter is disabled"; state_ = State::failed; return false;
#endif
    }
    bool open_stream(uint64_t &, std::string *error) override { if (error) *error = "QUIC connection is not established"; return false; }
    bool write(uint64_t, const std::vector<uint8_t> &, std::string *error) override { if (error) *error = "QUIC connection is not established"; return false; }
    State state() const noexcept override { return state_; }
    Backend backend() const noexcept override {
#if YUAN_QUIC_HAS_OPENSSL_BACKEND
        return Backend::ngtcp2_openssl;
#elif YUAN_QUIC_HAS_NGTCP2
        return Backend::ngtcp2_core;
#else
        return Backend::none;
#endif
    }
    void close() noexcept override { state_ = State::disabled; }
private:
    Options options_;
    State state_ = State::disabled;
};
}

std::unique_ptr<Transport> make_transport() { return std::make_unique<Adapter>(); }
}
