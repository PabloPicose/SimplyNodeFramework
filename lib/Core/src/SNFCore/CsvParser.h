#pragma once

/**
 * @file CsvParser.h
 * @brief CSV parser (RFC 4180) for files and text in memory.
 * @ingroup SNFCore
 */

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "SNFCore/Result.h"

namespace snf {

/**
 * @struct CsvError
 * @ingroup SNFCore
 * @brief Why a CSV file or text could not be loaded.
 */
struct CsvError {
    enum class Code {
        InvalidOptions,  ///< The delimiter and the quote are equal, or one of them is a line break.
        OpenFailed,      ///< The file could not be opened.
        ReadFailed,      ///< The file was opened but could not be read.
        ParseFailed,     ///< The text is not valid CSV; `line` says where.
    };

    Code code = Code::ParseFailed;
    std::string message;   ///< Includes the path or the line and, when known, the system error.
    std::size_t line = 0;  ///< 1-based line of a `ParseFailed`, 0 otherwise.
};

/**
 * @struct CsvOptions
 * @ingroup SNFCore
 * @brief The CSV dialect that a CsvParser reads.
 */
struct CsvOptions {
    char delimiter = ',';          ///< Separates the fields, for example ';' or '\t'.
    char quote = '"';              ///< Encloses a field; written twice inside it, it stands for itself.
    bool hasHeader = true;         ///< The first record holds the column names and is not a row.
    bool allowRaggedRows = false;  ///< Accept rows whose number of fields differs from the first record.
};

/**
 * @class CsvParser
 * @ingroup SNFCore
 * @brief Parses CSV data and gives access to it by row and by column index or name.
 *
 * Follows RFC 4180: a quoted field can hold delimiters, line breaks and doubled quotes, and spaces are part of
 * the field. Lines can end in LF, CRLF or CR. A UTF-8 byte order mark at the start is skipped, and so are empty
 * lines; write `""` for a row whose only field is empty.
 *
 * @code
 * snf::CsvParser csv;
 * if (auto loaded = csv.load("users.csv"); !loaded) {
 *     sError() << loaded.error().message;
 *     return;
 * }
 * for (std::size_t row = 0; row < csv.rowCount(); ++row) {
 *     sInfo() << csv.value(row, "name");
 * }
 * @endcode
 */
class CsvParser
{
public:
    using Row = std::vector<std::string>;

    explicit CsvParser(CsvOptions options = {});

    /**
     * @brief Replaces the data with the content of @p filePath.
     * @return `Ok`, or a `CsvError`. On failure the previous data is kept.
     */
    Result<void, CsvError> load(const std::string& filePath);

    /**
     * @brief Replaces the data with the parsed @p content.
     * @return `Ok`, or a `CsvError`: `InvalidOptions` or `ParseFailed`. On failure the previous data is kept.
     */
    Result<void, CsvError> loadFromString(const std::string& content);

    /** @brief The column names, or an empty list without CsvOptions::hasHeader. */
    const Row& header() const;
    /** @brief The rows, without the header. */
    const std::vector<Row>& rows() const;

    std::size_t rowCount() const;
    /** @brief Number of fields of the first record, header included. */
    std::size_t columnCount() const;

    /** @brief Index of the first column called @p name (case sensitive), or `std::nullopt`. */
    std::optional<std::size_t> columnIndex(const std::string& name) const;

    /** @brief The field, or @p defaultValue if there is no such row or column. An empty field is returned as is. */
    std::string value(std::size_t row, std::size_t column, const std::string& defaultValue = "") const;
    std::string value(std::size_t row, const std::string& column, const std::string& defaultValue = "") const;

    void clear();

private:
    CsvOptions m_options;
    Row m_header;
    std::vector<Row> m_rows;
};

}  // namespace snf
