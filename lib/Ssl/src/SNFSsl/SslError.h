#pragma once

/**
 * @file SslError.h
 * @brief Certificate verification error.
 * @ingroup SNFSsl
 */

#include <string>
#include <utility>

#include "SNFSsl/SslCertificate.h"

namespace snf {

/** @brief Reason a peer certificate was rejected. */
enum class SslErrorCode {
    Unspecified,
    NoPeerCertificate,
    SelfSignedCertificate,
    SelfSignedCertificateInChain,
    UnknownIssuer,
    CertificateNotYetValid,
    CertificateExpired,
    CertificateRevoked,
    InvalidPurpose,
    SignatureFailure,
    HostNameMismatch,
};

/**
 * @class SslError
 * @ingroup SNFSsl
 * @brief One verification failure and the certificate it applies to.
 */
class SslError
{
public:
    SslError() = default;
    SslError(SslErrorCode code, SslCertificate certificate = {}, std::string message = {})
        : m_code(code), m_certificate(std::move(certificate)), m_message(std::move(message))
    {
    }

    SslErrorCode code() const { return m_code; }
    const SslCertificate& certificate() const { return m_certificate; }
    const std::string& message() const { return m_message; }

    /** @brief Compares code and certificate; the message is ignored. */
    bool operator==(const SslError& other) const
    {
        return m_code == other.m_code && m_certificate == other.m_certificate;
    }
    bool operator!=(const SslError& other) const { return ! (*this == other); }

private:
    SslErrorCode m_code = SslErrorCode::Unspecified;
    SslCertificate m_certificate;
    std::string m_message;
};

}  // namespace snf
