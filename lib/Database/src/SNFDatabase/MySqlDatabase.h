#pragma once

/**
 * @file MySqlDatabase.h
 * @brief MySQL implementation of the SQL database interface.
 * @ingroup SNFDatabase
 */

#include <SNFCore/Connection.h>
#include <SNFCore/Timer.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

#include "SNFDatabase/SqlDatabase.h"

namespace snf {

class MySqlQueryDriver;

/**
 * @class MySqlDatabase
 * @ingroup SNFDatabase
 * @brief SQL database connection backed by libmysqlclient.
 *
 * It can be moved to a ThreadPool worker, or to a TaskPool as a child of a
 * PooledNode. The open connection, the ping timer and the attempts to reconnect
 * move with it, and its signals are then emitted on the new owner.
 *
 * As with any Node, use it only on its owner once it has moved: that includes
 * isOpen(), isReconnecting() and the destructor. Destroy its SqlQuery objects
 * before moving it, and do not move it from a slot of its own signals.
 */
class MySqlDatabase : public SqlDatabase
{
public:
    /**
     * @enum FeatureFlag
     * @brief Flags to enable optional features for the database connection.
     *
     * This enumeration defines the optional features that can be enabled for the
     * `MySqlDatabase` class. These features control specific behaviors such as
     * connection monitoring and automatic reconnection.
     */
    enum FeatureFlag : std::uint32_t {
        NoFeatures = 0,          /**< No optional features are enabled. */
        PingTimeout = 1U << 0,   /**< Enables periodic ping checks to verify the connection status. */
        /** Reconnects once if the connection is lost. With PingTimeout, it also keeps trying after a failed attempt or
            a failed open(), see isReconnecting(). Each attempt blocks
            the owner thread for up to `connectTimeout`, or 5 seconds if it is zero. If that thread cannot wait, move
            the database to a ThreadPool worker or use SqlConnectionPool. */
        AutoReconnect = 1U << 1,
    };

    using FeatureFlags = std::uint32_t;

    /**
     * @enum SslMode
     * @brief TLS policy of the connection. The values match the `ssl-mode` values of the MySQL client.
     *
     * Only `VerifyCa` and `VerifyIdentity` check the server certificate, and both need `sslCa` or `sslCaPath`.
     * Any value other than `Default` needs a client library with `MYSQL_OPT_SSL_MODE`. MariaDB Connector/C does not
     * have it, so `open()` fails there.
     */
    enum class SslMode {
        Default,        /**< The option is not passed: the client library decides. */
        Disabled,       /**< Never use TLS. */
        Preferred,      /**< Use TLS if the server supports it, otherwise connect without it. */
        Required,       /**< Fail if the server does not support TLS. */
        VerifyCa,       /**< As `Required`, and the server certificate must be signed by a trusted CA. */
        VerifyIdentity, /**< As `VerifyCa`, and the certificate must match the host name. */
    };

    /** @brief Who makes a client library or a server. */
    enum class Product {
        Unknown,
        MySql,   /**< MySQL and the servers based on it, such as Galera Cluster for MySQL and Percona Server. */
        MariaDb, /**< MariaDB Server, or MariaDB Connector/C as a client library. */
    };

    /** @brief Version of a client library or of a server. */
    struct Version {
        Product product = Product::Unknown;
        unsigned int number = 0;  ///< major * 10000 + minor * 100 + patch: 80035 for 8.0.35. Zero if unknown.
        std::string text;         ///< As the library or the server reports it, for example "8.0.35-26.16".
    };

    struct ConnectionOptions {
        /// The client library uses the Unix socket, not `port`, for "localhost".
        std::string hostName = "127.0.0.1";
        unsigned int port = 3306;
        std::string databaseName;
        std::string userName;
        std::string password;
        /// Timeouts passed to the client library. Zero keeps the library default, except that the automatic attempts
        /// to reconnect then use a connectTimeout of 5 seconds.
        std::chrono::seconds connectTimeout{0};
        std::chrono::seconds readTimeout{0};
        std::chrono::seconds writeTimeout{0};
        /// TLS options passed to the client library. An empty string is not passed.
        /// The files and the ciphers do not make TLS mandatory: set `sslMode` for that.
        SslMode sslMode = SslMode::Default;
        std::string sslCa;      ///< File with the trusted CA certificates (PEM).
        std::string sslCaPath;  ///< Directory with the trusted CA certificates (PEM).
        std::string sslCert;    ///< File with the client certificate (PEM).
        std::string sslKey;     ///< File with the client private key (PEM).
        std::string sslCipher;  ///< Allowed ciphers up to TLS 1.2, in OpenSSL format.
    };

    explicit MySqlDatabase(Node* parent = nullptr);
    explicit MySqlDatabase(ConnectionOptions options, Node* parent = nullptr);
    ~MySqlDatabase() override;

    /**
     * @brief Sets the hostname for the database connection.
     *
     * If the database connection is open, it will be closed before setting the new hostname.
     *
     * @param hostName The hostname or IP address of the database server.
     */
    void setHostName(std::string hostName);

    /**
     * @brief Retrieves the hostname of the database connection.
     *
     * @return The hostname or IP address of the database server.
     */
    const std::string& hostName() const noexcept;

    /**
     * @brief Sets the port for the database connection.
     *
     * If the database connection is open, it will be closed before setting the new port.
     *
     * @param port The port number to connect to the database server.
     */
    void setPort(unsigned int port);

    /**
     * @brief Retrieves the port of the database connection.
     *
     * @return The port number used to connect to the database server.
     */
    unsigned int port() const noexcept;

    /**
     * @brief Sets the name of the database to connect to.
     *
     * If the database connection is open, it will be closed before setting the new database name.
     *
     * @param databaseName The name of the database.
     */
    void setDatabaseName(std::string databaseName);

    /**
     * @brief Retrieves the name of the database to connect to.
     *
     * @return The name of the database.
     */
    const std::string& databaseName() const noexcept;

    /**
     * @brief Sets the username for the database connection.
     *
     * If the database connection is open, it will be closed before setting the new username.
     *
     * @param userName The username for authentication.
     */
    void setUserName(std::string userName);

    /**
     * @brief Retrieves the username for the database connection.
     *
     * @return The username used for authentication.
     */
    const std::string& userName() const noexcept;

    /**
     * @brief Sets the password for the database connection.
     *
     * If the database connection is open, it will be closed before setting the new password.
     *
     * @param password The password for authentication.
     */
    void setPassword(std::string password);

    /**
     * @brief Retrieves the password for the database connection.
     *
     * @return The password used for authentication.
     */
    const std::string& password() const noexcept;

    /**
     * @brief Sets the connection options for the database.
     *
     * If the database connection is open, it will be closed before setting the new options.
     *
     * @param options The connection options, including hostname, port, database name, username, and password.
     */
    void setConnectionOptions(ConnectionOptions options);

    /**
     * @brief Retrieves the connection options for the database.
     *
     * @return The current connection options.
     */
    const ConnectionOptions& connectionOptions() const noexcept;

    /**
     * @brief Sets the interval for the ping timer.
     *
     * The ping timer is used to periodically check the connection status.
     *
     * @param interval The interval duration for the ping timer. If the interval is negative, it will be set to zero.
     */
    void setPingInterval(Timer::Duration interval);

    /**
     * @brief Retrieves the interval for the ping timer.
     *
     * @return The interval duration for the ping timer.
     */
    Timer::Duration pingInterval() const noexcept;

    /**
     * @brief Sets the feature flags for the database connection.
     *
     * Feature flags control optional behaviors such as automatic reconnection and ping timeouts.
     *
     * @param flags The feature flags to enable.
     */
    void setFeatureFlags(FeatureFlags flags);

    /**
     * @brief Retrieves the current feature flags for the database connection.
     *
     * @return The currently enabled feature flags.
     */
    FeatureFlags featureFlags() const noexcept;

    /**
     * @brief Enables a specific feature flag for the database connection.
     *
     * @param feature The feature flag to enable.
     */
    void enableFeature(FeatureFlags feature);

    /**
     * @brief Disables a specific feature flag for the database connection.
     *
     * @param feature The feature flag to disable.
     */
    void disableFeature(FeatureFlags feature);

    /**
     * @brief Tests if a specific feature flag is enabled.
     *
     * @param feature The feature flag to test.
     * @return True if the feature flag is enabled, false otherwise.
     */
    bool testFeature(FeatureFlag feature) const noexcept;

    /**
     * @brief Opens the database connection.
     *
     * Attempts to establish a connection to the database using the current connection options.
     * If the connection is already open, it will verify the connection status.
     *
     * @return `Ok` if the connection is open, or an `Error` with code `OpenFailed` (empty database name, the client
     *         could not be initialised, the client library does not accept a timeout or a TLS option, or the server
     *         refused; `nativeCode` is `mysql_errno()`). `willReconnect` tells whether the database keeps trying by
     * itself. A failure is also emitted through `errorOccurred`.
     */
    Result<void, Error> open() override;

    /**
     * @brief Closes the database connection.
     *
     * Closes the current database connection if it is open.
     */
    void close() override;

    /**
     * @brief Checks if the database connection is open.
     *
     * @return True if the connection is open, false otherwise.
     */
    bool isOpen() const noexcept override;

    /**
     * @brief Tells whether the database is closed and will try to connect again by itself.
     *
     * It needs `AutoReconnect`, and `PingTimeout` to try more than once. Only failures that can go away are tried
     * again: the server is unreachable, shutting down, not ready or out of connections. A refused login, an invalid
     * certificate or a wrong option stops the attempts until open() is called. close() also stops them.
     *
     * The wait starts at pingInterval() and doubles up to 30 seconds, or pingInterval() if it is longer.
     * `errorOccurred` is emitted when the error changes or when the attempts stop, not for each attempt. A slot can
     * call this method to tell both cases apart. `connectionChanged` tells when the connection is back.
     */
    bool isReconnecting() const noexcept override;
    bool rollbackIfInTransaction() override;

    /**
     * @brief Sends a ping to the database server.
     *
     * This method checks the connection status by sending a ping to the database server.
     *
     * @return `Ok` if the server answered, or an `Error`: `InvalidOperation` if the database is not open,
     *         `OpenFailed` if the connection was lost (`nativeCode` is `mysql_errno()`). It is an error also if
     *         `AutoReconnect` opened a new connection, because the session state is lost: check `isOpen()`.
     */
    Result<void, Error> ping();

    /**
     * @brief Version of the client library that SNFDatabase was compiled with.
     */
    static Version compiledClientVersion();

    /**
     * @brief Version of the client library loaded in this process.
     *
     * It differs from compiledClientVersion() if the program runs on a machine with another version installed.
     * Old MariaDB Connector/C versions, such as 3.1.11, report the MariaDB version they are based on (10.5.5) here, so
     * the two functions differ there also with the same library.
     */
    static Version clientVersion();

    /**
     * @brief Version of the connected server. It costs no round trip.
     *
     * @return The version, or a default `Version` if the database is not open. It can change after a reconnection.
     */
    Version serverVersion() const;

    Signal<bool> connectionChanged;
    Signal<std::string> errorOccurred;

protected:
    std::unique_ptr<SqlQueryDriver> createQueryDriver() override;

private:
    friend class MySqlQueryDriver;

    void* handle() const noexcept;
    Result<void, Error> tryOpen(std::chrono::seconds connectTimeout);
    Result<void, Error> reconnect();
    void resetRetries();
    Result<void, Error> failOpen(const std::string& message, int nativeCode = 0);
    void closeHandle(bool emitSignal);
    void configurePingTimer();
    void onPingTimeout();
    void handleConnectionLost(std::string errorString);
    bool hasFeature(FeatureFlag feature) const noexcept;

private:
    ConnectionOptions m_options;
    void* m_handle = nullptr;
    std::uint64_t m_connectionId = 0;  ///< Changes on each successful open.
    Timer* m_pingTimer = nullptr;
    Timer::Duration m_pingInterval{std::chrono::milliseconds(30000)};
    FeatureFlags m_featureFlags = NoFeatures;
    bool m_reconnecting = false;     ///< Closed, and another attempt to connect will follow.
    Timer::Duration m_retryDelay{};  ///< Wait before the next attempt. Zero before the first failure.
    int m_reportedError = 0;         ///< Native code of the last failed attempt that was emitted.
};

inline MySqlDatabase::FeatureFlags operator|(MySqlDatabase::FeatureFlag lhs, MySqlDatabase::FeatureFlag rhs)
{
    return static_cast<MySqlDatabase::FeatureFlags>(lhs) | static_cast<MySqlDatabase::FeatureFlags>(rhs);
}

}  // namespace snf
