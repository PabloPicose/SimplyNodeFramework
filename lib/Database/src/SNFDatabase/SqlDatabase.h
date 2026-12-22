#pragma once

/**
 * @file SqlDatabase.h
 * @brief Abstract SQL database connection interface.
 * @ingroup SNFDatabase
 */

#include <memory>
#include <string>

#include "SNFCore/Node.h"
#include "SNFCore/Result.h"

namespace snf {

class SqlQuery;
class SqlQueryDriver;

/**
 * @class SqlDatabase
 * @ingroup SNFDatabase
 * @brief Base interface for SQL database connections.
 */
class SqlDatabase : public Node
{
public:
    enum class DatabaseError
    {
        NoError,
        OpenFailed,
        QueryFailed,
        InvalidOperation
    };

    /**
     * @brief Why an operation failed.
     *
     * `nativeCode` is the code of the engine (`mysql_errno()`, the SQLite extended result code), or 0
     * if the error does not come from it. It tells apart, for instance, a violated constraint from a
     * lost connection without parsing `message`.
     */
    struct Error {
        DatabaseError code = DatabaseError::NoError;
        int nativeCode = 0;
        std::string message;
        /// The database is closed and keeps trying to reconnect by itself. False if someone must act: call open().
        bool willReconnect = false;
    };

    explicit SqlDatabase(Node* parent = nullptr);
    ~SqlDatabase() override;

    /**
     * @brief Opens the database connection.
     *
     * This method attempts to establish a connection to the database.
     *
     * @return `Ok` if the connection is open, or an `Error` with code `OpenFailed` (empty name, or the
     *         engine refused; `nativeCode` is the engine's code).
     */
    virtual Result<void, Error> open() = 0;

    /**
     * @brief Closes the database connection.
     *
     * This method closes the current database connection if it is open.
     */
    virtual void close() = 0;

    /**
     * @brief Checks if the database connection is open.
     *
     * @return True if the connection is open, false otherwise.
     */
    virtual bool isOpen() const noexcept = 0;

    /**
     * @brief Tells whether the database is closed and will try to connect again by itself.
     *
     * Always false in a database without automatic reconnection. See MySqlDatabase::AutoReconnect.
     */
    virtual bool isReconnecting() const noexcept;

    /**
     * @brief Executes an SQL query.
     *
     * Executes the provided SQL query string on the database.
     *
     * @param sql The SQL query string to execute.
     * @return `Ok`, or an `Error`: `InvalidOperation` if the database is not open, `QueryFailed` if the engine
     *         rejected the statement (`nativeCode` is the engine's code).
     */
    Result<void, Error> execute(const std::string& sql);

    /**
     * @brief Rolls back the transaction left open on this connection, if any.
     *
     * @return False if there was one and it could not be rolled back.
     */
    virtual bool rollbackIfInTransaction();

    /**
     * @brief Retrieves the last database error.
     *
     * @return The last error that occurred as a `DatabaseError` enum value.
     */
    DatabaseError lastError() const noexcept;

    /**
     * @brief Retrieves the last error message.
     *
     * @return A string describing the last error that occurred.
     */
    const std::string& errorString() const noexcept;

    /** @brief The code of the engine for the last error, or 0. See Error::nativeCode. */
    int nativeError() const noexcept;

protected:
    void update() override;

    virtual std::unique_ptr<SqlQueryDriver> createQueryDriver() = 0;

    void clearError() const;
    void setError(DatabaseError error, std::string errorString, int nativeCode = 0) const;

    /** @brief Records the failure and returns it, for an operation that returns a Result. */
    Result<void, Error> fail(DatabaseError error, std::string message, int nativeCode = 0) const;

private:
    friend class SqlQuery;

    mutable DatabaseError m_lastError = DatabaseError::NoError;
    mutable std::string m_errorString;
    mutable int m_nativeError = 0;
};

}  // namespace snf
