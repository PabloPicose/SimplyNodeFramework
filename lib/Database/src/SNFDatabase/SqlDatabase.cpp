#include "SNFDatabase/SqlDatabase.h"

#include "SNFDatabase/SqlQuery.h"

#include <utility>

namespace snf {

SqlDatabase::SqlDatabase(Node* parent)
    : Node(parent)
{
}

SqlDatabase::~SqlDatabase() = default;

Result<void, SqlDatabase::Error> SqlDatabase::execute(const std::string& sql)
{
    SqlQuery query(*this);
    auto result = query.exec(sql);
    if (result.isErr()) {
        const Error& error = result.error();
        setError(error.code, error.message, error.nativeCode);
        return result;
    }

    clearError();
    return result;
}

bool SqlDatabase::isReconnecting() const noexcept { return false; }

bool SqlDatabase::rollbackIfInTransaction()
{
    return true;
}

SqlDatabase::DatabaseError SqlDatabase::lastError() const noexcept
{
    return m_lastError;
}

const std::string& SqlDatabase::errorString() const noexcept
{
    return m_errorString;
}

int SqlDatabase::nativeError() const noexcept { return m_nativeError; }

void SqlDatabase::update()
{
}

void SqlDatabase::clearError() const
{
    m_lastError = DatabaseError::NoError;
    m_errorString.clear();
    m_nativeError = 0;
}

void SqlDatabase::setError(DatabaseError error, std::string errorString, int nativeCode) const
{
    m_lastError = error;
    m_errorString = std::move(errorString);
    m_nativeError = nativeCode;
}

Result<void, SqlDatabase::Error> SqlDatabase::fail(DatabaseError error, std::string message, int nativeCode) const
{
    setError(error, message, nativeCode);
    return Result<void, Error>::err(Error{error, nativeCode, std::move(message), isReconnecting()});
}

}  // namespace snf
