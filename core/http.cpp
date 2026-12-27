#include "http.h"

#include <sys/socket.h>

#include <cctype>
#include <cerrno>
#include <cstdlib>

#include "net.h"

namespace wiim {

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::optional<Url> parse_url(const std::string& url) {
    const std::string scheme = "http://";
    if (lower(url.substr(0, scheme.size())) != scheme) return std::nullopt;
    std::string rest = url.substr(scheme.size());
    size_t slash = rest.find('/');
    std::string authority = rest.substr(0, slash);
    Url out;
    out.path = slash == std::string::npos ? "/" : rest.substr(slash);
    size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
        std::string port = authority.substr(colon + 1);
        if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos)
            return std::nullopt;
        long p = std::strtol(port.c_str(), nullptr, 10);
        if (p <= 0 || p > 65535) return std::nullopt;
        out.port = static_cast<uint16_t>(p);
        authority = authority.substr(0, colon);
    }
    if (authority.empty()) return std::nullopt;
    out.host = authority;
    return out;
}

std::string resolve_url(const std::string& base, const std::string& ref) {
    if (lower(ref.substr(0, 7)) == "http://" || lower(ref.substr(0, 8)) == "https://") return ref;
    auto b = parse_url(base);
    if (!b) return ref;
    std::string origin = "http://" + b->host + ":" + std::to_string(b->port);
    if (!ref.empty() && ref[0] == '/') return origin + ref;
    std::string dir = b->path.substr(0, b->path.rfind('/') + 1);
    return origin + dir + ref;
}

namespace {
bool parse_u64(const std::string& s, uint64_t* out) {
    if (s.empty() || s.size() > 19 || s.find_first_not_of("0123456789") != std::string::npos) return false;
    *out = std::strtoull(s.c_str(), nullptr, 10);
    return true;
}
}  // namespace

RangeResult parse_range(const std::string& header, uint64_t size, ByteRange* out) {
    std::string h = lower(trim(header));
    const std::string unit = "bytes=";
    if (h.compare(0, unit.size(), unit) != 0) return RangeResult::none;
    std::string spec = trim(h.substr(unit.size()));
    if (spec.find(',') != std::string::npos) return RangeResult::none;
    size_t dash = spec.find('-');
    if (dash == std::string::npos) return RangeResult::none;
    std::string a = trim(spec.substr(0, dash)), b = trim(spec.substr(dash + 1));
    uint64_t first = 0, last = 0;
    if (a.empty()) {  // suffix range: the last n bytes
        uint64_t n = 0;
        if (!parse_u64(b, &n)) return RangeResult::none;
        if (n == 0 || size == 0) return RangeResult::unsatisfiable;
        first = n >= size ? 0 : size - n;
        last = size - 1;
    } else {
        if (!parse_u64(a, &first)) return RangeResult::none;
        if (b.empty()) {
            last = size ? size - 1 : 0;
        } else if (!parse_u64(b, &last) || last < first) {
            return RangeResult::none;
        }
        if (first >= size) return RangeResult::unsatisfiable;
        if (last >= size) last = size - 1;
    }
    out->first = first;
    out->last = last;
    return RangeResult::ok;
}

namespace {
bool dechunk(const std::string& in, std::string* out) {
    size_t pos = 0;
    out->clear();
    while (pos < in.size()) {
        size_t eol = in.find("\r\n", pos);
        if (eol == std::string::npos) return false;
        unsigned long n = std::strtoul(in.substr(pos, eol - pos).c_str(), nullptr, 16);
        pos = eol + 2;
        if (n == 0) return true;
        if (pos + n > in.size()) return false;
        out->append(in, pos, n);
        pos += n + 2;
    }
    return false;
}
}  // namespace

std::optional<HttpResponse> parse_response(const std::string& raw) {
    size_t end = raw.find("\r\n\r\n");
    if (end == std::string::npos) return std::nullopt;
    HttpResponse r;
    size_t line_end = raw.find("\r\n");
    std::string status_line = raw.substr(0, line_end);
    size_t sp = status_line.find(' ');
    if (status_line.compare(0, 5, "HTTP/") != 0 || sp == std::string::npos) return std::nullopt;
    r.status = std::atoi(status_line.c_str() + sp + 1);
    size_t pos = line_end + 2;
    while (pos < end) {
        size_t eol = raw.find("\r\n", pos);
        std::string line = raw.substr(pos, eol - pos);
        size_t colon = line.find(':');
        if (colon != std::string::npos) r.headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
        pos = eol + 2;
    }
    r.body = raw.substr(end + 4);
    if (lower(r.headers["transfer-encoding"]).find("chunked") != std::string::npos) {
        std::string body;
        if (!dechunk(r.body, &body)) return std::nullopt;
        r.body = body;
    } else if (r.headers.count("content-length")) {
        size_t n = std::strtoul(r.headers["content-length"].c_str(), nullptr, 10);
        if (r.body.size() > n) r.body.resize(n);
    }
    return r;
}

std::optional<HttpResponse> http_request(const Url& url, const std::string& method,
                                         const std::map<std::string, std::string>& headers,
                                         const std::string& body, int timeout_ms, std::string* error) {
    int fd = net::connect_tcp(url.host, url.port, timeout_ms, error);
    if (fd < 0) return std::nullopt;
    std::string req = method + " " + url.path + " HTTP/1.1\r\nHost: " + url.host + ":" + std::to_string(url.port) +
                      "\r\nConnection: close\r\nUser-Agent: foo_wiim\r\n";
    for (const auto& [k, v] : headers) req += k + ": " + v + "\r\n";
    if (!body.empty() || method == "POST") req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    req += "\r\n" + body;
    if (!net::send_all(fd, req)) {
        if (error) *error = "send failed";
        net::close_fd(fd);
        return std::nullopt;
    }
    std::string raw;
    char buf[16384];
    const size_t limit = 8u << 20;  // descriptions and SOAP replies are small
    for (;;) {
        ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        raw.append(buf, static_cast<size_t>(n));
        if (raw.size() > limit) break;
        // Stop early once a Content-Length body is complete, in case the peer keeps the socket open.
        size_t end = raw.find("\r\n\r\n");
        if (end != std::string::npos && method != "HEAD") {
            auto partial = parse_response(raw.substr(0, end + 4));
            if (partial && partial->headers.count("content-length") && !partial->headers.count("transfer-encoding")) {
                size_t want = std::strtoul(partial->headers["content-length"].c_str(), nullptr, 10);
                if (raw.size() >= end + 4 + want) break;
            }
        } else if (end != std::string::npos) {
            break;
        }
    }
    net::close_fd(fd);
    auto r = parse_response(raw);
    if (!r && error) *error = raw.empty() ? "empty response" : "malformed response";
    return r;
}

}  // namespace wiim
