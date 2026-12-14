#pragma once

/**
 * @file SslSocket.h
 * @brief TLS socket.
 * @ingroup SNFSsl
 */

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "SNFNetwork/TcpSocket.h"
#include "SNFSsl/SslConfiguration.h"
#include "SNFSsl/SslError.h"

struct ssl_st;

namespace snf {

/**
 * @class SslSocket
 * @ingroup SNFSsl
 * @brief A `TcpSocket` that can encrypt its connection with TLS.
 *
 * Once encryption starts, `write()` takes and `readAll()` returns plaintext,
 * and `bytesWritten` counts plaintext bytes. Data written before `encrypted`
 * is held back and sent after the handshake, never in the clear.
 *
 * @code
 * snf::SslSocket socket;
 * socket.encrypted.connect([&]() { socket.write("hello"); });
 * socket.sslErrors.connect([](const std::vector<snf::SslError>& errors) { ... });
 * socket.connectToHostEncrypted("example.org", 443);
 * @endcode
 *
 * @note Query methods and `ignoreSslErrors()` must be called on the owner thread.
 *       The socket is non-blocking only.
 */
class SslSocket : public TcpSocket
{
public:
    explicit SslSocket(Node* parent = nullptr);

    /** @brief Wraps a connected descriptor, which the socket then owns. */
    explicit SslSocket(int adoptedFd, Node* parent = nullptr);
    ~SslSocket() override;

    /** @brief Sets the configuration used by the next handshake. */
    void setSslConfiguration(SslConfiguration configuration);
    const SslConfiguration& sslConfiguration() const;

    /**
     * @brief Connects and starts TLS.
     * @param host           Name or address to connect to.
     * @param port           Remote port.
     * @param peerVerifyName Name the certificate must match, if different from @p host.
     */
    void connectToHostEncrypted(const std::string& host, std::uint16_t port, const std::string& peerVerifyName = {});

    /**
     * @brief Starts TLS on an already connected socket (STARTTLS).
     * @param peerVerifyName Name or address the certificate must match.
     *
     * Unread plaintext is discarded, so it cannot pass as encrypted data.
     */
    void startClientEncryption(const std::string& peerVerifyName);

    /**
     * @brief Starts TLS as the server on an already connected socket.
     *
     * The configuration needs a certificate chain and its key. Unread plaintext
     * is discarded, so it cannot pass as encrypted data.
     */
    void startServerEncryption();

    /** @brief Accepts every verification error of the current or next handshake. */
    void ignoreSslErrors();

    /** @brief Accepts exactly these errors, on every handshake of this socket. */
    void ignoreSslErrors(std::vector<SslError> errors);

    /** @brief Verification errors of the last handshake. */
    const std::vector<SslError>& handshakeErrors() const { return m_errors; }

    bool isEncrypted() const { return m_phase == Phase::Encrypted; }

    /** @brief Certificate presented by the peer in the last handshake. */
    SslCertificate peerCertificate() const;

    /** @brief Chain presented by the peer in the last handshake, leaf first. */
    std::vector<SslCertificate> peerCertificateChain() const { return m_peerChain; }

    /** @brief Negotiated version such as `TLSv1.3`, or empty if not encrypted. */
    std::string sessionProtocol() const;

    /** @brief Negotiated cipher suite, or empty if not encrypted. */
    std::string sessionCipher() const;

    /** @brief Protocol selected through ALPN, or empty. */
    std::string negotiatedProtocol() const;

    Signal<> encrypted;  ///< Emitted when the handshake succeeds.

    /**
     * @brief Emitted when verification fails.
     *
     * Emitted synchronously during the handshake: call `ignoreSslErrors()` from
     * the slot to continue, otherwise the connection is closed. A slot must
     * not `delete` the socket; use `deleteLater()`.
     */
    Signal<std::vector<SslError>> sslErrors;

protected:
    /** @cond INTERNAL */
    ByteArray decodeIncoming(ByteArray data) override;
    ByteArray encodeOutgoing(ByteArray data) override;
    void onConnectionEstablished() override;
    void onAboutToClose() override;
    void onConnectionClosed() override;
    void onBytesSent(std::size_t wireBytes) override;
    /** @endcond */

private:
    struct Session;

    enum class Phase {
        Plain,      ///< Not encrypting.
        Pending,    ///< Waiting for the TCP connection.
        Handshake,  ///< TLS handshake in progress.
        Encrypted,  ///< Application data flows.
    };

    /** @brief Links queued wire bytes to the plaintext bytes they carry. */
    struct Segment {
        std::size_t wire;
        std::size_t plain;
    };

    enum class Role {
        Client,
        Server,
    };

    static int selectAlpn(ssl_st* ssl,
                          const unsigned char** out,
                          unsigned char* outLength,
                          const unsigned char* offered,
                          unsigned int offeredLength,
                          void* serverProtocols);
    bool prepareSession(Role role, const std::string& peerVerifyName);
    void startEncryption(Role role, const std::string& peerVerifyName);
    void continueHandshake();
    void finishHandshake();
    bool acceptPeer();
    void readPlaintext(ByteArray::Storage& output);
    ByteArray encrypt(const std::byte* data, std::size_t size);
    ByteArray takeCiphertext();
    ByteArray track(ByteArray wire, std::size_t plain);
    void flushCiphertext();
    void fail(const std::string& message);
    void reportError(std::string message);
    void resetSession();

private:
    SslConfiguration m_configuration;
    std::unique_ptr<Session> m_session;
    Phase m_phase = Phase::Plain;
    Role m_role = Role::Client;
    bool m_verifyPeer = true;
    std::vector<SslError> m_errors;
    std::vector<SslError> m_expectedErrors;
    bool m_ignoreAllErrors = false;
    std::vector<SslCertificate> m_peerChain;
    ByteArray::Storage m_pendingPlaintext;
    std::deque<Segment> m_segments;
    std::uint64_t m_sessionId = 0;
};

}  // namespace snf
