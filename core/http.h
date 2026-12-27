#pragma once
// Minimal HTTP/1.0 client and the parsing helpers the file server needs.

#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace wiim {

std::string lower(std::string s);
std::string trim(const std::string& s);

struct Url {
    std::string host;
    uint16_t port = 80;
    std::string path = "/";
};

// Parses http://host[:port][/path]. Other schemes are rejected.
std::optional<Url> parse_url(const std::string& url);

// Resolves ref (absolute, host-relative or relative) against base.
std::string resolve_url(const std::string& base, const std::string& ref);

struct ByteRange {
    uint64_t first = 0;
    uint64_t last = 0;  // inclusive
};

enum class RangeResult { none, ok, unsatisfiable };

// Reads a single "bytes=a-b", "bytes=a-" or "bytes=-n" range for a file of `size` bytes.
// Headers with several ranges or other units count as none (serve the whole file).
RangeResult parse_range(const std::string& header, uint64_t size, ByteRange* out);

struct HttpResponse {
    int status = 0;
    std::map<std::string, std::string> headers;  // names in lower case
    std::string body;
};

// Splits a raw response (status line, headers, body) and decodes a chunked body.
std::optional<HttpResponse> parse_response(const std::string& raw);

// Sends one request with "Connection: close" and reads the whole response.
std::optional<HttpResponse> http_request(const Url& url, const std::string& method,
                                         const std::map<std::string, std::string>& headers,
                                         const std::string& body, int timeout_ms,
                                         std::string* error = nullptr);

}  // namespace wiim
