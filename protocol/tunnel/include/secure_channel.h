#ifndef YUAN_NET_TUNNEL_SECURE_CHANNEL_H
#define YUAN_NET_TUNNEL_SECURE_CHANNEL_H

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>

namespace yuan::net::tunnel {

enum class SecureChannelRole { client, server };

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
    virtual int read(void *buffer, std::size_t size, std::string *error = nullptr) = 0;
    virtual int write(const void *buffer, std::size_t size, std::string *error = nullptr) = 0;
    virtual bool peer_verified() const noexcept = 0;
    virtual std::string peer_identity() const = 0;
    virtual void close() noexcept = 0;
};

std::unique_ptr<SecureChannel> make_openssl_secure_channel();

} // namespace yuan::net::tunnel

#endif
