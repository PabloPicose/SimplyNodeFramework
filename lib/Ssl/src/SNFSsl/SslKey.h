#pragma once

/**
 * @file SslKey.h
 * @brief Private key value type.
 * @ingroup SNFSsl
 */

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct evp_pkey_st;

namespace snf {

/** @brief Public-key algorithm of an `SslKey`. */
enum class SslKeyAlgorithm {
    Unknown,
    Rsa,
    Ec
};

/**
 * @class SslKey
 * @ingroup SNFSsl
 * @brief An immutable, cheaply copyable private key.
 *
 * Parsing never prompts on the terminal: an encrypted key with a missing or
 * wrong passphrase yields a null key.
 */
class SslKey
{
public:
    SslKey() = default;

    static SslKey fromPem(const std::string& pem, const std::string& passphrase = {});
    static SslKey fromDer(const std::vector<std::uint8_t>& der);

    /** @brief Loads a PEM or DER file. */
    static SslKey fromFile(const std::string& path, const std::string& passphrase = {});

    bool isNull() const { return ! m_key; }
    SslKeyAlgorithm algorithm() const;

    /** @brief Key size in bits, or 0 for a null key. */
    int bits() const;

    /** @brief The underlying `EVP_PKEY`, owned by this object. */
    evp_pkey_st* native() const { return m_key.get(); }

private:
    std::shared_ptr<evp_pkey_st> m_key;
};

}  // namespace snf
