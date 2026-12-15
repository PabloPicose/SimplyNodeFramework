#pragma once

/**
 * @file SqlQuery.h
 * @brief SQL query facade for SNF database connections.
 * @ingroup SNFDatabase
 */

#include <SNFCore/NodePtr.h>
#include <SNFCore/Variant.h>

#include <memory>
#include <string>

#include "SNFDatabase/SqlDatabase.h"

namespace snf {

class SqlQueryDriver
{
public:
    virtual ~SqlQueryDriver();

    virtual bool exec(const std::string& sql) = 0;
    virtual bool prepare(const std::string& sql) = 0;
    virtual bool bindValue(int index, const Variant& value) = 0;
    virtual bool execPrepared() = 0;
    virtual bool next() = 0;
    virtual void finish() = 0;

    virtual int columnCount() const = 0;
    virtual std::string columnName(int column) const = 0;
    virtual std::string value(int column) const = 0;
    virtual Variant typedValue(int column) const = 0;
    virtual bool isNull(int column) const = 0;

    virtual SqlDatabase::DatabaseError lastError() const noexcept = 0;
    virtual const std::string& errorString() const noexcept = 0;

    /** @brief The code of the engine for the last error, or 0. */
    virtual int nativeError() const noexcept { return 0; }
};

/**
 * @class SqlQuery
 * @ingroup SNFDatabase
 * @brief Executes SQL statements and iterates over result rows.
 */
class SqlQuery
{
public:
    explicit SqlQuery(SqlDatabase& database);
    ~SqlQuery();

    SqlQuery(const SqlQuery&) = delete;
    SqlQuery& operator=(const SqlQuery&) = delete;

    SqlQuery(SqlQuery&&) noexcept;
    SqlQuery& operator=(SqlQuery&&) noexcept;

    /**
     * @brief Executes @p sql.
     * @return `Ok`, or an `Error`: `InvalidOperation` (no driver, or the database is not open) or `QueryFailed`
     *         (`nativeCode` is the engine's code).
     */
    Result<void, SqlDatabase::Error> exec(const std::string& sql);

    /**
     * @brief Prepares a statement with positional `?` placeholders.
     *
     * Discards any previous result, statement and bound values.
     * The statement belongs to the current connection: after the database is
     * closed or reconnected it has to be prepared again.
     *
     * @return `Ok`, or an `Error`: `InvalidOperation` (no driver, or the database is not open) or `QueryFailed`
     *         (empty statement, or the engine refused it).
     */
    Result<void, SqlDatabase::Error> prepare(const std::string& sql);

    /**
     * @brief Binds @p value to the placeholder at @p index (first one is 0).
     *
     * A Null variant is sent as SQL `NULL`. Color variants are rejected.
     * Bound values are kept between executions of the same statement.
     */
    bool bindValue(int index, const Variant& value);

    /**
     * @brief Executes the prepared statement.
     *
     * @return `Ok`, or an `Error`: `InvalidOperation` (no prepared statement, or a placeholder has no value)
     *         or `QueryFailed` (`nativeCode` is the engine's code).
     */
    Result<void, SqlDatabase::Error> exec();

    bool next();

    /** @brief Releases the current result. A prepared statement stays prepared. */
    void finish();

    int columnCount() const;
    std::string columnName(int column) const;
    std::string value(int column) const;
    Variant typedValue(int column) const;
    bool isNull(int column) const;

    SqlDatabase::DatabaseError lastError() const noexcept;
    const std::string& errorString() const noexcept;

    /** @brief The code of the engine for the last error, or 0. */
    int nativeError() const noexcept;

private:
    void clearError();
    void setError(SqlDatabase::DatabaseError error, std::string errorString, int nativeCode = 0);
    Result<void, SqlDatabase::Error> fail(SqlDatabase::DatabaseError error, std::string message, int nativeCode = 0);
    Result<void, SqlDatabase::Error> failFromDriver();

private:
    NodePtr<SqlDatabase> m_database;
    std::unique_ptr<SqlQueryDriver> m_driver;
    SqlDatabase::DatabaseError m_lastError = SqlDatabase::DatabaseError::NoError;
    std::string m_errorString;
    int m_nativeError = 0;
};

}  // namespace snf
