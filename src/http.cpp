#include "http.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>

namespace http {
namespace {

std::string to_lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

/// RFC 7230 token: printable ASCII without separators or control characters.
bool is_token(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    for (char c : text) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u >= 0x7F) {
            return false;
        }
        switch (c) {
            case '(': case ')': case '<': case '>': case '@':
            case ',': case ';': case ':': case '\\': case '"':
            case '/': case '[': case ']': case '?': case '=':
            case '{': case '}':
                return false;
            default:
                break;
        }
    }
    return true;
}

const char* status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 413: return "Content Too Large";
        case 422: return "Unprocessable Entity";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 505: return "HTTP Version Not Supported";
        default:  return "Unknown";
    }
}

}  // namespace

std::optional<std::string> Request::header(std::string_view name) const {
    auto it = headers.find(to_lower(name));
    if (it == headers.end()) {
        return std::nullopt;
    }
    return it->second;
}

Response Response::json(int status, std::string body) {
    Response response;
    response.status = status;
    response.body = std::move(body);
    return response;
}

Response Response::error(int status, std::string_view message) {
    // Minimal JSON escaping for the message (quotes and backslashes).
    std::string escaped;
    escaped.reserve(message.size());
    for (char c : message) {
        if (c == '"' || c == '\\') {
            escaped.push_back('\\');
        }
        escaped.push_back(c == '\n' ? ' ' : c);
    }
    std::string body;
    body.reserve(escaped.size() + 16);
    body += "{\"error\": \"";
    body += escaped;
    body += "\"}";
    return json(status, std::move(body));
}

ParseResult parse_request(std::string_view data,
                          std::size_t max_body_size,
                          std::size_t max_header_size) {
    ParseResult result;

    const std::size_t header_end = data.find("\r\n\r\n");
    if (header_end == std::string_view::npos) {
        if (data.size() > max_header_size) {
            result.error_status = 431;
            result.error_message = "request header section too large";
            return result;
        }
        result.needs_more_data = true;
        return result;
    }
    if (header_end > max_header_size) {
        result.error_status = 431;
        result.error_message = "request header section too large";
        return result;
    }

    std::string_view head = data.substr(0, header_end);
    std::string_view rest;

    // --- request line ---
    {
        const std::size_t line_break = head.find("\r\n");
        std::string_view line =
            (line_break == std::string_view::npos) ? head : head.substr(0, line_break);
        if (line_break != std::string_view::npos) {
            rest = head.substr(line_break + 2);
        }

        const std::size_t sp1 = line.find(' ');
        const std::size_t sp2 = (sp1 == std::string_view::npos)
                                    ? std::string_view::npos
                                    : line.find(' ', sp1 + 1);
        if (sp1 == std::string_view::npos || sp2 == std::string_view::npos ||
            line.find(' ', sp2 + 1) != std::string_view::npos) {
            result.error_message = "malformed request line";
            return result;
        }

        Request request;
        request.method = std::string(line.substr(0, sp1));
        std::string_view target = line.substr(sp1 + 1, sp2 - sp1 - 1);
        std::string_view version = line.substr(sp2 + 1);

        if (!is_token(request.method)) {
            result.error_message = "invalid HTTP method";
            return result;
        }
        if (version == "HTTP/1.1") {
            request.http_11 = true;
        } else if (version == "HTTP/1.0") {
            request.http_11 = false;
        } else {
            result.error_status = 505;
            result.error_message = "only HTTP/1.0 and HTTP/1.1 are supported";
            return result;
        }
        if (target.empty() || target.front() != '/') {
            result.error_message = "request target must start with '/'";
            return result;
        }

        request.target = std::string(target);
        request.path = std::string(target.substr(0, target.find('?')));
        result.request = std::move(request);
    }

    Request& request = result.request;

    // --- headers ---
    while (!rest.empty()) {
        const std::size_t line_break = rest.find("\r\n");
        const std::string_view line =
            (line_break == std::string_view::npos) ? rest : rest.substr(0, line_break);

        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos || colon == 0) {
            result.error_message = "malformed header line";
            return result;
        }
        const std::string_view name = trim(line.substr(0, colon));
        const std::string_view value = trim(line.substr(colon + 1));
        if (!is_token(name)) {
            result.error_message = "invalid header name";
            return result;
        }
        request.headers[to_lower(name)] = std::string(value);

        rest = (line_break == std::string_view::npos) ? std::string_view{}
                                                      : rest.substr(line_break + 2);
    }

    // --- body framing ---
    if (request.headers.count("transfer-encoding") != 0) {
        result.error_status = 501;
        result.error_message = "transfer-encoding is not supported; use content-length";
        return result;
    }

    std::size_t content_length = 0;
    if (auto it = request.headers.find("content-length"); it != request.headers.end()) {
        const std::string_view value = trim(it->second);
        if (value.empty()) {
            result.error_message = "invalid content-length";
            return result;
        }
        const auto [ptr, ec] =
            std::from_chars(value.data(), value.data() + value.size(), content_length);
        if (ec != std::errc{} || ptr != value.data() + value.size()) {
            result.error_message = "invalid content-length";
            return result;
        }
        if (content_length > max_body_size) {
            result.error_status = 413;
            result.error_message = "request body exceeds the maximum allowed size";
            return result;
        }
    }

    const std::size_t total = header_end + 4 + content_length;
    if (data.size() < total) {
        result.needs_more_data = true;
        return result;
    }

    request.body = std::string(data.substr(header_end + 4, content_length));
    result.consumed = total;
    result.ok = true;
    return result;
}

std::string serialize_response(const Response& response, bool keep_alive, bool head_request) {
    std::string out;
    out.reserve(response.body.size() + 160);
    out += "HTTP/1.1 ";
    out += std::to_string(response.status);
    out += ' ';
    out += status_text(response.status);
    out += "\r\nContent-Type: ";
    out += response.content_type;
    out += "\r\nContent-Length: ";
    out += std::to_string(response.body.size());
    out += "\r\nConnection: ";
    out += keep_alive ? "keep-alive" : "close";
    out += "\r\n\r\n";
    if (!head_request) {
        out += response.body;
    }
    return out;
}

bool wants_keep_alive(const Request& request) {
    if (auto connection = request.header("connection")) {
        std::string value = to_lower(*connection);
        if (value.find("close") != std::string::npos) {
            return false;
        }
        if (value.find("keep-alive") != std::string::npos) {
            return true;
        }
    }
    return request.http_11;  // HTTP/1.1 defaults to keep-alive
}

}  // namespace http
