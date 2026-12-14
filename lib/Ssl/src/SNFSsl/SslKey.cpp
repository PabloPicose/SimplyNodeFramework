#include "SNFSsl/SslKey.h"

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <algorithm>
#include <fstream>
#include <iterator>

namespace snf {

namespace {

// Without a callback OpenSSL prompts on the terminal for encrypted keys.
int passphraseCallback(char* buffer, int size, int /*writing*/, void* userData)
{
    const auto* passphrase = static_cast<const std::string*>(userData);
    if (passphrase->size() > static_cast<std::size_t>(size)) {
        return 0;
    }
    std::copy(passphrase->begin(), passphrase->end(), buffer);
    return static_cast<int>(passphrase->size());
}

}  // namespace

SslKey SslKey::fromPem(const std::string& pem, const std::string& passphrase)
{
    SslKey result;
    std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), &BIO_free);
    if (bio) {
        std::string copy = passphrase;
        if (EVP_PKEY* key = PEM_read_bio_PrivateKey(bio.get(), nullptr, &passphraseCallback, &copy)) {
            result.m_key.reset(key, &EVP_PKEY_free);
        }
    }
    ERR_clear_error();
    return result;
}

SslKey SslKey::fromDer(const std::vector<std::uint8_t>& der)
{
    SslKey result;
    const unsigned char* data = der.data();
    if (! der.empty()) {
        if (EVP_PKEY* key = d2i_AutoPrivateKey(nullptr, &data, static_cast<long>(der.size()))) {
            result.m_key.reset(key, &EVP_PKEY_free);
        }
    }
    ERR_clear_error();
    return result;
}

SslKey SslKey::fromFile(const std::string& path, const std::string& passphrase)
{
    std::ifstream file(path, std::ios::binary);
    const std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    if (contents.find("-----BEGIN") != std::string::npos) {
        return fromPem(contents, passphrase);
    }
    return fromDer(std::vector<std::uint8_t>(contents.begin(), contents.end()));
}

SslKeyAlgorithm SslKey::algorithm() const
{
    if (! m_key) {
        return SslKeyAlgorithm::Unknown;
    }
    switch (EVP_PKEY_base_id(m_key.get())) {
    case EVP_PKEY_RSA:
        return SslKeyAlgorithm::Rsa;
    case EVP_PKEY_EC:
        return SslKeyAlgorithm::Ec;
    default:
        return SslKeyAlgorithm::Unknown;
    }
}

int SslKey::bits() const { return m_key ? EVP_PKEY_bits(m_key.get()) : 0; }

}  // namespace snf
