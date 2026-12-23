#include "SNFDatabase/MySqlDatabase.h"

#include <mysql/errmsg.h>
#include <mysql/mysql.h>
#include <mysql/mysqld_error.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include "SNFCore/NodePtr.h"
#include "SNFDatabase/SqlQuery.h"

namespace snf {

namespace {

std::string mysqlError(MYSQL* handle, const char* fallback)
{
    if (handle == nullptr) {
        return fallback != nullptr ? std::string(fallback) : std::string();
    }

    const char* message = mysql_error(handle);
    return message != nullptr && message[0] != '\0'
        ? std::string(message)
        : std::string(fallback != nullptr ? fallback : "MySQL error");
}

// ER_CLIENT_INTERACTION_TIMEOUT: MySQL 8.0.24 and later send it before closing a connection idle for wait_timeout.
// MariaDB Connector/C does not define it.
constexpr unsigned int ClientInteractionTimeout = 4031;
constexpr unsigned int ServerOfflineMode = 3032;  // ER_SERVER_OFFLINE_MODE, not in MariaDB either

constexpr Timer::Duration MaxRetryDelay = std::chrono::seconds(30);
constexpr std::chrono::seconds DefaultReconnectTimeout{5};

bool isConnectionError(unsigned int error)
{
    return error == CR_SERVER_GONE_ERROR || error == CR_SERVER_LOST || error == CR_CONN_HOST_ERROR ||
           error == CR_CONNECTION_ERROR || error == CR_SERVER_LOST_EXTENDED || error == ClientInteractionTimeout;
}

MySqlDatabase::Version makeVersion(MySqlDatabase::Product product, const char* text)
{
    MySqlDatabase::Version version;
    if (text == nullptr) {
        return version;
    }
    version.product = product;
    version.text = text;

    unsigned int major = 0;
    unsigned int minor = 0;
    unsigned int patch = 0;
    if (std::sscanf(text, "%u.%u.%u", &major, &minor, &patch) >= 2) {
        version.number = major * 10000 + minor * 100 + patch;
    }
    return version;
}

#ifdef MARIADB_BASE_VERSION
constexpr auto ClientProduct = MySqlDatabase::Product::MariaDb;
constexpr const char* CompiledClientVersion = MARIADB_PACKAGE_VERSION;
#else
constexpr auto ClientProduct = MySqlDatabase::Product::MySql;
constexpr const char* CompiledClientVersion = LIBMYSQL_VERSION;
#endif

// Returns the name of the first option that the client library does not accept, or nullptr.
const char* setTimeouts(MYSQL* database,
                        const MySqlDatabase::ConnectionOptions& options,
                        std::chrono::seconds connectTimeout)
{
    struct Option {
        mysql_option id;
        const char* name;
        std::chrono::seconds value;
    };
    for (const Option& option : {
             Option{MYSQL_OPT_CONNECT_TIMEOUT, "MYSQL_OPT_CONNECT_TIMEOUT", connectTimeout},
             Option{MYSQL_OPT_READ_TIMEOUT, "MYSQL_OPT_READ_TIMEOUT", options.readTimeout},
             Option{MYSQL_OPT_WRITE_TIMEOUT, "MYSQL_OPT_WRITE_TIMEOUT", options.writeTimeout},
         }) {
        const auto seconds = static_cast<unsigned int>(option.value.count());
        if (option.value > std::chrono::seconds::zero() && mysql_options(database, option.id, &seconds) != 0) {
            return option.name;
        }
    }
    return nullptr;
}

bool setSslMode(MYSQL* database, MySqlDatabase::SslMode mode)
{
#ifdef MARIADB_BASE_VERSION
    // MariaDB Connector/C has no MYSQL_OPT_SSL_MODE.
    (void) database;
    return mode == MySqlDatabase::SslMode::Default;
#else
    unsigned int value = 0;
    switch (mode) {
    case MySqlDatabase::SslMode::Default:
        return true;
    case MySqlDatabase::SslMode::Disabled:
        value = SSL_MODE_DISABLED;
        break;
    case MySqlDatabase::SslMode::Preferred:
        value = SSL_MODE_PREFERRED;
        break;
    case MySqlDatabase::SslMode::Required:
        value = SSL_MODE_REQUIRED;
        break;
    case MySqlDatabase::SslMode::VerifyCa:
        value = SSL_MODE_VERIFY_CA;
        break;
    case MySqlDatabase::SslMode::VerifyIdentity:
        value = SSL_MODE_VERIFY_IDENTITY;
        break;
    }
    // libmysqlclient accepts 0 without an error, so a value outside the enumeration must be rejected here.
    return value != 0 && mysql_options(database, MYSQL_OPT_SSL_MODE, &value) == 0;
#endif
}

// Returns the name of the first option that the client library does not accept, or nullptr.
const char* setSslOptions(MYSQL* database, const MySqlDatabase::ConnectionOptions& options)
{
    if (! setSslMode(database, options.sslMode)) {
        return "MYSQL_OPT_SSL_MODE";
    }

    struct Option {
        mysql_option id;
        const char* name;
        const std::string& value;
    };
    for (const Option& option : {
             Option{MYSQL_OPT_SSL_CA, "MYSQL_OPT_SSL_CA", options.sslCa},
             Option{MYSQL_OPT_SSL_CAPATH, "MYSQL_OPT_SSL_CAPATH", options.sslCaPath},
             Option{MYSQL_OPT_SSL_CERT, "MYSQL_OPT_SSL_CERT", options.sslCert},
             Option{MYSQL_OPT_SSL_KEY, "MYSQL_OPT_SSL_KEY", options.sslKey},
             Option{MYSQL_OPT_SSL_CIPHER, "MYSQL_OPT_SSL_CIPHER", options.sslCipher},
         }) {
        if (! option.value.empty() && mysql_options(database, option.id, option.value.c_str()) != 0) {
            return option.name;
        }
    }
    return nullptr;
}

// True if trying to connect again later can work without changing any option.
bool isTemporaryOpenError(unsigned int error, const std::string& message)
{
    switch (error) {
    case CR_CONNECTION_ERROR:
    case CR_CONN_HOST_ERROR:
    case CR_UNKNOWN_HOST:  // the DNS may not be ready, as when a machine starts
    case CR_SERVER_GONE_ERROR:
    case CR_SERVER_LOST:
    case CR_SERVER_LOST_EXTENDED:
    case ER_CON_COUNT_ERROR:
    case ER_UNKNOWN_COM_ERROR:  // a Galera node that is not synchronized answers this
    case ER_SERVER_SHUTDOWN:
    case ER_TOO_MANY_USER_CONNECTIONS:
    case ER_USER_LIMIT_REACHED:
    case ServerOfflineMode:
        return true;
    case CR_SSL_CONNECTION_ERROR:
        // The same code covers a bad certificate and a server that goes away during the TLS handshake. For the
        // second, OpenSSL reports an end of file or, with no error of its own, the library number 0.
        return message.find("unexpected eof") != std::string::npos || message.find("lib(0)") != std::string::npos;
    default:
        return false;
    }
}

Variant valueToVariant(enum enum_field_types type, const std::string& text)
{
    const char* data = text.c_str();

    switch (type) {
        case MYSQL_TYPE_TINY:
        case MYSQL_TYPE_SHORT:
        case MYSQL_TYPE_LONG:
        case MYSQL_TYPE_INT24:
        case MYSQL_TYPE_LONGLONG:
        case MYSQL_TYPE_YEAR: {
            char* end = nullptr;
            errno = 0;
            const long long parsed = std::strtoll(data, &end, 10);
            if (errno == 0 && end != data) {
                return static_cast<std::int64_t>(parsed);
            }
            return std::string(data);
        }
        case MYSQL_TYPE_FLOAT:
        case MYSQL_TYPE_DOUBLE:
        case MYSQL_TYPE_DECIMAL:
        case MYSQL_TYPE_NEWDECIMAL: {
            char* end = nullptr;
            errno = 0;
            const double parsed = std::strtod(data, &end);
            if (errno == 0 && end != data) {
                return parsed;
            }
            return std::string(data);
        }
        case MYSQL_TYPE_BIT:
            // BIT values arrive as raw bytes, not as digits.
            return text.find_first_not_of('\0') != std::string::npos;
        default:
            return text;
    }
}

// bool in MySQL 8, my_bool in MariaDB.
using BindFlag = std::remove_pointer_t<decltype(MYSQL_BIND::is_null)>;

// Shortest text that reads back as the same number, as the text protocol does.
template <typename T>
std::string realToString(T value, int minDigits, int maxDigits)
{
    char buffer[64] = {};
    for (int digits = minDigits; digits <= maxDigits; ++digits) {
        std::snprintf(buffer, sizeof(buffer), "%.*g", digits, static_cast<double>(value));
        if (static_cast<T>(std::strtod(buffer, nullptr)) == value) {
            break;
        }
    }
    return buffer;
}

struct ParameterBuffer {
    long long integer = 0;
    double real = 0.0;
    signed char boolean = 0;
    unsigned long length = 0;
};

struct ColumnBuffer {
    long long integer = 0;
    float single = 0.0F;
    double real = 0.0;
    unsigned long length = 0;
    BindFlag isNull = 0;
    BindFlag truncated = 0;
};

}  // namespace

class MySqlQueryDriver final : public SqlQueryDriver
{
public:
    explicit MySqlQueryDriver(MySqlDatabase& database) : m_database(&database) {}

    ~MySqlQueryDriver() override { discard(); }

    bool exec(const std::string& sql) override
    {
        discard();
        clearError();

        MYSQL* database = m_database ? static_cast<MYSQL*>(m_database->handle()) : nullptr;
        if (database == nullptr) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "MySQL database is not open");
            return false;
        }

        if (mysql_real_query(database, sql.data(), static_cast<unsigned long>(sql.size())) != 0) {
            return connectionFailure(database, "MySQL query failed");
        }

        if (mysql_field_count(database) != 0) {
            m_result = mysql_store_result(database);
            if (m_result == nullptr) {
                return connectionFailure(database, "Failed to store MySQL result");
            }
        }

        return drainExtraResults(database);
    }

    bool prepare(const std::string& sql) override
    {
        discard();
        clearError();

        MYSQL* database = m_database ? static_cast<MYSQL*>(m_database->handle()) : nullptr;
        if (database == nullptr) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "MySQL database is not open");
            return false;
        }

        m_statement = mysql_stmt_init(database);
        if (m_statement == nullptr) {
            return connectionFailure(database, "Failed to initialize MySQL statement");
        }
        m_connectionId = m_database->m_connectionId;

        if (mysql_stmt_prepare(m_statement, sql.data(), static_cast<unsigned long>(sql.size())) != 0) {
            statementFailure("Failed to prepare MySQL statement");
            discard();
            return false;
        }

        m_parameters.assign(mysql_stmt_param_count(m_statement), std::nullopt);
        return true;
    }

    bool bindValue(int index, const Variant& value) override
    {
        clearError();

        if (m_statement == nullptr) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "No prepared statement");
            return false;
        }

        if (index < 0 || static_cast<std::size_t>(index) >= m_parameters.size()) {
            setError(SqlDatabase::DatabaseError::InvalidOperation,
                     "Parameter index " + std::to_string(index) + " is out of range");
            return false;
        }

        m_parameters[static_cast<std::size_t>(index)] = value;
        return true;
    }

    bool execPrepared() override
    {
        clearError();

        if (m_statement == nullptr) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "No prepared statement");
            return false;
        }

        finish();

        if (! statementConnected()) {
            setError(SqlDatabase::DatabaseError::InvalidOperation,
                     "MySQL connection was closed after the statement was prepared");
            return false;
        }

        std::vector<MYSQL_BIND> binds(m_parameters.size());
        std::vector<ParameterBuffer> buffers(m_parameters.size());
        for (std::size_t i = 0; i < m_parameters.size(); ++i) {
            if (! m_parameters[i]) {
                setError(SqlDatabase::DatabaseError::InvalidOperation,
                         "No value bound to parameter " + std::to_string(i));
                return false;
            }
            bindParameter(*m_parameters[i], binds[i], buffers[i]);
        }

        if (! binds.empty() && mysql_stmt_bind_param(m_statement, binds.data()) != 0) {
            return statementFailure("Failed to bind MySQL parameters");
        }

        if (mysql_stmt_execute(m_statement) != 0) {
            return statementFailure("MySQL statement failed");
        }
        m_executed = true;

        if (mysql_stmt_field_count(m_statement) == 0) {
            return true;
        }

        m_result = mysql_stmt_result_metadata(m_statement);
        if (m_result == nullptr) {
            return statementFailure("Failed to read MySQL result metadata");
        }

        return bindColumns();
    }

    bool next() override
    {
        clearError();

        if (m_result == nullptr) {
            return false;
        }

        return m_executed ? nextPrepared() : nextText();
    }

    void finish() override
    {
        if (m_result != nullptr) {
            mysql_free_result(m_result);
            m_result = nullptr;
        }

        if (m_executed && statementConnected()) {
            mysql_stmt_free_result(m_statement);
            // Stored procedures return extra result sets that must be drained.
            while (mysql_stmt_next_result(m_statement) == 0) {
                mysql_stmt_free_result(m_statement);
            }
        }
        m_executed = false;
        m_row.clear();
    }

    int columnCount() const override
    {
        return m_result != nullptr ? static_cast<int>(mysql_num_fields(m_result)) : 0;
    }

    std::string columnName(int column) const override
    {
        if (column < 0 || column >= columnCount()) {
            return {};
        }

        const MYSQL_FIELD* fields = mysql_fetch_fields(m_result);
        return fields != nullptr && fields[column].name != nullptr
            ? std::string(fields[column].name)
            : std::string();
    }

    std::string value(int column) const override
    {
        return isNull(column) ? std::string() : *m_row[static_cast<std::size_t>(column)];
    }

    Variant typedValue(int column) const override
    {
        if (isNull(column)) {
            return {};
        }

        const MYSQL_FIELD* fields = mysql_fetch_fields(m_result);
        if (fields == nullptr) {
            return value(column);
        }

        return valueToVariant(fields[column].type, value(column));
    }

    bool isNull(int column) const override
    {
        return column < 0 || static_cast<std::size_t>(column) >= m_row.size()
            || ! m_row[static_cast<std::size_t>(column)];
    }

    SqlDatabase::DatabaseError lastError() const noexcept override
    {
        return m_lastError;
    }

    const std::string& errorString() const noexcept override
    {
        return m_errorString;
    }

    int nativeError() const noexcept override { return m_nativeError; }

private:
    // CALL returns more results after the first one. Until they are read, the connection rejects any other query.
    bool drainExtraResults(MYSQL* database)
    {
        int status = 0;
        while ((status = mysql_next_result(database)) == 0) {
            MYSQL_RES* extra = mysql_store_result(database);
            if (extra == nullptr && mysql_field_count(database) != 0) {
                status = 1;
                break;
            }
            mysql_free_result(extra);
        }
        if (status > 0) {
            finish();
            return connectionFailure(database, "Failed to read the MySQL results");
        }
        return true;
    }

    static void bindParameter(const Variant& value, MYSQL_BIND& bind, ParameterBuffer& buffer)
    {
        switch (value.type()) {
            case Variant::Type::Bool:
                buffer.boolean = value.toBool() ? 1 : 0;
                bind.buffer_type = MYSQL_TYPE_TINY;
                bind.buffer = &buffer.boolean;
                break;
            case Variant::Type::Int64:
                buffer.integer = value.toInt64();
                bind.buffer_type = MYSQL_TYPE_LONGLONG;
                bind.buffer = &buffer.integer;
                break;
            case Variant::Type::Double:
                buffer.real = value.toDouble();
                bind.buffer_type = MYSQL_TYPE_DOUBLE;
                bind.buffer = &buffer.real;
                break;
            case Variant::Type::String: {
                const std::string& text = *value.get<std::string>();
                buffer.length = static_cast<unsigned long>(text.size());
                bind.buffer_type = MYSQL_TYPE_STRING;
                // The client library only reads from parameter buffers.
                bind.buffer = const_cast<char*>(text.data());
                bind.buffer_length = buffer.length;
                bind.length = &buffer.length;
                break;
            }
            default:
                bind.buffer_type = MYSQL_TYPE_NULL;
                break;
        }
    }

    bool bindColumns()
    {
        const unsigned int count = mysql_num_fields(m_result);
        const MYSQL_FIELD* fields = mysql_fetch_fields(m_result);
        m_columns.assign(count, MYSQL_BIND{});
        m_columnBuffers.assign(count, ColumnBuffer{});

        for (unsigned int i = 0; i < count; ++i) {
            MYSQL_BIND& bind = m_columns[i];
            ColumnBuffer& buffer = m_columnBuffers[i];
            bind.is_null = &buffer.isNull;
            bind.length = &buffer.length;
            bind.error = &buffer.truncated;

            switch (fields[i].type) {
                case MYSQL_TYPE_TINY:
                case MYSQL_TYPE_SHORT:
                case MYSQL_TYPE_LONG:
                case MYSQL_TYPE_INT24:
                case MYSQL_TYPE_LONGLONG:
                case MYSQL_TYPE_YEAR:
                    bind.buffer_type = MYSQL_TYPE_LONGLONG;
                    bind.buffer = &buffer.integer;
                    bind.is_unsigned = (fields[i].flags & UNSIGNED_FLAG) != 0;
                    break;
                case MYSQL_TYPE_FLOAT:
                    bind.buffer_type = MYSQL_TYPE_FLOAT;
                    bind.buffer = &buffer.single;
                    break;
                case MYSQL_TYPE_DOUBLE:
                    bind.buffer_type = MYSQL_TYPE_DOUBLE;
                    bind.buffer = &buffer.real;
                    break;
                default:
                    // Variable length: fetched column by column once the size is known.
                    bind.buffer_type = MYSQL_TYPE_STRING;
                    break;
            }
        }

        if (mysql_stmt_bind_result(m_statement, m_columns.data()) != 0) {
            return statementFailure("Failed to bind MySQL result");
        }

        if (mysql_stmt_store_result(m_statement) != 0) {
            return statementFailure("Failed to store MySQL result");
        }

        return true;
    }

    bool nextText()
    {
        const MYSQL_ROW row = mysql_fetch_row(m_result);
        if (row == nullptr) {
            finish();
            return false;
        }

        const unsigned long* lengths = mysql_fetch_lengths(m_result);
        const unsigned int count = mysql_num_fields(m_result);
        m_row.assign(count, std::nullopt);
        for (unsigned int i = 0; i < count; ++i) {
            if (row[i] != nullptr) {
                m_row[i] = std::string(row[i], lengths[i]);
            }
        }
        return true;
    }

    bool nextPrepared()
    {
        if (! statementConnected()) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "MySQL connection was closed");
            finish();
            return false;
        }

        const int result = mysql_stmt_fetch(m_statement);
        if (result == MYSQL_NO_DATA) {
            finish();
            return false;
        }

        if (result != 0 && result != MYSQL_DATA_TRUNCATED) {
            statementFailure("Failed to fetch MySQL row");
            finish();
            return false;
        }

        m_row.assign(m_columns.size(), std::nullopt);
        for (std::size_t i = 0; i < m_columns.size(); ++i) {
            const MYSQL_BIND& bind = m_columns[i];
            const ColumnBuffer& buffer = m_columnBuffers[i];
            if (buffer.isNull) {
                continue;
            }

            if (bind.buffer_type == MYSQL_TYPE_LONGLONG) {
                m_row[i] = bind.is_unsigned ? std::to_string(static_cast<unsigned long long>(buffer.integer))
                                            : std::to_string(buffer.integer);
            } else if (bind.buffer_type == MYSQL_TYPE_FLOAT) {
                m_row[i] = realToString(buffer.single, 6, 9);
            } else if (bind.buffer_type == MYSQL_TYPE_DOUBLE) {
                m_row[i] = realToString(buffer.real, 15, 17);
            } else {
                std::string text(buffer.length, '\0');
                if (! text.empty()) {
                    unsigned long length = 0;
                    MYSQL_BIND column{};
                    column.buffer_type = MYSQL_TYPE_STRING;
                    column.buffer = text.data();
                    column.buffer_length = static_cast<unsigned long>(text.size());
                    column.length = &length;
                    if (mysql_stmt_fetch_column(m_statement, &column, static_cast<unsigned int>(i), 0) != 0) {
                        statementFailure("Failed to fetch MySQL column");
                        finish();
                        return false;
                    }
                }
                m_row[i] = std::move(text);
            }
        }
        return true;
    }

    // A statement is detached from the server once its connection is closed.
    bool statementConnected() const
    {
        return m_statement != nullptr && m_database && m_database->isOpen() &&
               m_connectionId == m_database->m_connectionId;
    }

    bool connectionFailure(MYSQL* database, const char* fallback)
    {
        return failure(mysql_errno(database), mysqlError(database, fallback));
    }

    bool statementFailure(const char* fallback)
    {
        const char* message = mysql_stmt_error(m_statement);
        return failure(mysql_stmt_errno(m_statement),
                       message != nullptr && message[0] != '\0' ? message : fallback);
    }

    bool failure(unsigned int error, const std::string& message)
    {
        setError(SqlDatabase::DatabaseError::QueryFailed, message, static_cast<int>(error));
        if (m_database && isConnectionError(error)) {
            m_database->handleConnectionLost(message);
        }
        return false;
    }

    void discard()
    {
        finish();
        if (m_statement != nullptr) {
            mysql_stmt_close(m_statement);
            m_statement = nullptr;
        }
        m_parameters.clear();
    }

    void clearError()
    {
        m_lastError = SqlDatabase::DatabaseError::NoError;
        m_errorString.clear();
        m_nativeError = 0;
    }

    void setError(SqlDatabase::DatabaseError error, std::string errorString, int nativeCode = 0)
    {
        m_lastError = error;
        m_errorString = std::move(errorString);
        m_nativeError = nativeCode;
    }

private:
    NodePtr<MySqlDatabase> m_database;  ///< Null once the database is deleted, also by one of its slots.
    MYSQL_RES* m_result = nullptr;  ///< Stored result, or result metadata of a prepared statement.
    MYSQL_STMT* m_statement = nullptr;
    bool m_executed = false;  ///< The current result belongs to m_statement.
    std::uint64_t m_connectionId = 0;
    std::vector<std::optional<Variant>> m_parameters;
    std::vector<MYSQL_BIND> m_columns;
    std::vector<ColumnBuffer> m_columnBuffers;
    std::vector<std::optional<std::string>> m_row;
    SqlDatabase::DatabaseError m_lastError = SqlDatabase::DatabaseError::NoError;
    std::string m_errorString;
    int m_nativeError = 0;
};

MySqlDatabase::MySqlDatabase(Node* parent)
    : SqlDatabase(parent)
{
    m_pingTimer = new Timer(this);
    m_pingTimer->timeout.connect(NodePtr<MySqlDatabase>(this), &MySqlDatabase::onPingTimeout);
}

MySqlDatabase::MySqlDatabase(ConnectionOptions options, Node* parent)
    : SqlDatabase(parent)
    , m_options(std::move(options))
{
    m_pingTimer = new Timer(this);
    m_pingTimer->timeout.connect(NodePtr<MySqlDatabase>(this), &MySqlDatabase::onPingTimeout);
}

MySqlDatabase::~MySqlDatabase()
{
    if (m_pingTimer != nullptr) {
        m_pingTimer->stop();
    }
    closeHandle(false);
}

void MySqlDatabase::setHostName(std::string hostName)
{
    if (isOpen()) {
        close();
    }
    m_options.hostName = std::move(hostName);
    clearError();
}

const std::string& MySqlDatabase::hostName() const noexcept
{
    return m_options.hostName;
}

void MySqlDatabase::setPort(unsigned int port)
{
    if (isOpen()) {
        close();
    }
    m_options.port = port;
    clearError();
}

unsigned int MySqlDatabase::port() const noexcept
{
    return m_options.port;
}

void MySqlDatabase::setDatabaseName(std::string databaseName)
{
    if (isOpen()) {
        close();
    }
    m_options.databaseName = std::move(databaseName);
    clearError();
}

const std::string& MySqlDatabase::databaseName() const noexcept
{
    return m_options.databaseName;
}

void MySqlDatabase::setUserName(std::string userName)
{
    if (isOpen()) {
        close();
    }
    m_options.userName = std::move(userName);
    clearError();
}

const std::string& MySqlDatabase::userName() const noexcept
{
    return m_options.userName;
}

void MySqlDatabase::setPassword(std::string password)
{
    if (isOpen()) {
        close();
    }
    m_options.password = std::move(password);
    clearError();
}

const std::string& MySqlDatabase::password() const noexcept
{
    return m_options.password;
}

void MySqlDatabase::setConnectionOptions(ConnectionOptions options)
{
    if (isOpen()) {
        close();
    }
    m_options = std::move(options);
    clearError();
}

const MySqlDatabase::ConnectionOptions& MySqlDatabase::connectionOptions() const noexcept
{
    return m_options;
}

void MySqlDatabase::setPingInterval(Timer::Duration interval)
{
    if (interval < Timer::Duration::zero()) {
        interval = Timer::Duration::zero();
    }

    m_pingInterval = interval;
    if (m_reconnecting) {
        m_retryDelay = interval;
    }
    configurePingTimer();
}

Timer::Duration MySqlDatabase::pingInterval() const noexcept
{
    return m_pingInterval;
}

void MySqlDatabase::setFeatureFlags(FeatureFlags flags)
{
    m_featureFlags = flags;
    if (! hasFeature(AutoReconnect) || ! hasFeature(PingTimeout)) {
        m_reconnecting = false;
    }
    configurePingTimer();
}

MySqlDatabase::FeatureFlags MySqlDatabase::featureFlags() const noexcept
{
    return m_featureFlags;
}

void MySqlDatabase::enableFeature(FeatureFlags feature)
{
    setFeatureFlags(m_featureFlags | feature);
}

void MySqlDatabase::disableFeature(FeatureFlags feature)
{
    setFeatureFlags(m_featureFlags & ~feature);
}

bool MySqlDatabase::testFeature(FeatureFlag feature) const noexcept
{
    return hasFeature(feature);
}

Result<void, SqlDatabase::Error> MySqlDatabase::open()
{
    resetRetries();
    return tryOpen(m_options.connectTimeout);
}

Result<void, SqlDatabase::Error> MySqlDatabase::reconnect()
{
    // Nobody asked for this attempt now, so it must not block the thread for as long as the library wants.
    const bool isSet = m_options.connectTimeout > std::chrono::seconds::zero();
    return tryOpen(isSet ? m_options.connectTimeout : DefaultReconnectTimeout);
}

void MySqlDatabase::resetRetries()
{
    m_retryDelay = Timer::Duration::zero();
    m_reportedError = 0;
}

Result<void, SqlDatabase::Error> MySqlDatabase::tryOpen(std::chrono::seconds connectTimeout)
{
    NodePtr<MySqlDatabase> self(this);

    if (isOpen()) {
        MYSQL* database = static_cast<MYSQL*>(handle());
        if (database != nullptr && mysql_ping(database) == 0) {
            clearError();
            configurePingTimer();
            return Result<void, Error>::ok();
        }

        const std::string message = mysqlError(database, "MySQL ping failed");
        auto result =
            fail(DatabaseError::OpenFailed, message, database != nullptr ? static_cast<int>(mysql_errno(database)) : 0);
        closeHandle(true);
        if (! self) {
            return result;
        }
    }

    closeHandle(false);

    if (m_options.databaseName.empty()) {
        return failOpen("MySQL database name is empty");
    }

    // mysql_init() initializes the library on first use, but that is not thread-safe.
    static std::once_flag libraryInitialized;
    std::call_once(libraryInitialized, []() { mysql_library_init(0, nullptr, nullptr); });

    MYSQL* database = mysql_init(nullptr);
    if (database == nullptr) {
        return failOpen("Failed to initialize MySQL connection");
    }

#ifdef MARIADB_BASE_VERSION
    const bool reconnect = false;
    mysql_options(database, MYSQL_OPT_RECONNECT, &reconnect);
#endif
    // libmysqlclient does not reconnect by default, and the latest 8.0 versions write a warning if the option is used.

    const char* rejected = setTimeouts(database, m_options, connectTimeout);
    if (rejected == nullptr) {
        rejected = setSslOptions(database, m_options);
    }
    if (rejected != nullptr) {
        const std::string message = std::string("The MySQL client library does not accept the option ") + rejected +
                                    " (version " + clientVersion().text + ")";
        const int nativeCode = static_cast<int>(mysql_errno(database));
        mysql_close(database);
        return failOpen(message, nativeCode);
    }

    if (mysql_real_connect(database,
                           m_options.hostName.c_str(),
                           m_options.userName.c_str(),
                           m_options.password.c_str(),
                           m_options.databaseName.c_str(),
                           m_options.port,
                           nullptr,
                           0)
        == nullptr)
    {
        const std::string message = mysqlError(database, "Failed to open MySQL database");
        const int nativeCode = static_cast<int>(mysql_errno(database));
        mysql_close(database);
        return failOpen(message, nativeCode);
    }

    // Without it, text would be stored and read in another encoding with no error.
    if (mysql_set_character_set(database, "utf8mb4") != 0) {
        const std::string message = mysqlError(database, "Failed to set the utf8mb4 character set");
        const int nativeCode = static_cast<int>(mysql_errno(database));
        mysql_close(database);
        return failOpen(message, nativeCode);
    }

    m_handle = database;
    ++m_connectionId;
    m_reconnecting = false;
    resetRetries();
    clearError();
    configurePingTimer();
    connectionChanged.emit(true);
    if (! self) {
        return Result<void, Error>::err(
            Error{DatabaseError::OpenFailed, 0, "The MySQL database was deleted while it opened"});
    }
    return Result<void, Error>::ok();
}

Result<void, SqlDatabase::Error> MySqlDatabase::failOpen(const std::string& message, int nativeCode)
{
    m_reconnecting = hasFeature(AutoReconnect) && hasFeature(PingTimeout) &&
                     isTemporaryOpenError(static_cast<unsigned int>(nativeCode), message);
    if (m_reconnecting) {
        const Timer::Duration limit = std::max(m_pingInterval, MaxRetryDelay);
        m_retryDelay = m_retryDelay == Timer::Duration::zero() ? m_pingInterval : std::min(m_retryDelay * 2, limit);
    }
    configurePingTimer();

    // Recorded before the signal: a slot may delete the database.
    auto result = fail(DatabaseError::OpenFailed, message, nativeCode);
    if (! m_reconnecting || nativeCode != m_reportedError) {
        m_reportedError = nativeCode;
        errorOccurred.emit(message);
    }
    return result;
}

void MySqlDatabase::close()
{
    m_reconnecting = false;
    if (m_pingTimer != nullptr) {
        m_pingTimer->stop();
    }
    closeHandle(true);
}

bool MySqlDatabase::isOpen() const noexcept
{
    return m_handle != nullptr;
}

bool MySqlDatabase::isReconnecting() const noexcept { return m_reconnecting; }

bool MySqlDatabase::rollbackIfInTransaction()
{
    const MYSQL* database = static_cast<MYSQL*>(handle());
    // The status comes with each server reply, so this costs no round trip when there is nothing to do.
    if (database == nullptr || (database->server_status & SERVER_STATUS_IN_TRANS) == 0) {
        return true;
    }

    return execute("ROLLBACK").isOk();
}

Result<void, SqlDatabase::Error> MySqlDatabase::ping()
{
    MYSQL* database = static_cast<MYSQL*>(handle());
    if (database == nullptr) {
        return fail(DatabaseError::InvalidOperation, "MySQL database is not open");
    }

    if (mysql_ping(database) == 0) {
        clearError();
        return Result<void, Error>::ok();
    }

    const std::string message = mysqlError(database, "MySQL ping failed");
    const int nativeCode = static_cast<int>(mysql_errno(database));
    NodePtr<MySqlDatabase> self(this);
    handleConnectionLost(message);
    if (! self) {
        return Result<void, Error>::err(Error{DatabaseError::OpenFailed, nativeCode, message});
    }
    // After the attempt to reconnect, so that the error tells whether more will follow.
    return fail(DatabaseError::OpenFailed, message, nativeCode);
}

MySqlDatabase::Version MySqlDatabase::compiledClientVersion()
{
    return makeVersion(ClientProduct, CompiledClientVersion);
}

MySqlDatabase::Version MySqlDatabase::clientVersion() { return makeVersion(ClientProduct, mysql_get_client_info()); }

MySqlDatabase::Version MySqlDatabase::serverVersion() const
{
    MYSQL* database = static_cast<MYSQL*>(handle());
    const char* text = database != nullptr ? mysql_get_server_info(database) : nullptr;
    if (text == nullptr) {
        return {};
    }

    const std::string info = text;
    if (info.find("MariaDB") == std::string::npos) {
        return makeVersion(Product::MySql, text);
    }
    // MariaDB 10 puts "5.5.5-" before its version. MariaDB Connector/C removes it, libmysqlclient does not.
    const std::string prefix = "5.5.5-";
    return makeVersion(Product::MariaDb, info.compare(0, prefix.size(), prefix) == 0 ? text + prefix.size() : text);
}

std::unique_ptr<SqlQueryDriver> MySqlDatabase::createQueryDriver()
{
    return std::make_unique<MySqlQueryDriver>(*this);
}

void* MySqlDatabase::handle() const noexcept
{
    return m_handle;
}

void MySqlDatabase::closeHandle(bool emitSignal)
{
    MYSQL* database = static_cast<MYSQL*>(m_handle);
    m_handle = nullptr;

    if (database != nullptr) {
        mysql_close(database);
        if (emitSignal) {
            connectionChanged.emit(false);
        }
    }
}

void MySqlDatabase::configurePingTimer()
{
    if (m_pingTimer == nullptr) {
        return;
    }

    if (! hasFeature(PingTimeout) || (! isOpen() && ! m_reconnecting)) {
        m_pingTimer->stop();
        return;
    }

    m_pingTimer->setInterval(isOpen() ? m_pingInterval : m_retryDelay);
    if (! m_pingTimer->isActive()) {
        m_pingTimer->start();
    }
}

void MySqlDatabase::onPingTimeout()
{
    if (m_reconnecting) {
        (void) reconnect();  // sets the timer for the next attempt, if there is one
        return;
    }

    if (! hasFeature(PingTimeout) || ! isOpen()) {
        configurePingTimer();
        return;
    }

    (void) ping();  // a failure is reported through errorOccurred
}

void MySqlDatabase::handleConnectionLost(std::string errorString)
{
    // A slot may delete the database: never touch `this` after a signal without checking.
    NodePtr<MySqlDatabase> self(this);
    const bool wasOpen = isOpen();
    if (m_pingTimer != nullptr) {
        m_pingTimer->stop();
    }
    resetRetries();
    m_reconnecting = hasFeature(AutoReconnect);
    closeHandle(wasOpen);
    if (! self) {
        return;
    }
    errorOccurred.emit(errorString);

    // A slot may also have called close(), which cancels the reconnection.
    if (self && m_reconnecting) {
        (void) reconnect();  // a failure is reported through errorOccurred
    }
}

bool MySqlDatabase::hasFeature(FeatureFlag feature) const noexcept
{
    return (m_featureFlags & static_cast<FeatureFlags>(feature)) != 0;
}

}  // namespace snf
