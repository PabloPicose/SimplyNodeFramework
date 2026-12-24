#include "SNFDatabase/SqlQuery.h"

#include <utility>

#include "SNFCore/ProfilerHooks.h"

namespace snf {

SqlQueryDriver::~SqlQueryDriver() = default;

SqlQuery::SqlQuery(SqlDatabase& database)
    : m_database(&database)
    , m_driver(database.createQueryDriver())
{
    if (! m_driver) {
        setError(SqlDatabase::DatabaseError::InvalidOperation, "Database did not create a query driver");
    }
}

SqlQuery::~SqlQuery() = default;

SqlQuery::SqlQuery(SqlQuery&&) noexcept = default;

SqlQuery& SqlQuery::operator=(SqlQuery&&) noexcept = default;

Result<void, SqlDatabase::Error> SqlQuery::exec(const std::string& sql)
{
    if (! m_driver) {
        return fail(SqlDatabase::DatabaseError::InvalidOperation, "Query has no database driver");
    }

    const profiler::detail::WorkScope profiled("query", 0, "sql");
    if (! m_driver->exec(sql)) {
        return failFromDriver();
    }

    clearError();
    return Result<void, SqlDatabase::Error>::ok();
}

Result<void, SqlDatabase::Error> SqlQuery::prepare(const std::string& sql)
{
    if (! m_driver) {
        return fail(SqlDatabase::DatabaseError::InvalidOperation, "Query has no database driver");
    }

    if (! m_driver->prepare(sql)) {
        return failFromDriver();
    }

    clearError();
    return Result<void, SqlDatabase::Error>::ok();
}

bool SqlQuery::bindValue(int index, const Variant& value)
{
    if (! m_driver) {
        setError(SqlDatabase::DatabaseError::InvalidOperation, "Query has no database driver");
        return false;
    }

    if (value.type() == Variant::Type::Color) {
        setError(SqlDatabase::DatabaseError::InvalidOperation, "Color values cannot be bound");
        return false;
    }

    if (value.type() == Variant::Type::StringList) {
        setError(SqlDatabase::DatabaseError::InvalidOperation, "String list values cannot be bound");
        return false;
    }

    if (! m_driver->bindValue(index, value)) {
        setError(m_driver->lastError(), m_driver->errorString(), m_driver->nativeError());
        return false;
    }

    return true;
}

Result<void, SqlDatabase::Error> SqlQuery::exec()
{
    if (! m_driver) {
        return fail(SqlDatabase::DatabaseError::InvalidOperation, "Query has no database driver");
    }

    const profiler::detail::WorkScope profiled("query", 0, "sql");
    if (! m_driver->execPrepared()) {
        return failFromDriver();
    }

    clearError();
    return Result<void, SqlDatabase::Error>::ok();
}

bool SqlQuery::next()
{
    if (! m_driver) {
        setError(SqlDatabase::DatabaseError::InvalidOperation, "Query has no database driver");
        return false;
    }

    const bool hasRow = m_driver->next();
    if (! hasRow && m_driver->lastError() != SqlDatabase::DatabaseError::NoError) {
        setError(m_driver->lastError(), m_driver->errorString(), m_driver->nativeError());
    }

    return hasRow;
}

void SqlQuery::finish()
{
    if (m_driver) {
        m_driver->finish();
    }
}

int SqlQuery::columnCount() const
{
    return m_driver ? m_driver->columnCount() : 0;
}

std::string SqlQuery::columnName(int column) const
{
    return m_driver ? m_driver->columnName(column) : std::string();
}

std::string SqlQuery::value(int column) const
{
    return m_driver ? m_driver->value(column) : std::string();
}

Variant SqlQuery::typedValue(int column) const
{
    return m_driver ? m_driver->typedValue(column) : Variant{};
}

bool SqlQuery::isNull(int column) const
{
    return m_driver ? m_driver->isNull(column) : true;
}

SqlDatabase::DatabaseError SqlQuery::lastError() const noexcept
{
    if (m_driver && m_lastError == SqlDatabase::DatabaseError::NoError) {
        return m_driver->lastError();
    }

    return m_lastError;
}

const std::string& SqlQuery::errorString() const noexcept
{
    if (m_driver && m_lastError == SqlDatabase::DatabaseError::NoError) {
        return m_driver->errorString();
    }

    return m_errorString;
}

int SqlQuery::nativeError() const noexcept
{
    if (m_driver && m_lastError == SqlDatabase::DatabaseError::NoError) {
        return m_driver->nativeError();
    }

    return m_nativeError;
}

void SqlQuery::clearError()
{
    m_lastError = SqlDatabase::DatabaseError::NoError;
    m_errorString.clear();
    m_nativeError = 0;
    if (m_database) {
        m_database->clearError();
    }
}

void SqlQuery::setError(SqlDatabase::DatabaseError error, std::string errorString, int nativeCode)
{
    m_lastError = error;
    m_errorString = std::move(errorString);
    m_nativeError = nativeCode;
    if (m_database) {
        m_database->setError(m_lastError, m_errorString, m_nativeError);
    }
}

Result<void, SqlDatabase::Error> SqlQuery::fail(SqlDatabase::DatabaseError error, std::string message, int nativeCode)
{
    setError(error, message, nativeCode);
    const bool willReconnect = m_database && m_database->isReconnecting();
    return Result<void, SqlDatabase::Error>::err(
        SqlDatabase::Error{error, nativeCode, std::move(message), willReconnect});
}

Result<void, SqlDatabase::Error> SqlQuery::failFromDriver()
{
    return fail(m_driver->lastError(), m_driver->errorString(), m_driver->nativeError());
}

}  // namespace snf
