#ifndef YUAN_NET_TUNNEL_SECURE_CHANNEL_H
#define YUAN_NET_TUNNEL_SECURE_CHANNEL_H

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace yuan::net::tunnel {

enum class SecureChannelRole { client, server };

enum class ChannelIoStatus { ok, want_read, want_write, closed, error };

struct SecureChannelOptions {
    std::string trust_store;
    std::string certificate_file;
    std::string private_key_file;
    std::string server_name;
    bool verify_peer = true;
    bool require_client_certificate = false;
};

class SecureChannel {
public:
    virtual ~SecureChannel() = default;
    virtual bool initialize(int socket_fd, SecureChannelRole role,
                            const SecureChannelOptions &options, std::string *error = nullptr) = 0;
    virtual bool handshake(std::string *error = nullptr) = 0;
    virtual ChannelIoStatus handshake_step(std::string *error = nullptr) {
        return handshake(error) ? ChannelIoStatus::ok : ChannelIoStatus::error;
    }
    virtual int read(void *buffer, std::size_t size, std::string *error = nullptr) = 0;
    virtual int write(const void *buffer, std::size_t size, std::string *error = nullptr) = 0;
    virtual ChannelIoStatus read_nonblocking(void *buffer, std::size_t size, std::size_t &bytes_read,
                                             std::string *error = nullptr) {
        bytes_read = 0;
        const int n = read(buffer, size, error);
        if (n > 0) {
            bytes_read = static_cast<std::size_t>(n);
            return ChannelIoStatus::ok;
        }
        return n == 0 ? ChannelIoStatus::closed : ChannelIoStatus::error;
    }
    virtual ChannelIoStatus write_nonblocking(const void *buffer, std::size_t size, std::size_t &bytes_written,
                                              std::string *error = nullptr) {
        bytes_written = 0;
        const int n = write(buffer, size, error);
        if (n > 0) {
            bytes_written = static_cast<std::size_t>(n);
            return ChannelIoStatus::ok;
        }
        return n == 0 ? ChannelIoStatus::closed : ChannelIoStatus::error;
    }
    virtual bool has_pending_read() const noexcept { return false; }
    virtual bool peer_verified() const noexcept = 0;
    virtual std::string peer_identity() const = 0;
    virtual void close() noexcept = 0;
};

std::unique_ptr<SecureChannel> make_openssl_secure_channel();

} // namespace yuan::net::tunnel

#endif
