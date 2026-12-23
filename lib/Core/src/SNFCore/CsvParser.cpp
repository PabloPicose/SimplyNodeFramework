#include "SNFCore/CsvParser.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "SNFCore/File.h"

namespace snf {

namespace {

constexpr std::string_view Utf8Bom = "\xEF\xBB\xBF";

bool isLineBreak(char character) { return character == '\n' || character == '\r'; }

Result<void, CsvError> parseError(const std::string& reason, std::size_t line)
{
    return Result<void, CsvError>::err(
        {CsvError::Code::ParseFailed, reason + " on line " + std::to_string(line), line});
}

/** Reads the records of a CSV text one by one. */
class RecordReader
{
public:
    RecordReader(std::string_view text, const CsvOptions& options)
        : m_text(text), m_delimiter(options.delimiter), m_quote(options.quote)
    {
        if (m_text.substr(0, Utf8Bom.size()) == Utf8Bom) {
            m_text.remove_prefix(Utf8Bom.size());
        }
    }

    /** Skips empty lines. Returns false at the end of the text. */
    bool hasNext()
    {
        while (! atEnd() && isLineBreak(m_text[m_position])) {
            skipLineBreak();
        }
        return ! atEnd();
    }

    /** Line of the next character to read, 1-based. */
    std::size_t line() const { return m_line; }

    Result<void, CsvError> readRecord(CsvParser::Row& record)
    {
        while (true) {
            std::string field;
            const bool quoted = ! atEnd() && m_text[m_position] == m_quote;
            auto read = quoted ? readQuoted(field) : readUnquoted(field);
            if (read.isErr()) {
                return read;
            }
            record.push_back(std::move(field));

            if (atEnd()) {
                return Result<void, CsvError>::ok();
            }
            if (isLineBreak(m_text[m_position])) {
                skipLineBreak();
                return Result<void, CsvError>::ok();
            }
            ++m_position;  // The delimiter: at least one more field follows, maybe empty.
        }
    }

private:
    bool atEnd() const { return m_position >= m_text.size(); }

    /** Consumes LF, CRLF or CR as one line break. */
    void skipLineBreak()
    {
        const bool crlf = m_text.substr(m_position, 2) == "\r\n";
        m_position += crlf ? 2 : 1;
        ++m_line;
    }

    Result<void, CsvError> readUnquoted(std::string& field)
    {
        const std::size_t begin = m_position;
        while (! atEnd() && m_text[m_position] != m_delimiter && ! isLineBreak(m_text[m_position])) {
            if (m_text[m_position] == m_quote) {
                return parseError("Quote inside an unquoted field", m_line);
            }
            ++m_position;
        }
        field = m_text.substr(begin, m_position - begin);
        return Result<void, CsvError>::ok();
    }

    Result<void, CsvError> readQuoted(std::string& field)
    {
        const std::size_t openingLine = m_line;
        ++m_position;
        while (! atEnd()) {
            const std::size_t begin = m_position;
            if (isLineBreak(m_text[m_position])) {
                skipLineBreak();
                field.append(m_text.substr(begin, m_position - begin));
                continue;
            }
            if (m_text[m_position] != m_quote) {
                field.push_back(m_text[m_position]);
                ++m_position;
                continue;
            }

            ++m_position;
            if (! atEnd() && m_text[m_position] == m_quote) {
                field.push_back(m_quote);
                ++m_position;
                continue;
            }
            if (! atEnd() && m_text[m_position] != m_delimiter && ! isLineBreak(m_text[m_position])) {
                return parseError("Unexpected character after a closing quote", m_line);
            }
            return Result<void, CsvError>::ok();
        }
        return parseError("Unterminated quoted field that starts", openingLine);
    }

private:
    std::string_view m_text;
    char m_delimiter;
    char m_quote;
    std::size_t m_position = 0;
    std::size_t m_line = 1;
};

}  // namespace

CsvParser::CsvParser(CsvOptions options) : m_options(options) {}

Result<void, CsvError> CsvParser::load(const std::string& filePath)
{
    auto content = File::tryReadAll(filePath);
    if (content.isErr()) {
        const bool reading = content.error().code == File::FileError::ReadFailed;
        return Result<void, CsvError>::err(
            {reading ? CsvError::Code::ReadFailed : CsvError::Code::OpenFailed, content.error().message, 0});
    }

    return loadFromString(content.value().toString());
}

Result<void, CsvError> CsvParser::loadFromString(const std::string& content)
{
    if (m_options.delimiter == m_options.quote || isLineBreak(m_options.delimiter) || isLineBreak(m_options.quote)) {
        return Result<void, CsvError>::err(
            {CsvError::Code::InvalidOptions, "The CSV delimiter and quote must differ and not be line breaks", 0});
    }

    std::vector<Row> records;
    RecordReader reader(content, m_options);
    while (reader.hasNext()) {
        const std::size_t line = reader.line();
        Row record;
        if (auto read = reader.readRecord(record); read.isErr()) {
            return read;
        }

        if (! m_options.allowRaggedRows && ! records.empty() && record.size() != records.front().size()) {
            return parseError("Expected " + std::to_string(records.front().size()) + " fields but found " +
                                  std::to_string(record.size()),
                              line);
        }
        records.push_back(std::move(record));
    }

    Row header;
    if (m_options.hasHeader && ! records.empty()) {
        header = std::move(records.front());
        records.erase(records.begin());
    }
    m_header = std::move(header);
    m_rows = std::move(records);
    return Result<void, CsvError>::ok();
}

const CsvParser::Row& CsvParser::header() const { return m_header; }

const std::vector<CsvParser::Row>& CsvParser::rows() const { return m_rows; }

std::size_t CsvParser::rowCount() const { return m_rows.size(); }

std::size_t CsvParser::columnCount() const
{
    if (m_options.hasHeader) {
        return m_header.size();
    }
    return m_rows.empty() ? 0 : m_rows.front().size();
}

std::optional<std::size_t> CsvParser::columnIndex(const std::string& name) const
{
    const auto it = std::find(m_header.begin(), m_header.end(), name);
    if (it == m_header.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(it - m_header.begin());
}

std::string CsvParser::value(std::size_t row, std::size_t column, const std::string& defaultValue) const
{
    if (row >= m_rows.size() || column >= m_rows[row].size()) {
        return defaultValue;
    }
    return m_rows[row][column];
}

std::string CsvParser::value(std::size_t row, const std::string& column, const std::string& defaultValue) const
{
    const auto index = columnIndex(column);
    return index.has_value() ? value(row, *index, defaultValue) : defaultValue;
}

void CsvParser::clear()
{
    m_header.clear();
    m_rows.clear();
}

}  // namespace snf
