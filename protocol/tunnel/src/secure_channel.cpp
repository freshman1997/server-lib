#include "secure_channel.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <memory>
#include <climits>

namespace yuan::net::tunnel {
namespace {
void set_error(std::string *error, const char *message) { if (error) *error = message; }

class OpenSslSecureChannel final : public SecureChannel {
public:
    ~OpenSslSecureChannel() override { close(); }

    bool initialize(int socket_fd, SecureChannelRole role,
                    const SecureChannelOptions &options, std::string *error) override {
        close();
        OPENSSL_init_ssl(0, nullptr);
        const SSL_METHOD *method = role == SecureChannelRole::server
            ? TLS_server_method() : TLS_client_method();
        ctx_.reset(SSL_CTX_new(method));
        if (!ctx_) { set_error(error, "SSL_CTX_new failed"); return false; }
        if (SSL_CTX_set_min_proto_version(ctx_.get(), TLS1_2_VERSION) != 1) {
            set_error(error, "failed to require TLS 1.2"); return false;
        }

        if (role == SecureChannelRole::server) {
            if (options.certificate_file.empty() || options.private_key_file.empty() ||
                SSL_CTX_use_certificate_file(ctx_.get(), options.certificate_file.c_str(), SSL_FILETYPE_PEM) != 1 ||
                SSL_CTX_use_PrivateKey_file(ctx_.get(), options.private_key_file.c_str(), SSL_FILETYPE_PEM) != 1 ||
                SSL_CTX_check_private_key(ctx_.get()) != 1) {
                set_error(error, "server certificate initialization failed"); return false;
            }
            if (options.verify_peer && (!options.trust_store.empty() || options.require_client_certificate)) {
                SSL_CTX_set_verify(ctx_.get(), options.require_client_certificate
                    ? SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT : SSL_VERIFY_PEER, nullptr);
                const bool loaded = options.trust_store.empty()
                    ? SSL_CTX_set_default_verify_paths(ctx_.get()) == 1
                    : SSL_CTX_load_verify_locations(ctx_.get(), options.trust_store.c_str(), nullptr) == 1;
                if (!loaded) { set_error(error, "server TLS trust store initialization failed"); return false; }
            }
        } else if (options.verify_peer) {
            SSL_CTX_set_verify(ctx_.get(), SSL_VERIFY_PEER, nullptr);
            const bool loaded = options.trust_store.empty()
                ? SSL_CTX_set_default_verify_paths(ctx_.get()) == 1
                : SSL_CTX_load_verify_locations(ctx_.get(), options.trust_store.c_str(), nullptr) == 1;
            if (!loaded) { set_error(error, "TLS trust store initialization failed"); return false; }
        } else {
            SSL_CTX_set_verify(ctx_.get(), SSL_VERIFY_NONE, nullptr);
        }

        ssl_.reset(SSL_new(ctx_.get()));
        if (!ssl_ || SSL_set_fd(ssl_.get(), socket_fd) != 1) {
            set_error(error, "SSL socket initialization failed"); return false;
        }
        if (role == SecureChannelRole::server) SSL_set_accept_state(ssl_.get());
        else {
            SSL_set_connect_state(ssl_.get());
            if (!options.server_name.empty()) {
                SSL_set_tlsext_host_name(ssl_.get(), options.server_name.c_str());
                if (options.verify_peer && X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl_.get()), options.server_name.c_str(), 0) != 1) {
                    set_error(error, "TLS hostname verification initialization failed"); return false;
                }
            }
        }
        role_ = role;
        verify_peer_ = options.verify_peer;
        return true;
    }

    bool handshake(std::string *error) override {
        if (!ssl_) { set_error(error, "TLS channel is not initialized"); return false; }
        if (SSL_do_handshake(ssl_.get()) != 1) { set_error(error, "TLS handshake failed"); return false; }
        if (role_ == SecureChannelRole::client && verify_peer_ && SSL_get_verify_result(ssl_.get()) != X509_V_OK) {
            set_error(error, "TLS peer certificate verification failed"); return false;
        }
        verified_ = !verify_peer_ || SSL_get_verify_result(ssl_.get()) == X509_V_OK;
        return true;
    }

    int read(void *buffer, std::size_t size, std::string *error) override { return io(false, buffer, size, error); }
    int write(const void *buffer, std::size_t size, std::string *error) override {
        return io(true, const_cast<void *>(buffer), size, error);
    }
    bool peer_verified() const noexcept override { return verified_; }
    std::string peer_identity() const override {
        if (!ssl_) return {};
        X509 *cert = SSL_get1_peer_certificate(ssl_.get());
        if (!cert) return {};
        char subject[512]{};
        X509_NAME_oneline(X509_get_subject_name(cert), subject, sizeof(subject));
        X509_free(cert);
        return subject;
    }
    void close() noexcept override { ssl_.reset(); ctx_.reset(); verified_ = false; verify_peer_ = true; }

private:
    int io(bool writing, void *buffer, std::size_t size, std::string *error) {
        if (!ssl_ || size > static_cast<std::size_t>(INT_MAX)) { set_error(error, "invalid TLS I/O state"); return -1; }
        const int result = writing ? SSL_write(ssl_.get(), buffer, static_cast<int>(size))
                                   : SSL_read(ssl_.get(), buffer, static_cast<int>(size));
        if (result <= 0) set_error(error, writing ? "TLS write failed" : "TLS read failed");
        return result;
    }
    struct CtxDeleter { void operator()(SSL_CTX *p) const noexcept { if (p) SSL_CTX_free(p); } };
    struct SslDeleter { void operator()(SSL *p) const noexcept { if (p) SSL_free(p); } };
    std::unique_ptr<SSL_CTX, CtxDeleter> ctx_;
    std::unique_ptr<SSL, SslDeleter> ssl_;
    SecureChannelRole role_ = SecureChannelRole::client;
    bool verified_ = false;
    bool verify_peer_ = true;
};
}

std::unique_ptr<SecureChannel> make_openssl_secure_channel() {
    return std::make_unique<OpenSslSecureChannel>();
}
}
