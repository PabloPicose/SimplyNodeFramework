#include "SNFSsl/SslSocket.h"

#include <arpa/inet.h>
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <utility>

#include "SNFCore/EventLoop.h"
#include "SNFCore/NodePtr.h"

namespace snf {

namespace {

constexpr std::size_t kChunkSize = 16384;

struct SslContextDeleter {
    void operator()(SSL_CTX* context) const { SSL_CTX_free(context); }
};

struct SslDeleter {
    void operator()(SSL* ssl) const { SSL_free(ssl); }
};

bool isIpAddress(const std::string& name)
{
    unsigned char buffer[sizeof(in6_addr)];
    return ::inet_pton(AF_INET, name.c_str(), buffer) == 1 || ::inet_pton(AF_INET6, name.c_str(), buffer) == 1;
}

std::string opensslError(const std::string& fallback)
{
    const unsigned long code = ERR_get_error();
    ERR_clear_error();
    if (code == 0) {
        return fallback;
    }
    char buffer[256] = {};
    ERR_error_string_n(code, buffer, sizeof(buffer));
    return fallback + ": " + buffer;
}

SslErrorCode errorCodeFor(int verifyResult)
{
    switch (verifyResult) {
    case X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT:
        return SslErrorCode::SelfSignedCertificate;
    case X509_V_ERR_SELF_SIGNED_CERT_IN_CHAIN:
        return SslErrorCode::SelfSignedCertificateInChain;
    case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT:
    case X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY:
    case X509_V_ERR_UNABLE_TO_VERIFY_LEAF_SIGNATURE:
        return SslErrorCode::UnknownIssuer;
    case X509_V_ERR_CERT_NOT_YET_VALID:
        return SslErrorCode::CertificateNotYetValid;
    case X509_V_ERR_CERT_HAS_EXPIRED:
        return SslErrorCode::CertificateExpired;
    case X509_V_ERR_CERT_REVOKED:
        return SslErrorCode::CertificateRevoked;
    case X509_V_ERR_INVALID_PURPOSE:
        return SslErrorCode::InvalidPurpose;
    case X509_V_ERR_CERT_SIGNATURE_FAILURE:
        return SslErrorCode::SignatureFailure;
    case X509_V_ERR_HOSTNAME_MISMATCH:
    case X509_V_ERR_IP_ADDRESS_MISMATCH:
        return SslErrorCode::HostNameMismatch;
    default:
        return SslErrorCode::Unspecified;
    }
}

// Records every failure and lets the handshake go on; the socket decides afterwards.
int collectVerifyError(int ok, X509_STORE_CTX* store)
{
    if (ok == 1) {
        return 1;
    }

    auto* ssl = static_cast<SSL*>(X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx()));
    auto* errors = static_cast<std::vector<SslError>*>(SSL_get_app_data(ssl));
    const int result = X509_STORE_CTX_get_error(store);
    errors->emplace_back(errorCodeFor(result),
                         SslCertificate::fromNative(X509_STORE_CTX_get_current_cert(store)),
                         X509_verify_cert_error_string(result));
    return 1;
}

}  // namespace

struct SslSocket::Session {
    std::unique_ptr<SSL, SslDeleter> ssl;
    BIO* input = nullptr;             // Owned by ssl.
    BIO* output = nullptr;            // Owned by ssl.
    std::vector<unsigned char> alpn;  // Wire format.
};

SslSocket::SslSocket(Node* parent) : TcpSocket(false, parent) {}

SslSocket::SslSocket(int adoptedFd, Node* parent) : TcpSocket(adoptedFd, false, parent) {}

// close() must run here: ~TcpSocket() cannot reach onAboutToClose().
SslSocket::~SslSocket() { close(); }

void SslSocket::setSslConfiguration(SslConfiguration configuration) { m_configuration = std::move(configuration); }

const SslConfiguration& SslSocket::sslConfiguration() const { return m_configuration; }

void SslSocket::connectToHostEncrypted(const std::string& host, std::uint16_t port, const std::string& peerVerifyName)
{
    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        loop->post([self = NodePtr<SslSocket>(this), host, port, peerVerifyName]() {
            if (self) {
                self->connectToHostEncrypted(host, port, peerVerifyName);
            }
        });
        return;
    }

    close();
    resetSession();

    if (! prepareSession(Role::Client, peerVerifyName.empty() ? host : peerVerifyName)) {
        return;
    }

    m_phase = Phase::Pending;
    connectToHost(host, port);
}

void SslSocket::startClientEncryption(const std::string& peerVerifyName)
{
    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        loop->post([self = NodePtr<SslSocket>(this), peerVerifyName]() {
            if (self) {
                self->startClientEncryption(peerVerifyName);
            }
        });
        return;
    }

    startEncryption(Role::Client, peerVerifyName);
}

void SslSocket::startServerEncryption()
{
    if (EventLoop* loop = ownerEventLoop(); loop && ! loop->isInThisThread()) {
        loop->post([self = NodePtr<SslSocket>(this)]() {
            if (self) {
                self->startServerEncryption();
            }
        });
        return;
    }

    startEncryption(Role::Server, {});
}

void SslSocket::startEncryption(Role role, const std::string& peerVerifyName)
{
    if (state() != TcpSocketState::Connected || m_phase != Phase::Plain) {
        reportError("Starting encryption needs a connected, unencrypted socket");
        return;
    }

    readAll();

    if (! prepareSession(role, peerVerifyName)) {
        close();
        return;
    }

    m_phase = Phase::Handshake;
    continueHandshake();
}

void SslSocket::ignoreSslErrors() { m_ignoreAllErrors = true; }

void SslSocket::ignoreSslErrors(std::vector<SslError> errors) { m_expectedErrors = std::move(errors); }

SslCertificate SslSocket::peerCertificate() const
{
    return m_peerChain.empty() ? SslCertificate() : m_peerChain.front();
}

std::string SslSocket::sessionProtocol() const { return isEncrypted() ? SSL_get_version(m_session->ssl.get()) : ""; }

std::string SslSocket::sessionCipher() const { return isEncrypted() ? SSL_get_cipher_name(m_session->ssl.get()) : ""; }

std::string SslSocket::negotiatedProtocol() const
{
    if (! isEncrypted()) {
        return {};
    }
    const unsigned char* data = nullptr;
    unsigned int size = 0;
    SSL_get0_alpn_selected(m_session->ssl.get(), &data, &size);
    return data ? std::string(reinterpret_cast<const char*>(data), size) : std::string();
}

int SslSocket::selectAlpn(SSL*,
                          const unsigned char** out,
                          unsigned char* outLength,
                          const unsigned char* offered,
                          unsigned int offeredLength,
                          void* serverProtocols)
{
    const auto& own = *static_cast<const std::vector<unsigned char>*>(serverProtocols);
    unsigned char* selected = nullptr;
    if (SSL_select_next_proto(
            &selected, outLength, own.data(), static_cast<unsigned int>(own.size()), offered, offeredLength) !=
        OPENSSL_NPN_NEGOTIATED) {
        return SSL_TLSEXT_ERR_ALERT_FATAL;
    }
    *out = selected;
    return SSL_TLSEXT_ERR_OK;
}

bool SslSocket::prepareSession(Role role, const std::string& peerVerifyName)
{
    ERR_clear_error();
    m_errors.clear();
    m_peerChain.clear();

    const bool server = role == Role::Server;
    const bool verify = m_configuration.peerVerifyMode == SslPeerVerifyMode::VerifyPeer ||
                        (! server && m_configuration.peerVerifyMode == SslPeerVerifyMode::Auto);
    std::string name = peerVerifyName;
    if (! name.empty() && name.back() == '.') {
        name.pop_back();
    }
    // Without a name, any trusted certificate would be accepted.
    if (! server && verify && name.empty()) {
        reportError("A peer name is required to verify the certificate");
        return false;
    }

    std::unique_ptr<SSL_CTX, SslContextDeleter> context(
        SSL_CTX_new(server ? TLS_server_method() : TLS_client_method()));
    if (! context) {
        reportError(opensslError("Cannot create the TLS context"));
        return false;
    }

    const int minimum = m_configuration.minimumProtocol == SslProtocol::Tls13 ? TLS1_3_VERSION : TLS1_2_VERSION;
    SSL_CTX_set_min_proto_version(context.get(), minimum);
    SSL_CTX_set_options(context.get(), SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);

    if (server) {
        // Every connection has its own context, so nothing could be resumed.
        SSL_CTX_set_options(context.get(), SSL_OP_NO_TICKET);
        SSL_CTX_set_num_tickets(context.get(), 0);
        SSL_CTX_set_session_cache_mode(context.get(), SSL_SESS_CACHE_OFF);
    }

    // Any public CA can issue a certificate, so they never identify a client.
    if (! server && m_configuration.useSystemCaCertificates) {
        SSL_CTX_set_default_verify_paths(context.get());
    }
    X509_STORE* store = SSL_CTX_get_cert_store(context.get());
    for (const SslCertificate& certificate : m_configuration.caCertificates) {
        if (certificate.isNull() || X509_STORE_add_cert(store, certificate.native()) != 1) {
            reportError(opensslError("Invalid CA certificate"));
            return false;
        }
    }

    const auto& chain = m_configuration.localCertificateChain;
    if (server && chain.empty()) {
        reportError("A server needs a certificate and its private key");
        return false;
    }
    if (! chain.empty()) {
        bool ok = ! chain.front().isNull() && ! m_configuration.privateKey.isNull() &&
                  SSL_CTX_use_certificate(context.get(), chain.front().native()) == 1 &&
                  SSL_CTX_use_PrivateKey(context.get(), m_configuration.privateKey.native()) == 1 &&
                  SSL_CTX_check_private_key(context.get()) == 1;
        for (std::size_t i = 1; ok && i < chain.size(); ++i) {
            ok = ! chain[i].isNull() && SSL_CTX_add1_chain_cert(context.get(), chain[i].native()) == 1;
        }
        if (! ok) {
            reportError(opensslError("Invalid local certificate or private key"));
            return false;
        }
    }

    auto session = std::make_unique<Session>();
    session->ssl.reset(SSL_new(context.get()));
    BIO* input = BIO_new(BIO_s_mem());
    BIO* output = BIO_new(BIO_s_mem());
    if (! session->ssl || ! input || ! output) {
        BIO_free(input);
        BIO_free(output);
        reportError(opensslError("Cannot create the TLS session"));
        return false;
    }
    SSL* ssl = session->ssl.get();
    SSL_set_bio(ssl, input, output);
    session->input = input;
    session->output = output;
    if (server) {
        SSL_set_accept_state(ssl);
    } else {
        SSL_set_connect_state(ssl);
    }
    SSL_set_app_data(ssl, &m_errors);
    SSL_set_verify(ssl, verify ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, verify ? &collectVerifyError : nullptr);

    bool nameOk = true;
    if (server) {
        // Clients are identified by their certificate only.
    } else if (isIpAddress(name)) {
        nameOk = ! verify || X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), name.c_str()) == 1;
    } else if (! name.empty()) {
        nameOk = SSL_set_tlsext_host_name(ssl, name.c_str()) == 1 &&
                 (! verify || X509_VERIFY_PARAM_set1_host(SSL_get0_param(ssl), name.c_str(), name.size()) == 1);
    }
    if (! nameOk) {
        reportError(opensslError("Invalid peer name '" + name + "'"));
        return false;
    }

    if (! m_configuration.alpnProtocols.empty()) {
        std::vector<unsigned char>& wire = session->alpn;
        for (const std::string& protocol : m_configuration.alpnProtocols) {
            if (protocol.empty() || protocol.size() > 255) {
                reportError("Invalid ALPN protocol name");
                return false;
            }
            wire.push_back(static_cast<unsigned char>(protocol.size()));
            wire.insert(wire.end(), protocol.begin(), protocol.end());
        }
        if (server) {
            SSL_CTX_set_alpn_select_cb(context.get(), &SslSocket::selectAlpn, &wire);
        } else if (SSL_set_alpn_protos(ssl, wire.data(), static_cast<unsigned int>(wire.size())) != 0) {
            reportError(opensslError("Cannot set the ALPN protocols"));
            return false;
        }
    }

    m_role = role;
    m_verifyPeer = verify;
    m_session = std::move(session);
    ++m_sessionId;
    return true;
}

void SslSocket::onConnectionEstablished()
{
    if (m_phase == Phase::Pending) {
        m_phase = Phase::Handshake;
        continueHandshake();
    }
}

void SslSocket::continueHandshake()
{
    ERR_clear_error();
    SSL* ssl = m_session->ssl.get();
    const int result = SSL_do_handshake(ssl);
    if (result == 1) {
        finishHandshake();
        return;
    }

    if (SSL_get_error(ssl, result) == SSL_ERROR_WANT_READ) {
        flushCiphertext();
        return;
    }

    const std::string message = opensslError("TLS handshake failed");
    flushCiphertext();  // Lets the alert reach the peer.
    fail(message);
}

void SslSocket::finishHandshake()
{
    // Nothing is flushed before the peer is accepted.
    const std::uint64_t session = m_sessionId;
    const NodePtr<SslSocket> self(this);
    if (! acceptPeer()) {
        if (self && session == m_sessionId) {
            fail(m_errors.empty() ? "Peer rejected" : "Certificate verification failed: " + m_errors.front().message());
        }
        return;
    }
    // An sslErrors slot may have closed or reconnected the socket.
    if (! self || session != m_sessionId || m_phase != Phase::Handshake) {
        return;
    }

    m_phase = Phase::Encrypted;
    flushCiphertext();

    if (! m_pendingPlaintext.empty()) {
        ByteArray::Storage pending;
        pending.swap(m_pendingPlaintext);
        writeRaw(encrypt(pending.data(), pending.size()));
    }

    if (EventLoop* loop = ownerEventLoop()) {
        loop->post([self]() {
            if (self) {
                self->encrypted.emit();
            }
        });
    } else {
        encrypted.emit();
    }
}

bool SslSocket::acceptPeer()
{
    SSL* ssl = m_session->ssl.get();
    // The chain includes the leaf on clients only.
    if (m_role == Role::Server) {
        if (X509* leaf = SSL_get_peer_certificate(ssl)) {
            m_peerChain.push_back(SslCertificate::fromNative(leaf));
            X509_free(leaf);
        }
    }
    STACK_OF(X509)* chain = SSL_get_peer_cert_chain(ssl);
    for (int i = 0; chain && i < sk_X509_num(chain); ++i) {
        m_peerChain.push_back(SslCertificate::fromNative(sk_X509_value(chain, i)));
    }

    if (! m_verifyPeer) {
        return true;
    }

    if (m_peerChain.empty()) {
        m_errors.emplace_back(SslErrorCode::NoPeerCertificate, SslCertificate(), "The peer sent no certificate");
    }
    const long verifyResult = SSL_get_verify_result(ssl);
    if (m_errors.empty() && verifyResult != X509_V_OK) {
        m_errors.emplace_back(errorCodeFor(static_cast<int>(verifyResult)),
                              peerCertificate(),
                              X509_verify_cert_error_string(verifyResult));
    }

    const auto expected = [this](const SslError& error) {
        return std::find(m_expectedErrors.begin(), m_expectedErrors.end(), error) != m_expectedErrors.end();
    };
    if (! m_ignoreAllErrors && ! std::all_of(m_errors.begin(), m_errors.end(), expected)) {
        const NodePtr<SslSocket> self(this);
        const std::uint64_t session = m_sessionId;
        sslErrors.emit(std::vector<SslError>(m_errors));
        if (! self || session != m_sessionId) {
            return false;
        }
    }

    const bool accepted = m_ignoreAllErrors || std::all_of(m_errors.begin(), m_errors.end(), expected);
    m_ignoreAllErrors = false;
    return accepted;
}

ByteArray SslSocket::decodeIncoming(ByteArray data)
{
    if (m_phase == Phase::Plain) {
        return data;
    }
    if (m_phase == Phase::Pending) {
        return {};
    }

    const std::byte* bytes = data.remainingData();
    std::size_t remaining = data.remainingSize();
    while (remaining > 0) {
        const int chunk = static_cast<int>(std::min(remaining, kChunkSize));
        if (BIO_write(m_session->input, bytes, chunk) != chunk) {
            fail("Cannot buffer TLS input");
            return {};
        }
        bytes += chunk;
        remaining -= static_cast<std::size_t>(chunk);
    }

    const NodePtr<SslSocket> self(this);
    if (m_phase == Phase::Handshake) {
        continueHandshake();
        if (! self || m_phase != Phase::Encrypted) {
            return {};
        }
    }

    ByteArray::Storage plaintext;
    readPlaintext(plaintext);
    return ByteArray(std::move(plaintext));
}

void SslSocket::readPlaintext(ByteArray::Storage& output)
{
    SSL* ssl = m_session->ssl.get();
    std::byte buffer[kChunkSize];
    while (true) {
        ERR_clear_error();
        const int result = SSL_read(ssl, buffer, static_cast<int>(sizeof(buffer)));
        if (result > 0) {
            output.insert(output.end(), buffer, buffer + result);
            continue;
        }

        const int error = SSL_get_error(ssl, result);
        if (error == SSL_ERROR_WANT_READ) {
            flushCiphertext();  // Key updates answer from inside SSL_read().
            return;
        }

        if (error == SSL_ERROR_ZERO_RETURN) {
            SSL_shutdown(ssl);
            flushCiphertext();
            closeAfterDelivery();
            return;
        }

        const std::string message = opensslError("TLS read failed");
        flushCiphertext();
        output.clear();
        fail(message);
        return;
    }
}

ByteArray SslSocket::encodeOutgoing(ByteArray data)
{
    const std::size_t size = data.remainingSize();
    switch (m_phase) {
    case Phase::Plain:
        return track(std::move(data), size);
    case Phase::Pending:
    case Phase::Handshake:
        m_pendingPlaintext.insert(m_pendingPlaintext.end(), data.remainingData(), data.remainingData() + size);
        return {};
    case Phase::Encrypted:
        return encrypt(data.remainingData(), size);
    }
    return {};
}

ByteArray SslSocket::encrypt(const std::byte* data, std::size_t size)
{
    std::size_t offset = 0;
    while (offset < size) {
        ERR_clear_error();
        const int chunk = static_cast<int>(std::min(size - offset, kChunkSize));
        // A memory BIO takes everything, so anything but success is fatal.
        if (SSL_write(m_session->ssl.get(), data + offset, chunk) != chunk) {
            fail(opensslError("TLS write failed"));
            return {};
        }
        offset += static_cast<std::size_t>(chunk);
    }
    return track(takeCiphertext(), size);
}

ByteArray SslSocket::takeCiphertext()
{
    ByteArray::Storage wire(BIO_ctrl_pending(m_session->output));
    if (! wire.empty()) {
        const int read = BIO_read(m_session->output, wire.data(), static_cast<int>(wire.size()));
        wire.resize(read > 0 ? static_cast<std::size_t>(read) : 0);
    }
    return ByteArray(std::move(wire));
}

ByteArray SslSocket::track(ByteArray wire, std::size_t plain)
{
    if (wire.remainingSize() > 0) {
        m_segments.push_back({wire.remainingSize(), plain});
    }
    return wire;
}

void SslSocket::flushCiphertext() { writeRaw(track(takeCiphertext(), 0)); }

void SslSocket::onBytesSent(std::size_t wireBytes)
{
    std::size_t plain = 0;
    while (wireBytes > 0 && ! m_segments.empty()) {
        Segment& segment = m_segments.front();
        const std::size_t consumed = std::min(wireBytes, segment.wire);
        segment.wire -= consumed;
        wireBytes -= consumed;
        if (segment.wire == 0) {
            plain += segment.plain;
            m_segments.pop_front();
        }
    }

    if (plain > 0) {
        notifyBytesWritten(plain);
    }
}

void SslSocket::onAboutToClose()
{
    if (m_phase == Phase::Encrypted) {
        m_phase = Phase::Plain;  // Sends close_notify once.
        SSL_shutdown(m_session->ssl.get());
        flushCiphertext();
    }
}

void SslSocket::onConnectionClosed() { resetSession(); }

void SslSocket::resetSession()
{
    m_session.reset();
    m_phase = Phase::Plain;
    m_pendingPlaintext.clear();
    m_segments.clear();
    ++m_sessionId;
}

void SslSocket::fail(const std::string& message)
{
    reportError(message);
    close();
}

void SslSocket::reportError(std::string message)
{
    if (EventLoop* loop = ownerEventLoop()) {
        loop->post([self = NodePtr<SslSocket>(this), message = std::move(message)]() {
            if (self) {
                self->errorOccurred.emit(message);
            }
        });
        return;
    }
    errorOccurred.emit(message);
}

}  // namespace snf
