#pragma once

/**
 * @file SslCertificate.h
 * @brief X.509 certificate value type.
 * @ingroup SNFSsl
 */

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct x509_st;

namespace snf {

/**
 * @class SslCertificate
 * @ingroup SNFSsl
 * @brief An immutable, cheaply copyable X.509 certificate.
 *
 * A default-constructed or unparsable certificate is null, and its accessors
 * return empty values.
 */
class SslCertificate
{
public:
    SslCertificate() = default;

    /** @brief Parses every certificate in a PEM block, in order. Empty on failure. */
    static std::vector<SslCertificate> fromPem(const std::string& pem);

    /** @brief Parses one DER-encoded certificate. */
    static SslCertificate fromDer(const std::vector<std::uint8_t>& der);

    /** @brief Loads a PEM or DER file. Empty on failure. */
    static std::vector<SslCertificate> fromFile(const std::string& path);

    /** @brief Takes a new reference to an OpenSSL `X509`. */
    static SslCertificate fromNative(x509_st* certificate);

    bool isNull() const { return ! m_x509; }

    /** @brief Subject distinguished name in RFC 2253 form. */
    std::string subject() const;

    /** @brief Issuer distinguished name in RFC 2253 form. */
    std::string issuer() const;

    /** @brief DNS and IP subject alternative names, as `DNS:name` or `IP:address`. */
    std::vector<std::string> subjectAlternativeNames() const;

    /** @brief Start of the validity period, or the epoch if unavailable. */
    std::chrono::system_clock::time_point effectiveDate() const;

    /** @brief End of the validity period, or the epoch if unavailable. */
    std::chrono::system_clock::time_point expiryDate() const;

    /** @brief SHA-256 fingerprint of the DER encoding. */
    std::vector<std::uint8_t> sha256Fingerprint() const;

    std::string toPem() const;
    std::vector<std::uint8_t> toDer() const;

    /** @brief The underlying `X509`, owned by this object. */
    x509_st* native() const { return m_x509.get(); }

    bool operator==(const SslCertificate& other) const;
    bool operator!=(const SslCertificate& other) const { return ! (*this == other); }

private:
    std::shared_ptr<x509_st> m_x509;
};

}  // namespace snf
