#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace http {

/// Thrown by request handlers to produce a specific HTTP error response.
class HttpError : public std::exception {
public:
    HttpError(int status, std::string message)
        : status_(status), message_(std::move(message)) {}

    int status() const noexcept { return status_; }
    const char* what() const noexcept override { return message_.c_str(); }

private:
    int status_;
    std::string message_;
};

/// A parsed HTTP/1.x request.
struct Request {
    std::string method;                           // e.g. "GET"
    std::string target;                           // raw request target, query included
    std::string path;                             // target without the query string
    std::map<std::string, std::string> headers;   // names lowercased
    std::string body;
    bool http_11 = true;                          // false for HTTP/1.0

    /// Returns a header value by (case-insensitive) name, if present.
    std::optional<std::string> header(std::string_view name) const;
};

/// An HTTP response under construction.
struct Response {
    int status = 200;
    std::string content_type = "application/json";
    std::string body;

    static Response json(int status, std::string body);
    /// Builds a JSON error response of the shape {"error": "<message>"}.
    static Response error(int status, std::string_view message);
};

/// Outcome of attempting to parse one request from a byte stream.
struct ParseResult {
    bool ok = false;              // a complete request was parsed
    bool needs_more_data = false; // incomplete; feed more bytes and retry
    int error_status = 400;       // meaningful only when !ok && !needs_more_data
    std::string error_message;
    Request request;
    std::size_t consumed = 0;     // bytes of `data` belonging to the parsed request
};

/// Parses at most one HTTP/1.x request from the front of `data`.
///
/// Body framing is by Content-Length only; Transfer-Encoding is rejected.
/// The parser never reads past the end of a complete request, so pipelined
/// requests remain in the buffer for the next iteration.
ParseResult parse_request(std::string_view data,
                          std::size_t max_body_size,
                          std::size_t max_header_size);

/// Serializes a response. When `head_request` is true the body is omitted
/// but Content-Length still describes the entity.
std::string serialize_response(const Response& response,
                               bool keep_alive,
                               bool head_request = false);

/// Returns whether the connection should stay open after this request.
bool wants_keep_alive(const Request& request);

}  // namespace http
