#include "secure_channel.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#else
#include <unistd.h>
#endif

#include <climits>
#include <cstdlib>
#include <memory>

namespace yuan::net::tunnel
{
    namespace
    {
        void set_error(std::string *error, const char *message)
        {
            if (error)
                *error = message;
        }

        void set_ssl_error(std::string *error, const char *prefix, SSL *ssl)
        {
            if (!error)
                return;
            std::string msg = prefix;
            if (ssl) {
                const long verify_res = SSL_get_verify_result(ssl);
                if (verify_res != X509_V_OK) {
                    msg += ": ";
                    msg += X509_verify_cert_error_string(verify_res);
                    *error = std::move(msg);
                    return;
                }
            }
            const unsigned long err = ERR_get_error();
            if (err != 0) {
                char buf[256]{};
                ERR_error_string_n(err, buf, sizeof(buf));
                msg += ": ";
                msg += buf;
            }
            *error = std::move(msg);
        }

        bool load_system_ca_store(SSL_CTX *ctx)
        {
            bool loaded = SSL_CTX_set_default_verify_paths(ctx) == 1;
#ifdef _WIN32
            HCERTSTORE sys_store = CertOpenSystemStoreA(0, "ROOT");
            if (sys_store) {
                X509_STORE *x509_store = SSL_CTX_get_cert_store(ctx);
                PCCERT_CONTEXT cert_ctx = nullptr;
                std::size_t added = 0;
                while ((cert_ctx = CertEnumCertificatesInStore(sys_store, cert_ctx)) != nullptr) {
                    const unsigned char *der = cert_ctx->pbCertEncoded;
                    X509 *x509 = d2i_X509(nullptr, &der, static_cast<long>(cert_ctx->cbCertEncoded));
                    if (x509) {
                        if (x509_store && X509_STORE_add_cert(x509_store, x509) == 1) {
                            ++added;
                        }
                        X509_free(x509);
                    }
                }
                CertCloseStore(sys_store, 0);
                if (added > 0)
                    loaded = true;
            }
#else
            const char *env_file = std::getenv("SSL_CERT_FILE");
            const char *env_dir = std::getenv("SSL_CERT_DIR");
            const bool has_env_override = (env_file && env_file[0] != '\0') || (env_dir && env_dir[0] != '\0');
            if (!has_env_override) {
                static constexpr const char *kSystemCaFiles[] = {
                    "/etc/ssl/certs/ca-certificates.crt",
                    "/etc/pki/tls/certs/ca-bundle.crt",
                    "/etc/ssl/ca-bundle.pem",
                    "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
                    "/etc/ssl/cert.pem",
                };
                bool file_loaded = false;
                for (const char *path : kSystemCaFiles) {
                    if (::access(path, R_OK) == 0 && SSL_CTX_load_verify_locations(ctx, path, nullptr) == 1) {
                        file_loaded = true;
                        loaded = true;
                        break;
                    }
                }
                if (!file_loaded && ::access("/etc/ssl/certs", R_OK | X_OK) == 0 &&
                    SSL_CTX_load_verify_locations(ctx, nullptr, "/etc/ssl/certs") == 1) {
                    loaded = true;
                }
                ERR_clear_error();
            }
#endif
            return loaded;
        }

        class OpenSslSecureChannel final : public SecureChannel
        {
        public:
            ~OpenSslSecureChannel() override { close(); }

            bool initialize(int socket_fd, SecureChannelRole role, const SecureChannelOptions &options,
                            std::string *error) override
            {
                close();
                OPENSSL_init_ssl(0, nullptr);
                const SSL_METHOD *method =
                    role == SecureChannelRole::server ? TLS_server_method() : TLS_client_method();
                ctx_.reset(SSL_CTX_new(method));
                if (!ctx_) {
                    set_error(error, "SSL_CTX_new failed");
                    return false;
                }
                if (SSL_CTX_set_min_proto_version(ctx_.get(), TLS1_2_VERSION) != 1) {
                    set_error(error, "failed to require TLS 1.2");
                    return false;
                }

                if (role == SecureChannelRole::server) {
                    if (options.certificate_file.empty() || options.private_key_file.empty() ||
                        SSL_CTX_use_certificate_file(ctx_.get(), options.certificate_file.c_str(), SSL_FILETYPE_PEM) !=
                            1 ||
                        SSL_CTX_use_PrivateKey_file(ctx_.get(), options.private_key_file.c_str(), SSL_FILETYPE_PEM) !=
                            1 ||
                        SSL_CTX_check_private_key(ctx_.get()) != 1) {
                        set_error(error, "server certificate initialization failed");
                        return false;
                    }
                    if (options.verify_peer && (!options.trust_store.empty() || options.require_client_certificate)) {
                        SSL_CTX_set_verify(ctx_.get(),
                                           options.require_client_certificate
                                               ? SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT
                                               : SSL_VERIFY_PEER,
                                           nullptr);
                        const bool loaded =
                            options.trust_store.empty()
                                ? load_system_ca_store(ctx_.get())
                                : SSL_CTX_load_verify_locations(ctx_.get(), options.trust_store.c_str(), nullptr) == 1;
                        if (!loaded) {
                            set_error(error, "server TLS trust store initialization failed");
                            return false;
                        }
                    }
                } else if (options.verify_peer) {
                    SSL_CTX_set_verify(ctx_.get(), SSL_VERIFY_PEER, nullptr);
                    const bool loaded =
                        options.trust_store.empty()
                            ? load_system_ca_store(ctx_.get())
                            : SSL_CTX_load_verify_locations(ctx_.get(), options.trust_store.c_str(), nullptr) == 1;
                    if (!loaded) {
                        set_error(error, "TLS trust store initialization failed");
                        return false;
                    }
                } else {
                    SSL_CTX_set_verify(ctx_.get(), SSL_VERIFY_NONE, nullptr);
                }

                ssl_.reset(SSL_new(ctx_.get()));
                if (!ssl_ || SSL_set_fd(ssl_.get(), socket_fd) != 1) {
                    set_error(error, "SSL socket initialization failed");
                    return false;
                }
                SSL_set_mode(ssl_.get(), SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
                if (role == SecureChannelRole::server)
                    SSL_set_accept_state(ssl_.get());
                else {
                    SSL_set_connect_state(ssl_.get());
                    if (!options.server_name.empty()) {
                        SSL_set_tlsext_host_name(ssl_.get(), options.server_name.c_str());
                        if (options.verify_peer && X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl_.get()),
                                                                               options.server_name.c_str(), 0) != 1) {
                            set_error(error, "TLS hostname verification initialization failed");
                            return false;
                        }
                    }
                }
                role_ = role;
                verify_peer_ = options.verify_peer;
                return true;
            }

            bool handshake(std::string *error) override
            {
                if (!ssl_) {
                    set_error(error, "TLS channel is not initialized");
                    return false;
                }
                if (SSL_do_handshake(ssl_.get()) != 1) {
                    set_ssl_error(error, "TLS handshake failed", ssl_.get());
                    return false;
                }
                if (role_ == SecureChannelRole::client && verify_peer_ &&
                    SSL_get_verify_result(ssl_.get()) != X509_V_OK) {
                    set_ssl_error(error, "TLS peer certificate verification failed", ssl_.get());
                    return false;
                }
                verified_ = !verify_peer_ || SSL_get_verify_result(ssl_.get()) == X509_V_OK;
                return true;
            }

            ChannelIoStatus handshake_step(std::string *error) override
            {
                if (!ssl_) {
                    set_error(error, "TLS channel is not initialized");
                    return ChannelIoStatus::error;
                }
                // SSL_get_error requires a clean thread-local error queue. A poller
                // thread may have just handled a TLS failure on a different connection.
                ERR_clear_error();
                const int rc = SSL_do_handshake(ssl_.get());
                if (rc == 1) {
                    if (role_ == SecureChannelRole::client && verify_peer_ &&
                        SSL_get_verify_result(ssl_.get()) != X509_V_OK) {
                        set_ssl_error(error, "TLS peer certificate verification failed", ssl_.get());
                        return ChannelIoStatus::error;
                    }
                    verified_ = !verify_peer_ || SSL_get_verify_result(ssl_.get()) == X509_V_OK;
                    return ChannelIoStatus::ok;
                }
                const int ssl_err = SSL_get_error(ssl_.get(), rc);
                if (ssl_err == SSL_ERROR_WANT_READ)
                    return ChannelIoStatus::want_read;
                if (ssl_err == SSL_ERROR_WANT_WRITE)
                    return ChannelIoStatus::want_write;
                if (ssl_err == SSL_ERROR_ZERO_RETURN || rc == 0)
                    return ChannelIoStatus::closed;
                set_ssl_error(error, "TLS handshake failed", ssl_.get());
                return ChannelIoStatus::error;
            }

            int read(void *buffer, std::size_t size, std::string *error) override
            {
                return io(false, buffer, size, error);
            }
            int write(const void *buffer, std::size_t size, std::string *error) override
            {
                return io(true, const_cast<void *>(buffer), size, error);
            }

            ChannelIoStatus read_nonblocking(void *buffer, std::size_t size, std::size_t &bytes_read,
                                             std::string *error) override
            {
                bytes_read = 0;
                if (!ssl_ || size > static_cast<std::size_t>(INT_MAX)) {
                    set_error(error, "invalid TLS I/O state");
                    return ChannelIoStatus::error;
                }
                ERR_clear_error();
                const int rc = SSL_read(ssl_.get(), buffer, static_cast<int>(size));
                if (rc > 0) {
                    bytes_read = static_cast<std::size_t>(rc);
                    return ChannelIoStatus::ok;
                }
                const int ssl_err = SSL_get_error(ssl_.get(), rc);
                if (ssl_err == SSL_ERROR_WANT_READ)
                    return ChannelIoStatus::want_read;
                if (ssl_err == SSL_ERROR_WANT_WRITE)
                    return ChannelIoStatus::want_write;
                if (ssl_err == SSL_ERROR_ZERO_RETURN || rc == 0)
                    return ChannelIoStatus::closed;
                set_error(error, "TLS read failed");
                return ChannelIoStatus::error;
            }

            ChannelIoStatus write_nonblocking(const void *buffer, std::size_t size, std::size_t &bytes_written,
                                              std::string *error) override
            {
                bytes_written = 0;
                if (!ssl_ || size > static_cast<std::size_t>(INT_MAX)) {
                    set_error(error, "invalid TLS I/O state");
                    return ChannelIoStatus::error;
                }
                ERR_clear_error();
                const int rc = SSL_write(ssl_.get(), buffer, static_cast<int>(size));
                if (rc > 0) {
                    bytes_written = static_cast<std::size_t>(rc);
                    return ChannelIoStatus::ok;
                }
                const int ssl_err = SSL_get_error(ssl_.get(), rc);
                if (ssl_err == SSL_ERROR_WANT_READ)
                    return ChannelIoStatus::want_read;
                if (ssl_err == SSL_ERROR_WANT_WRITE)
                    return ChannelIoStatus::want_write;
                if (ssl_err == SSL_ERROR_ZERO_RETURN || rc == 0)
                    return ChannelIoStatus::closed;
                set_error(error, "TLS write failed");
                return ChannelIoStatus::error;
            }

            bool has_pending_read() const noexcept override { return ssl_ && SSL_pending(ssl_.get()) > 0; }
            bool peer_verified() const noexcept override { return verified_; }
            std::string peer_identity() const override
            {
                if (!ssl_)
                    return {};
                X509 *cert = SSL_get1_peer_certificate(ssl_.get());
                if (!cert)
                    return {};
                char subject[512]{};
                X509_NAME_oneline(X509_get_subject_name(cert), subject, sizeof(subject));
                X509_free(cert);
                return subject;
            }
            void close() noexcept override
            {
                ssl_.reset();
                ctx_.reset();
                verified_ = false;
                verify_peer_ = true;
            }

        private:
            int io(bool writing, void *buffer, std::size_t size, std::string *error)
            {
                if (!ssl_ || size > static_cast<std::size_t>(INT_MAX)) {
                    set_error(error, "invalid TLS I/O state");
                    return -1;
                }
                const int result = writing ? SSL_write(ssl_.get(), buffer, static_cast<int>(size))
                                           : SSL_read(ssl_.get(), buffer, static_cast<int>(size));
                if (result <= 0)
                    set_error(error, writing ? "TLS write failed" : "TLS read failed");
                return result;
            }
            struct CtxDeleter
            {
                void operator()(SSL_CTX *p) const noexcept
                {
                    if (p)
                        SSL_CTX_free(p);
                }
            };
            struct SslDeleter
            {
                void operator()(SSL *p) const noexcept
                {
                    if (p)
                        SSL_free(p);
                }
            };
            std::unique_ptr<SSL_CTX, CtxDeleter> ctx_;
            std::unique_ptr<SSL, SslDeleter> ssl_;
            SecureChannelRole role_ = SecureChannelRole::client;
            bool verified_ = false;
            bool verify_peer_ = true;
        };
    } // namespace

    std::unique_ptr<SecureChannel> make_openssl_secure_channel()
    {
        return std::make_unique<OpenSslSecureChannel>();
    }
} // namespace yuan::net::tunnel
