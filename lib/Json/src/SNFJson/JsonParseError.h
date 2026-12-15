#pragma once

/**
 * @file JsonParseError.h
 * @brief Exception raised when JSON text cannot be parsed, also the error of loading and saving a file.
 */

#include <cstddef>
#include <stdexcept>
#include <string>

namespace snf {

/**
 * @class JsonParseError
 * @brief Carries JSON parse diagnostics with byte, line, and column positions.
 *
 * `code()` tells a syntax error from a file that could not be opened, read or written. Only
 * `ParseFailed` has a position; the others have byte(), line() and column() equal to 0.
 */
class JsonParseError : public std::runtime_error
{
public:
    enum class Code
    {
        ParseFailed,  ///< The text is not valid JSON.
        OpenFailed,   ///< The file could not be opened, for reading or for writing.
        ReadFailed,   ///< The file was opened but could not be read.
        WriteFailed,  ///< The document could not be written to the file.
    };

    JsonParseError(std::string message, std::size_t byte, std::size_t line, std::size_t column,
                   Code code = Code::ParseFailed);

    Code code() const noexcept;

    std::size_t byte() const noexcept;
    std::size_t line() const noexcept;
    std::size_t column() const noexcept;

private:
    std::size_t m_byte = 0;
    std::size_t m_line = 0;
    std::size_t m_column = 0;
    Code m_code = Code::ParseFailed;
};

}  // namespace snf
