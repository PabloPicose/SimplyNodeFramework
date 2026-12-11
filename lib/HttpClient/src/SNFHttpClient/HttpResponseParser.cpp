#include "SNFHttpClient/HttpResponseParser.h"

#include <algorithm>
#include <cctype>

namespace snf {

namespace {

constexpr std::size_t MaxHeaderBytes = 64 * 1024;
constexpr std::size_t MaxLengthDigits = 15; // Fits in std::size_t in decimal and hex.

std::string toLowerAscii(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string trimmed(const std::string& value)
{
    const std::size_t first = value.find_first_not_of(" \t");
    if (first == std::string::npos)
        return {};
    return value.substr(first, value.find_last_not_of(" \t") - first + 1);
}

bool parseNumber(const std::string& text, int base, std::size_t& result)
{
    if (text.empty() || text.size() > MaxLengthDigits)
        return false;
    const bool valid = std::all_of(text.begin(), text.end(), [base](unsigned char c) {
        return base == 16 ? std::isxdigit(c) != 0 : std::isdigit(c) != 0;
    });
    if (!valid)
        return false;
    result = static_cast<std::size_t>(std::stoull(text, nullptr, base));
    return true;
}

std::string findHeader(const HttpResponse& response, const std::string& lowerName)
{
    for (const auto& [name, value] : response.headers)
    {
        if (toLowerAscii(name) == lowerName)
            return value;
    }
    return {};
}

} // namespace

HttpResponseParser::HttpResponseParser()
{
    reset();
}

void HttpResponseParser::reset(bool headRequest)
{
    _state = State::StatusLine;
    _headRequest = headRequest;
    _buffer.clear();
    _error.clear();
    _remaining = 0;
    _headerBytes = 0;
    _response = HttpResponse();
    _response.headers.clear();
}

void HttpResponseParser::feed(std::string_view data)
{
    if (isComplete() || hasError())
        return;

    _buffer.append(data);
    while (_step())
    {
    }
}

bool HttpResponseParser::finishOnClose()
{
    if (_state == State::CloseBody)
        _state = State::Complete;
    return isComplete();
}

// Advances one step; returns false when more data is needed or parsing ended.
bool HttpResponseParser::_step()
{
    std::string line;
    switch (_state)
    {
    case State::StatusLine:
        if (!_takeLine(line))
            return false;
        _parseStatusLine(line);
        return true;

    case State::Headers:
        if (!_takeLine(line))
            return false;
        if (line.empty())
            _selectBody();
        else
            _parseHeaderLine(line);
        return true;

    case State::LengthBody:
    case State::ChunkData:
    {
        const std::size_t count = std::min(_remaining, _buffer.size());
        _response.body.append(_buffer, 0, count);
        _buffer.erase(0, count);
        _remaining -= count;
        if (_remaining > 0)
            return false;
        _state = _state == State::LengthBody ? State::Complete : State::ChunkEnd;
        return true;
    }

    case State::CloseBody:
        _response.body.append(_buffer);
        _buffer.clear();
        return false;

    case State::ChunkSize:
        if (!_takeLine(line))
            return false;
        // Chunk extensions, after ';', are ignored.
        if (!parseNumber(trimmed(line.substr(0, line.find(';'))), 16, _remaining))
            _fail("Invalid chunk size");
        else
            _state = _remaining == 0 ? State::Trailers : State::ChunkData;
        return true;

    case State::ChunkEnd:
        if (!_takeLine(line))
            return false;
        if (line.empty())
            _state = State::ChunkSize;
        else
            _fail("Chunk longer than its size");
        return true;

    case State::Trailers:
        if (!_takeLine(line))
            return false;
        if (line.empty())
            _state = State::Complete;
        return true;

    case State::Complete:
    case State::Error:
        return false;
    }
    return false;
}

bool HttpResponseParser::_takeLine(std::string& line)
{
    const std::size_t end = _buffer.find("\r\n");
    const std::size_t length = end == std::string::npos ? _buffer.size() : end + 2;

    const bool inHeader = _state == State::StatusLine || _state == State::Headers;
    if ((inHeader ? _headerBytes : 0) + length > MaxHeaderBytes)
    {
        _fail("Response header too long");
        return false;
    }
    if (end == std::string::npos)
        return false;

    if (inHeader)
        _headerBytes += length;
    line = _buffer.substr(0, end);
    _buffer.erase(0, length);
    return true;
}

void HttpResponseParser::_parseStatusLine(const std::string& line)
{
    // "HTTP/1.1 200 OK"; the reason phrase is optional.
    std::size_t code = 0;
    if (line.rfind("HTTP/1.", 0) != 0 || line.size() < 12 || line[8] != ' ' ||
        (line.size() > 12 && line[12] != ' ') || !parseNumber(line.substr(9, 3), 10, code))
    {
        _fail("Invalid status line");
        return;
    }
    _response.statusCode = static_cast<int>(code);
    _state = State::Headers;
}

void HttpResponseParser::_parseHeaderLine(const std::string& line)
{
    const std::size_t colon = line.find(':');
    if (colon == std::string::npos)
    {
        _fail("Invalid header line");
        return;
    }

    const std::string name = line.substr(0, colon);
    const std::string value = trimmed(line.substr(colon + 1));
    const auto [it, inserted] = _response.headers.emplace(name, value);
    if (!inserted)
        it->second += ", " + value;
}

void HttpResponseParser::_selectBody()
{
    const int status = _response.statusCode;
    if (status >= 100 && status < 200)
    {
        // Interim response; the real one follows.
        _response.headers.clear();
        _state = State::StatusLine;
        return;
    }

    if (_headRequest || status == 204 || status == 304)
    {
        _state = State::Complete;
        return;
    }

    if (toLowerAscii(findHeader(_response, "transfer-encoding")).find("chunked") !=
        std::string::npos)
    {
        _state = State::ChunkSize;
        return;
    }

    const std::string length = findHeader(_response, "content-length");
    if (length.empty())
        _state = State::CloseBody;
    else if (!parseNumber(length, 10, _remaining))
        _fail("Invalid Content-Length");
    else
        _state = _remaining == 0 ? State::Complete : State::LengthBody;
}

void HttpResponseParser::_fail(const std::string& message)
{
    _state = State::Error;
    _error = message;
    _buffer.clear();
}

} // namespace snf
