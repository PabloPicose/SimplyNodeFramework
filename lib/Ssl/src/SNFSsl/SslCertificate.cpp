#include "SNFSsl/SslCertificate.h"

#include <arpa/inet.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <ctime>
#include <fstream>
#include <iterator>

namespace snf {

namespace {

using BioPtr = std::unique_ptr<BIO, decltype(&BIO_free)>;

std::string bioContents(BIO* bio)
{
    char* data = nullptr;
    const long size = BIO_get_mem_data(bio, &data);
    return size > 0 ? std::string(data, static_cast<std::size_t>(size)) : std::string();
}

template <typename Name>
std::string nameToString(Name* name)
{
    BioPtr bio(BIO_new(BIO_s_mem()), &BIO_free);
    if (! bio || X509_NAME_print_ex(bio.get(), name, 0, XN_FLAG_RFC2253) < 0) {
        return {};
    }
    return bioContents(bio.get());
}

std::chrono::system_clock::time_point toTimePoint(const ASN1_TIME* time)
{
    std::unique_ptr<ASN1_TIME, decltype(&ASN1_STRING_free)> epoch(ASN1_TIME_set(nullptr, 0), &ASN1_STRING_free);
    int days = 0;
    int seconds = 0;
    if (! epoch || ! ASN1_TIME_diff(&days, &seconds, epoch.get(), time)) {
        return {};
    }
    return std::chrono::system_clock::from_time_t(static_cast<std::time_t>(days) * 86400 + seconds);
}

}  // namespace

SslCertificate SslCertificate::fromNative(x509_st* certificate)
{
    SslCertificate result;
    if (certificate && X509_up_ref(certificate) == 1) {
        result.m_x509.reset(certificate, &X509_free);
    }
    return result;
}

std::vector<SslCertificate> SslCertificate::fromPem(const std::string& pem)
{
    std::vector<SslCertificate> result;
    BioPtr bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), &BIO_free);
    while (bio) {
        X509* x509 = PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr);
        if (! x509) {
            break;
        }
        result.push_back(fromNative(x509));
        X509_free(x509);
    }
    // Reaching the end of the input leaves an error in the OpenSSL queue.
    ERR_clear_error();
    return result;
}

SslCertificate SslCertificate::fromDer(const std::vector<std::uint8_t>& der)
{
    const unsigned char* data = der.data();
    X509* x509 = der.empty() ? nullptr : d2i_X509(nullptr, &data, static_cast<long>(der.size()));
    SslCertificate result = fromNative(x509);
    X509_free(x509);
    ERR_clear_error();
    return result;
}

std::vector<SslCertificate> SslCertificate::fromFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    const std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    std::vector<SslCertificate> result = fromPem(contents);
    if (result.empty()) {
        SslCertificate certificate = fromDer(std::vector<std::uint8_t>(contents.begin(), contents.end()));
        if (! certificate.isNull()) {
            result.push_back(std::move(certificate));
        }
    }
    return result;
}

std::string SslCertificate::subject() const
{
    return m_x509 ? nameToString(X509_get_subject_name(m_x509.get())) : std::string();
}

std::string SslCertificate::issuer() const
{
    return m_x509 ? nameToString(X509_get_issuer_name(m_x509.get())) : std::string();
}

std::vector<std::string> SslCertificate::subjectAlternativeNames() const
{
    std::vector<std::string> result;
    if (! m_x509) {
        return result;
    }

    auto* names = static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(m_x509.get(), NID_subject_alt_name, nullptr, nullptr));
    for (int i = 0; names && i < sk_GENERAL_NAME_num(names); ++i) {
        int type = 0;
        void* value = GENERAL_NAME_get0_value(sk_GENERAL_NAME_value(names, i), &type);
        if (type != GEN_DNS && type != GEN_IPADD) {
            continue;
        }

        const auto* text = static_cast<const ASN1_STRING*>(value);
        const unsigned char* data = ASN1_STRING_get0_data(text);
#if OPENSSL_VERSION_NUMBER >= 0x40100000L
        const int size = static_cast<int>(ASN1_STRING_get_length(text));
#else
        const int size = ASN1_STRING_length(text);
#endif
        if (type == GEN_DNS) {
            result.push_back("DNS:" + std::string(reinterpret_cast<const char*>(data), static_cast<std::size_t>(size)));
            continue;
        }

        char buffer[INET6_ADDRSTRLEN] = {};
        const int family = size == 4 ? AF_INET : AF_INET6;
        if ((size == 4 || size == 16) && ::inet_ntop(family, data, buffer, sizeof(buffer))) {
            result.push_back(std::string("IP:") + buffer);
        }
    }
    GENERAL_NAMES_free(names);
    return result;
}

std::chrono::system_clock::time_point SslCertificate::effectiveDate() const
{
    return m_x509 ? toTimePoint(X509_get0_notBefore(m_x509.get())) : std::chrono::system_clock::time_point();
}

std::chrono::system_clock::time_point SslCertificate::expiryDate() const
{
    return m_x509 ? toTimePoint(X509_get0_notAfter(m_x509.get())) : std::chrono::system_clock::time_point();
}

std::vector<std::uint8_t> SslCertificate::sha256Fingerprint() const
{
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    if (! m_x509 || X509_digest(m_x509.get(), EVP_sha256(), digest, &size) != 1) {
        return {};
    }
    return std::vector<std::uint8_t>(digest, digest + size);
}

std::string SslCertificate::toPem() const
{
    BioPtr bio(BIO_new(BIO_s_mem()), &BIO_free);
    if (! m_x509 || ! bio || PEM_write_bio_X509(bio.get(), m_x509.get()) != 1) {
        return {};
    }
    return bioContents(bio.get());
}

std::vector<std::uint8_t> SslCertificate::toDer() const
{
    const int size = m_x509 ? i2d_X509(m_x509.get(), nullptr) : 0;
    if (size <= 0) {
        return {};
    }
    std::vector<std::uint8_t> der(static_cast<std::size_t>(size));
    unsigned char* data = der.data();
    i2d_X509(m_x509.get(), &data);
    return der;
}

bool SslCertificate::operator==(const SslCertificate& other) const
{
    if (! m_x509 || ! other.m_x509) {
        return ! m_x509 && ! other.m_x509;
    }
    return X509_cmp(m_x509.get(), other.m_x509.get()) == 0;
}

}  // namespace snf
