#pragma once

/**
 * @file IniParser.h
 * @brief Simple INI parser with read/write support.
 */

#include "SNFCore/Result.h"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace snf {

/**
 * @struct IniError
 * @brief Why an INI file or text could not be loaded or saved.
 */
struct IniError
{
    enum class Code
    {
        NoPath,       ///< save() without a path, and nothing was loaded from a file.
        OpenFailed,   ///< The file could not be opened, for reading or for writing.
        ReadFailed,   ///< The file was opened but could not be read.
        WriteFailed,  ///< Writing to the file failed, for example a full disk.
        ParseFailed,  ///< The text is not valid INI; `line` says where.
    };

    Code code = Code::ParseFailed;
    std::string message;    ///< Includes the path or the line and, when known, the system error.
    std::size_t line = 0;   ///< 1-based line of a `ParseFailed`, 0 otherwise.
};

/**
 * @class IniParser
 * @brief Parses, queries, updates, and serializes INI configuration data.
 *
 * `IniParser` supports global key/value pairs, named sections, loading from
 * disk or memory, and saving back to disk.
 */
class IniParser
{
public:
    IniParser() = default;
    ~IniParser() = default;

    /**
     * @brief Replaces the data with the content of @p filePath, and remembers the path for save().
     * @return `Ok`, or an `IniError`: `OpenFailed`, `ReadFailed` or `ParseFailed`. On failure the data is
     *         cleared by `OpenFailed` and kept by the others; errorText() holds the message.
     */
    Result<void, IniError> load(const std::string& filePath);

    /**
     * @brief Replaces the data with the parsed @p content.
     * @return `Ok`, or `ParseFailed` with the `line` at fault. The previous data is kept.
     */
    Result<void, IniError> loadFromString(const std::string& content);

    /**
     * @brief Writes to the path of the last load() or save().
     * @return `Ok`, or an `IniError`: `NoPath` (there is none), `OpenFailed` or `WriteFailed`.
     */
    Result<void, IniError> save();
    /**
     * @brief Writes to @p filePath, which becomes the path of save().
     * @return `Ok`, or an `IniError`: `OpenFailed` or `WriteFailed`.
     */
    Result<void, IniError> save(const std::string& filePath);

    std::string toString() const;

    std::string value(const std::string& key) const;
    std::string valueOrDefault(const std::string& key, const std::string& defaultValue) const;
    std::string value(const std::string& section,
                      const std::string& key,
                      const std::string& defaultValue = "") const;

    int intValue(const std::string& key, int defaultValue = 0) const;
    int intValue(const std::string& section, const std::string& key, int defaultValue = 0) const;
    double doubleValue(const std::string& key, double defaultValue = 0.0) const;
    double doubleValue(const std::string& section, const std::string& key, double defaultValue = 0.0) const;
    bool boolValue(const std::string& key, bool defaultValue = false) const;
    bool boolValue(const std::string& section, const std::string& key, bool defaultValue = false) const;

    bool contains(const std::string& key) const;
    bool contains(const std::string& section, const std::string& key) const;
    bool hasSection(const std::string& section) const;

    std::vector<std::string> sections() const;
    std::vector<std::string> keys(const std::string& section = "") const;

    void clear();

    void setValue(const std::string& key, const std::string& value);
    void setValue(const std::string& section, const std::string& key, const std::string& value);

    bool remove(const std::string& key);
    bool remove(const std::string& section, const std::string& key);
    bool removeSection(const std::string& section);

    const std::string& errorText() const;

private:
    struct SectionData
    {
        std::map<std::string, std::string> values;
        std::vector<std::string> keyOrder;
    };

    void setError(const std::string& errorText);
    /** @brief Stores the message as errorText() and returns the error. */
    Result<void, IniError> fail(IniError error);
    void clearError();
    SectionData* findSection(const std::string& section);
    const SectionData* findSection(const std::string& section) const;
    void ensureSectionTracked(const std::string& section);
    void ensureKeyTracked(SectionData& sectionData, const std::string& key);

private:
    std::map<std::string, SectionData> m_data;
    std::vector<std::string> m_sectionOrder;
    std::string m_filePath;
    std::string m_errorText;
};

}  // namespace snf