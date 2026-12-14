#pragma once

#include <SNFSsl/SslCertificate.h>
#include <gtest/gtest.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <memory>
#include <string>

namespace snf::test {

// ── Certificates generated at run time, so no fixture ever expires ──────────

using KeyPtr = std::shared_ptr<EVP_PKEY>;
using CertPtr = std::shared_ptr<X509>;

inline KeyPtr makeKey()
{
    std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)> context(EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr),
                                                                        &EVP_PKEY_CTX_free);
    EVP_PKEY* key = nullptr;
    EVP_PKEY_keygen_init(context.get());
    EVP_PKEY_CTX_set_rsa_keygen_bits(context.get(), 2048);
    EVP_PKEY_keygen(context.get(), &key);
    return KeyPtr(key, &EVP_PKEY_free);
}

inline void addExtension(X509* certificate, X509* issuer, int nid, std::string value)
{
    X509V3_CTX context;
    X509V3_set_ctx(&context, issuer, certificate, nullptr, nullptr, 0);
    X509_EXTENSION* extension = X509V3_EXT_conf_nid(nullptr, &context, nid, &value[0]);
    ASSERT_NE(extension, nullptr);
    X509_add_ext(certificate, extension, -1);
    X509_EXTENSION_free(extension);
}

struct Identity {
    CertPtr certificate;
    KeyPtr key;

    std::string certificatePem() const
    {
        BIO* bio = BIO_new(BIO_s_mem());
        PEM_write_bio_X509(bio, certificate.get());
        char* data = nullptr;
        const long size = BIO_get_mem_data(bio, &data);
        std::string pem(data, static_cast<std::size_t>(size));
        BIO_free(bio);
        return pem;
    }

    std::string keyPem(const std::string& passphrase = {}) const
    {
        BIO* bio = BIO_new(BIO_s_mem());
        std::string copy = passphrase;
        PEM_write_bio_PrivateKey(bio,
                                 key.get(),
                                 copy.empty() ? nullptr : EVP_aes_256_cbc(),
                                 copy.empty() ? nullptr : reinterpret_cast<unsigned char*>(&copy[0]),
                                 static_cast<int>(copy.size()),
                                 nullptr,
                                 nullptr);
        char* data = nullptr;
        const long size = BIO_get_mem_data(bio, &data);
        std::string pem(data, static_cast<std::size_t>(size));
        BIO_free(bio);
        return pem;
    }

    SslCertificate asSsl() const { return SslCertificate::fromNative(certificate.get()); }
};

inline Identity makeIdentity(const std::string& commonName,
                             const Identity* issuer,
                             const std::string& subjectAltName,
                             long notAfterSeconds = 3600)
{
    static long serial = 1;

    Identity identity{CertPtr(X509_new(), &X509_free), makeKey()};
    X509* certificate = identity.certificate.get();
    X509_set_version(certificate, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(certificate), serial++);
    X509_gmtime_adj(X509_getm_notBefore(certificate), -7200);
    X509_gmtime_adj(X509_getm_notAfter(certificate), notAfterSeconds);
    X509_set_pubkey(certificate, identity.key.get());

    X509_NAME* name = X509_NAME_new();
    X509_NAME_add_entry_by_txt(
        name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(commonName.c_str()), -1, -1, 0);
    X509_set_subject_name(certificate, name);
    X509_NAME_free(name);

    X509* issuerCertificate = issuer ? issuer->certificate.get() : certificate;
    X509_set_issuer_name(certificate, X509_get_subject_name(issuerCertificate));

    addExtension(certificate, issuerCertificate, NID_basic_constraints, issuer ? "CA:FALSE" : "critical,CA:TRUE");
    if (! subjectAltName.empty()) {
        addExtension(certificate, issuerCertificate, NID_subject_alt_name, subjectAltName);
    }

    X509_sign(certificate, issuer ? issuer->key.get() : identity.key.get(), EVP_sha256());
    return identity;
}

struct Pki {
    Identity ca = makeIdentity("SNF Test CA", nullptr, "");
    Identity leaf = makeIdentity("localhost", &ca, "DNS:localhost,IP:127.0.0.1");
    Identity expired = makeIdentity("localhost", &ca, "DNS:localhost,IP:127.0.0.1", -3600);
};

inline const Pki& pki()
{
    static const Pki instance;
    return instance;
}

}  // namespace snf::test
