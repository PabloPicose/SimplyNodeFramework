#include "SNFJson/JsonDocument.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "SNFCore/File.h"
#include "SNFJson/JsonStorage.h"

namespace snf {

namespace {

struct SourcePosition
{
    std::size_t line = 1;
    std::size_t column = 1;
};

SourcePosition sourcePositionForByte(std::string_view content, std::size_t byte)
{
    if (byte == 0) {
        return SourcePosition{};
    }

    const std::size_t offset = std::min(byte - 1, content.size());
    SourcePosition position;

    for (std::size_t i = 0; i < offset; ++i) {
        if (content[i] == '\n') {
            ++position.line;
            position.column = 1;
        } else {
            ++position.column;
        }
    }

    return position;
}

JsonParseError makeParseError(const nlohmann::json::parse_error& error, std::string_view content)
{
    const SourcePosition position = sourcePositionForByte(content, error.byte);
    std::ostringstream message;
    message << "JSON parse error at line " << position.line << ", column " << position.column << ": "
            << error.what();
    return JsonParseError(message.str(), error.byte, position.line, position.column);
}

/** @brief The text of @p filePath. Throws a JsonParseError with `OpenFailed` or `ReadFailed`. */
std::string readFile(const std::string& filePath)
{
    auto content = File::tryReadAll(filePath);
    if (content.isErr()) {
        const auto code = content.error().code == File::FileError::ReadFailed ? JsonParseError::Code::ReadFailed
                                                                              : JsonParseError::Code::OpenFailed;
        throw JsonParseError(content.error().message, 0, 0, 0, code);
    }
    return content.value().toString();
}

std::string systemError() { return errno != 0 ? std::string(" (") + std::strerror(errno) + ")" : std::string(); }

}  // namespace

JsonDocument::JsonDocument() = default;

JsonDocument::JsonDocument(const JsonValue& root)
    : m_root(root)
{
}

JsonDocument::JsonDocument(const JsonObject& root)
    : m_root(root)
{
}

JsonDocument::JsonDocument(const JsonArray& root)
    : m_root(root)
{
}

JsonDocument JsonDocument::parse(std::string_view content)
{
    try {
        return JsonDocument(JsonValue(detail::makeJsonStorage(nlohmann::json::parse(content.begin(), content.end()))));
    } catch (const nlohmann::json::parse_error& error) {
        throw makeParseError(error, content);
    }
}

JsonDocument JsonDocument::fromFile(const std::string& filePath)
{
    return parse(readFile(filePath));
}

Result<JsonDocument, JsonParseError> JsonDocument::tryParse(std::string_view content)
{
    using ParseResult = Result<JsonDocument, JsonParseError>;

    try {
        return ParseResult::ok(parse(content));
    } catch (const JsonParseError& error) {
        return ParseResult::err(error);
    } catch (const nlohmann::json::exception& error) {
        return ParseResult::err(JsonParseError(error.what(), 0, 0, 0));
    }
}

Result<void, JsonParseError> JsonDocument::loadFromString(std::string_view content)
{
    try {
        *this = parse(content);
        m_errorText.clear();
        return Result<void, JsonParseError>::ok();
    } catch (const JsonParseError& error) {
        m_errorText = error.what();
        return Result<void, JsonParseError>::err(error);
    } catch (const std::exception& error) {
        m_errorText = error.what();
        return Result<void, JsonParseError>::err(JsonParseError(error.what(), 0, 0, 0));
    }
}

Result<void, JsonParseError> JsonDocument::load(const std::string& filePath)
{
    try {
        return loadFromString(readFile(filePath));
    } catch (const JsonParseError& error) {
        m_errorText = error.what();
        return Result<void, JsonParseError>::err(error);
    }
}

Result<void, JsonParseError> JsonDocument::save(const std::string& filePath, int indent) const
{
    using Res = Result<void, JsonParseError>;

    errno = 0;
    std::ofstream output(filePath, std::ios::trunc);
    if (! output.is_open()) {
        return Res::err(JsonParseError("Failed to open JSON file for writing: " + filePath + systemError(),
                                       0,
                                       0,
                                       0,
                                       JsonParseError::Code::OpenFailed));
    }

    errno = 0;
    output << formatted(indent);
    output.flush();
    if (! output.good()) {
        return Res::err(JsonParseError(
            "Failed to write JSON file: " + filePath + systemError(), 0, 0, 0, JsonParseError::Code::WriteFailed));
    }
    return Res::ok();
}

const JsonValue& JsonDocument::root() const noexcept
{
    return m_root;
}

JsonValue& JsonDocument::root() noexcept
{
    return m_root;
}

void JsonDocument::setRoot(const JsonValue& root)
{
    m_root = root;
    m_errorText.clear();
}

bool JsonDocument::isObject() const noexcept
{
    return m_root.isObject();
}

bool JsonDocument::isArray() const noexcept
{
    return m_root.isArray();
}

JsonObject JsonDocument::object() const
{
    return m_root.asObject();
}

JsonArray JsonDocument::array() const
{
    return m_root.asArray();
}

std::string JsonDocument::toString() const
{
    return m_root.toString();
}

std::string JsonDocument::formatted(int indent) const
{
    return m_root.formatted(indent);
}

const std::string& JsonDocument::errorText() const noexcept
{
    return m_errorText;
}

}  // namespace snf
