#pragma once

/**
 * @file JsonDocument.h
 * @brief JSON document parsing, loading, saving, and formatting.
 */

#include <string>
#include <string_view>

#include "SNFCore/Result.h"
#include "SNFJson/JsonArray.h"
#include "SNFJson/JsonObject.h"
#include "SNFJson/JsonParseError.h"
#include "SNFJson/JsonValue.h"

namespace snf {

/**
 * @class JsonDocument
 * @brief Owns a root JSON value and provides document-level I/O helpers.
 */
class JsonDocument
{
public:
    JsonDocument();
    explicit JsonDocument(const JsonValue& root);
    explicit JsonDocument(const JsonObject& root);
    explicit JsonDocument(const JsonArray& root);

    static JsonDocument parse(std::string_view content);
    /**
     * @brief Parses the file at @p filePath, throwing instead of returning the error.
     *
     * Throws a `JsonParseError`, also when the file cannot be opened or read: check `code()` to tell a
     * syntax error (`ParseFailed`) from `OpenFailed` and `ReadFailed`. It is still a `std::runtime_error`.
     */
    static JsonDocument fromFile(const std::string& filePath);

    /**
     * @brief Like parse(), but returns the error instead of throwing it.
     *
     * Errors without a position, such as a number out of range, have byte(),
     * line() and column() equal to 0.
     *
     * @return The document, or a `JsonParseError` with code `ParseFailed`.
     */
    static Result<JsonDocument, JsonParseError> tryParse(std::string_view content);

    /**
     * @brief Replaces the root with the parsed @p content.
     * @return `Ok`, or the `JsonParseError` (`code() == ParseFailed`, with its position). On failure
     *         the root is kept and errorText() holds the message.
     */
    Result<void, JsonParseError> loadFromString(std::string_view content);

    /**
     * @brief Like loadFromString(), reading the text from @p filePath.
     * @return `Ok`, or a `JsonParseError`: `OpenFailed`, `ReadFailed` (neither has a position) or `ParseFailed`.
     *         On failure the root is kept.
     */
    Result<void, JsonParseError> load(const std::string& filePath);

    /**
     * @brief Writes the document to @p filePath.
     * @param indent Spaces per level.
     * @return `Ok`, or a `JsonParseError`: `OpenFailed` or `WriteFailed` (neither has a position).
     */
    Result<void, JsonParseError> save(const std::string& filePath, int indent = 4) const;

    const JsonValue& root() const noexcept;
    JsonValue& root() noexcept;
    void setRoot(const JsonValue& root);

    bool isObject() const noexcept;
    bool isArray() const noexcept;
    JsonObject object() const;
    JsonArray array() const;

    std::string toString() const;
    std::string formatted(int indent = 4) const;
    const std::string& errorText() const noexcept;

private:
    JsonValue m_root;
    std::string m_errorText;
};

}  // namespace snf
