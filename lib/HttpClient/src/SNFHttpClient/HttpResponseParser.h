#pragma once

/**
 * @file HttpResponseParser.h
 * @brief Incremental parser of HTTP/1.x responses.
 * @ingroup SNFHttpClient
 */

#include "SNFHttpServer/HttpResponse.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace snf {

/**
 * @class HttpResponseParser
 * @ingroup SNFHttpClient
 * @brief Builds an HttpResponse from the bytes received from a server.
 *
 * The body is delimited by `Transfer-Encoding: chunked`, by `Content-Length`
 * or, without either, by the close of the connection (see finishOnClose()).
 * Interim `1xx` responses are skipped.
 */
class HttpResponseParser
{
public:
    HttpResponseParser();

    /** @brief Discards everything and prepares for a new response. */
    void reset(bool headRequest = false);

    /** @brief Consumes the next received bytes. */
    void feed(std::string_view data);

    /**
     * @brief Tells the parser that the server closed the connection.
     * @return `true` if the response is complete.
     */
    bool finishOnClose();

    /** @brief Returns `true` once the whole response has been received. */
    bool isComplete() const { return _state == State::Complete; }

    /** @brief Returns `true` if the bytes are not a valid response. */
    bool hasError() const { return _state == State::Error; }

    /** @brief Description of the parse error, empty if there is none. */
    const std::string& error() const { return _error; }

    /**
     * @brief The parsed response; only meaningful if isComplete().
     *
     * Header names are kept as received. Repeated headers are joined with ", ".
     */
    const HttpResponse& response() const { return _response; }

private:
    enum class State
    {
        StatusLine,
        Headers,
        LengthBody,
        CloseBody,
        ChunkSize,
        ChunkData,
        ChunkEnd,
        Trailers,
        Complete,
        Error
    };

    bool _step();
    bool _takeLine(std::string& line);
    void _parseStatusLine(const std::string& line);
    void _parseHeaderLine(const std::string& line);
    void _selectBody();
    void _fail(const std::string& message);

    State        _state = State::StatusLine;
    bool         _headRequest = false;
    std::string  _buffer;
    std::string  _error;
    std::size_t  _remaining = 0; ///< Bytes left of the body or of the current chunk.
    std::size_t  _headerBytes = 0;
    HttpResponse _response;
};

} // namespace snf
