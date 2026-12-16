#pragma once

#include <memory>
#include <openssl/ssl.h>

namespace yuan::net::quic
{
    // Use only for direct P2P, where channel-bound node proofs authenticate the peer.
    inline bool use_ephemeral_p2p_certificate(SSL_CTX *context)
    {
        const std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
            EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", "prime256v1"), EVP_PKEY_free);
        const std::unique_ptr<X509, decltype(&X509_free)> cert(X509_new(), X509_free);
        if (!key || !cert)
            return false;
        auto *name = X509_get_subject_name(cert.get());
        return name && X509_set_version(cert.get(), 2) == 1 &&
               ASN1_INTEGER_set(X509_get_serialNumber(cert.get()), 1) == 1 &&
               X509_gmtime_adj(X509_getm_notBefore(cert.get()), -300) &&
               X509_gmtime_adj(X509_getm_notAfter(cert.get()), 365L * 86400) &&
               X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                   reinterpret_cast<const unsigned char *>("p2pdev direct"), -1, -1, 0) == 1 &&
               X509_set_issuer_name(cert.get(), name) == 1 && X509_set_pubkey(cert.get(), key.get()) == 1 &&
               X509_sign(cert.get(), key.get(), EVP_sha256()) > 0 &&
               SSL_CTX_use_cert_and_key(context, cert.get(), key.get(), nullptr, 1) == 1;
    }
}
