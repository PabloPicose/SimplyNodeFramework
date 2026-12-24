#include "SNFDatabase/SqliteDatabase.h"

#include <sqlite3.h>

#include <optional>
#include <utility>
#include <vector>

#include "SNFCore/ProfilerHooks.h"
#include "SNFDatabase/SqlQuery.h"

namespace snf {

namespace {

bool validColumn(sqlite3_stmt* statement, int column)
{
    return statement != nullptr && column >= 0 && column < sqlite3_column_count(statement);
}

std::string columnText(sqlite3_stmt* statement, int column)
{
    const auto* text = sqlite3_column_text(statement, column);
    if (text == nullptr) {
        return {};
    }

    // The size is explicit so that embedded NUL characters are kept.
    const int size = sqlite3_column_bytes(statement, column);
    return std::string(reinterpret_cast<const char*>(text), static_cast<std::size_t>(size));
}

int bindParameter(sqlite3_stmt* statement, int position, const Variant& value)
{
    switch (value.type()) {
        case Variant::Type::Bool:
            return sqlite3_bind_int(statement, position, value.toBool() ? 1 : 0);
        case Variant::Type::Int64:
            return sqlite3_bind_int64(statement, position, value.toInt64());
        case Variant::Type::Double:
            return sqlite3_bind_double(statement, position, value.toDouble());
        case Variant::Type::String: {
            const std::string& text = *value.get<std::string>();
            return sqlite3_bind_text64(statement, position, text.data(), text.size(), SQLITE_TRANSIENT, SQLITE_UTF8);
        }
        default:
            return sqlite3_bind_null(statement, position);
    }
}

}  // namespace

class SqliteQueryDriver final : public SqlQueryDriver
{
public:
    explicit SqliteQueryDriver(SqliteDatabase& database)
        : m_database(database)
    {
    }

    ~SqliteQueryDriver() override { discard(); }

    bool exec(const std::string& sql) override
    {
        discard();
        clearError();

        sqlite3* database = m_database.handle();
        if (database == nullptr) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "SQLite database is not open");
            return false;
        }

        sqlite3_stmt* statement = nullptr;
        const int prepareResult = sqlite3_prepare_v2(database, sql.c_str(), -1, &statement, nullptr);
        if (prepareResult != SQLITE_OK) {
            setError(
                SqlDatabase::DatabaseError::QueryFailed, sqlite3_errmsg(database), sqlite3_extended_errcode(database));
            return false;
        }

        m_statement = statement;
        if (m_statement == nullptr) {
            return true;
        }

        return start(database);
    }

    bool prepare(const std::string& sql) override
    {
        discard();
        clearError();

        sqlite3* database = m_database.handle();
        if (database == nullptr) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "SQLite database is not open");
            return false;
        }

        sqlite3_stmt* statement = nullptr;
        if (sqlite3_prepare_v2(database, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK) {
            setError(
                SqlDatabase::DatabaseError::QueryFailed, sqlite3_errmsg(database), sqlite3_extended_errcode(database));
            return false;
        }

        if (statement == nullptr) {
            setError(SqlDatabase::DatabaseError::QueryFailed, "SQL statement is empty");
            return false;
        }

        m_statement = statement;
        m_prepared = true;
        m_bindings.assign(static_cast<std::size_t>(sqlite3_bind_parameter_count(statement)), std::nullopt);
        return true;
    }

    bool bindValue(int index, const Variant& value) override
    {
        clearError();

        if (! m_prepared) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "No prepared statement");
            return false;
        }

        if (index < 0 || static_cast<std::size_t>(index) >= m_bindings.size()) {
            setError(SqlDatabase::DatabaseError::InvalidOperation,
                     "Parameter index " + std::to_string(index) + " is out of range");
            return false;
        }

        m_bindings[static_cast<std::size_t>(index)] = value;
        return true;
    }

    bool execPrepared() override
    {
        clearError();

        if (! m_prepared) {
            setError(SqlDatabase::DatabaseError::InvalidOperation, "No prepared statement");
            return false;
        }

        finish();

        sqlite3* database = m_database.handle();
        // A closed connection stays allocated while it has statements, so its address cannot be reused.
        if (database == nullptr || database != sqlite3_db_handle(m_statement)) {
            setError(SqlDatabase::DatabaseError::InvalidOperation,
                     "SQLite database was closed after the statement was prepared");
            return false;
        }

        for (std::size_t i = 0; i < m_bindings.size(); ++i) {
            if (! m_bindings[i]) {
                setError(SqlDatabase::DatabaseError::InvalidOperation,
                         "No value bound to parameter " + std::to_string(i));
                return false;
            }

            if (bindParameter(m_statement, static_cast<int>(i) + 1, *m_bindings[i]) != SQLITE_OK) {
                setError(SqlDatabase::DatabaseError::QueryFailed,
                         sqlite3_errmsg(database),
                         sqlite3_extended_errcode(database));
                return false;
            }
        }

        return start(database);
    }

    bool next() override
    {
        clearError();

        if (! m_active) {
            return false;
        }

        const int stepResult = m_firstRow ? stepToFirstRow() : sqlite3_step(m_statement);
        if (stepResult == SQLITE_ROW) {
            return true;
        }

        if (stepResult == SQLITE_DONE) {
            finish();
            return false;
        }

        setError(SqlDatabase::DatabaseError::QueryFailed,
                 sqlite3_errmsg(sqlite3_db_handle(m_statement)),
                 sqlite3_extended_errcode(sqlite3_db_handle(m_statement)));
        finish();
        return false;
    }

    void finish() override
    {
        m_active = false;
        if (m_statement == nullptr) {
            return;
        }

        if (m_prepared) {
            sqlite3_reset(m_statement);
        } else {
            sqlite3_finalize(m_statement);
            m_statement = nullptr;
        }
    }

    int columnCount() const override
    {
        return m_active ? sqlite3_column_count(m_statement) : 0;
    }

    std::string columnName(int column) const override
    {
        if (! validColumn(activeStatement(), column)) {
            return {};
        }

        const char* name = sqlite3_column_name(m_statement, column);
        return name != nullptr ? std::string(name) : std::string();
    }

    std::string value(int column) const override
    {
        if (! validColumn(activeStatement(), column) || isNull(column)) {
            return {};
        }

        return columnText(m_statement, column);
    }

    Variant typedValue(int column) const override
    {
        if (! validColumn(activeStatement(), column)) {
            return {};
        }

        const int sqliteType = sqlite3_column_type(m_statement, column);
        switch (sqliteType) {
            case SQLITE_NULL:
                return {};
            case SQLITE_INTEGER:
                return static_cast<std::int64_t>(sqlite3_column_int64(m_statement, column));
            case SQLITE_FLOAT:
                return sqlite3_column_double(m_statement, column);
            case SQLITE_TEXT:
            case SQLITE_BLOB:
            default:
                // Blobs and unknown types are returned as their text representation.
                return columnText(m_statement, column);
        }
    }

    bool isNull(int column) const override
    {
        if (! validColumn(activeStatement(), column)) {
            return true;
        }

        return sqlite3_column_type(m_statement, column) == SQLITE_NULL;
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
    sqlite3_stmt* activeStatement() const
    {
        return m_active ? m_statement : nullptr;
    }

    // SQLite does here what exec() left for later: searching, sorting... The other rows
    // are not shown one by one: there may be too many.
    int stepToFirstRow()
    {
        m_firstRow = false;
        const profiler::detail::WorkScope profiled("first row", 0, "sql");
        return sqlite3_step(m_statement);
    }

    // Runs a statement without columns to completion; leaves the others for next().
    bool start(sqlite3* database)
    {
        m_active = true;
        if (sqlite3_column_count(m_statement) != 0) {
            m_firstRow = true;
            return true;
        }

        int stepResult = SQLITE_OK;
        while ((stepResult = sqlite3_step(m_statement)) == SQLITE_ROW) {
        }

        if (stepResult != SQLITE_DONE) {
            setError(
                SqlDatabase::DatabaseError::QueryFailed, sqlite3_errmsg(database), sqlite3_extended_errcode(database));
            finish();
            return false;
        }

        finish();
        return true;
    }

    void discard()
    {
        if (m_statement != nullptr) {
            sqlite3_finalize(m_statement);
            m_statement = nullptr;
        }
        m_prepared = false;
        m_active = false;
        m_bindings.clear();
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
    SqliteDatabase& m_database;
    sqlite3_stmt* m_statement = nullptr;
    bool m_prepared = false;
    bool m_active = false;
    bool m_firstRow = false;  // next() has not been called yet
    std::vector<std::optional<Variant>> m_bindings;
    SqlDatabase::DatabaseError m_lastError = SqlDatabase::DatabaseError::NoError;
    std::string m_errorString;
    int m_nativeError = 0;
};

SqliteDatabase::SqliteDatabase(Node* parent)
    : SqlDatabase(parent)
{
}

SqliteDatabase::SqliteDatabase(std::string databaseName, Node* parent)
    : SqlDatabase(parent)
    , m_databaseName(std::move(databaseName))
{
}

SqliteDatabase::~SqliteDatabase()
{
    close();
}

void SqliteDatabase::setDatabaseName(std::string databaseName)
{
    if (isOpen()) {
        close();
    }

    m_databaseName = std::move(databaseName);
    clearError();
}

const std::string& SqliteDatabase::databaseName() const noexcept
{
    return m_databaseName;
}

Result<void, SqlDatabase::Error> SqliteDatabase::open()
{
    if (isOpen()) {
        return Result<void, Error>::ok();
    }

    if (m_databaseName.empty()) {
        return fail(DatabaseError::OpenFailed, "SQLite database name is empty");
    }

    sqlite3* database = nullptr;
    const int openResult = sqlite3_open(m_databaseName.c_str(), &database);
    if (openResult != SQLITE_OK) {
        const std::string message =
            database != nullptr ? sqlite3_errmsg(database) : "Failed to open SQLite database";
        const int nativeCode = database != nullptr ? sqlite3_extended_errcode(database) : openResult;
        if (database != nullptr) {
            sqlite3_close(database);
        }
        return fail(DatabaseError::OpenFailed, message, nativeCode);
    }

    m_handle = database;
    clearError();
    return Result<void, Error>::ok();
}

void SqliteDatabase::close()
{
    if (m_handle != nullptr) {
        sqlite3_close_v2(m_handle);
        m_handle = nullptr;
    }
}

bool SqliteDatabase::isOpen() const noexcept
{
    return m_handle != nullptr;
}

bool SqliteDatabase::rollbackIfInTransaction()
{
    if (m_handle == nullptr || sqlite3_get_autocommit(m_handle) != 0) {
        return true;
    }

    return execute("ROLLBACK").isOk();
}

std::unique_ptr<SqlQueryDriver> SqliteDatabase::createQueryDriver()
{
    return std::make_unique<SqliteQueryDriver>(*this);
}

sqlite3* SqliteDatabase::handle() const noexcept
{
    return m_handle;
}

}  // namespace snf
