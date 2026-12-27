#include "file_server.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <random>

#include "http.h"
#include "net.h"

namespace wiim {

namespace {
std::string extension_of(const std::string& path) {
    size_t slash = path.find_last_of('/');
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return "";
    std::string ext = lower(path.substr(dot + 1));
    if (ext.empty() || ext.size() > 8) return "";
    for (char c : ext)
        if (!std::isalnum(static_cast<unsigned char>(c))) return "";
    return ext;
}

std::string random_token() {
    static std::mutex mu;
    static std::mt19937_64 rng{std::random_device{}()};
    std::lock_guard<std::mutex> lock(mu);
    static const char* hex = "0123456789abcdef";
    std::string t;
    for (int i = 0; i < 2; ++i) {
        uint64_t v = rng();
        for (int j = 0; j < 16; ++j, v >>= 4) t += hex[v & 15];
    }
    return t;
}

std::string status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 206: return "Partial Content";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 416: return "Range Not Satisfiable";
        default: return "Internal Server Error";
    }
}

void send_simple(int fd, int code, const std::string& extra = "") {
    std::string r = "HTTP/1.1 " + std::to_string(code) + " " + status_text(code) +
                    "\r\nContent-Length: 0\r\nConnection: close\r\n" + extra + "\r\n";
    net::send_all(fd, r);
}
}  // namespace

std::string mime_for_path(const std::string& path) {
    static const std::map<std::string, std::string> types = {
        {"flac", "audio/flac"}, {"mp3", "audio/mpeg"},  {"m4a", "audio/mp4"},     {"mp4", "audio/mp4"},
        {"aac", "audio/aac"},   {"wav", "audio/wav"},   {"aif", "audio/aiff"},    {"aiff", "audio/aiff"},
        {"ogg", "audio/ogg"},   {"oga", "audio/ogg"},   {"opus", "audio/ogg"},    {"wma", "audio/x-ms-wma"},
        {"ape", "audio/x-ape"}, {"wv", "audio/x-wavpack"}, {"dsf", "audio/x-dsf"}, {"dff", "audio/x-dff"},
        {"jpg", "image/jpeg"},  {"jpeg", "image/jpeg"}, {"png", "image/png"},
    };
    auto it = types.find(extension_of(path));
    return it == types.end() ? "application/octet-stream" : it->second;
}

FileServer::~FileServer() { stop(); }

bool FileServer::start(const std::string& bind_ip, uint16_t port, std::string* error) {
    if (running_) return true;
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        if (error) *error = std::strerror(errno);
        return false;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, bind_ip.c_str(), &addr.sin_addr) != 1) {
        if (error) *error = "bad bind address " + bind_ip;
        ::close(fd);
        return false;
    }
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(fd, 16) != 0) {
        if (error) *error = "listen on " + bind_ip + ":" + std::to_string(port) + ": " + std::strerror(errno);
        ::close(fd);
        return false;
    }
    socklen_t len = sizeof addr;
    getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len);
    bind_ip_ = bind_ip;
    port_ = ntohs(addr.sin_port);
    listen_fd_ = fd;
    running_ = true;
    acceptor_ = std::thread([this] { accept_loop(); });
    return true;
}

void FileServer::stop() {
    if (!running_.exchange(false)) return;
    if (acceptor_.joinable()) acceptor_.join();
    net::close_fd(listen_fd_);
    listen_fd_ = -1;
    std::unique_lock<std::mutex> lock(conn_mu_);
    for (int fd : conns_) ::shutdown(fd, SHUT_RDWR);
    conn_cv_.wait(lock, [this] { return active_ == 0; });
}

std::string FileServer::publish(const std::string& path) {
    std::string token = random_token();
    std::string ext = extension_of(path);
    {
        std::lock_guard<std::mutex> lock(files_mu_);
        files_[token] = path;
    }
    return "http://" + bind_ip_ + ":" + std::to_string(port_) + "/t/" + token + (ext.empty() ? "" : "." + ext);
}

void FileServer::clear() {
    std::lock_guard<std::mutex> lock(files_mu_);
    files_.clear();
}

void FileServer::accept_loop() {
    while (running_) {
        pollfd p{listen_fd_, POLLIN, 0};
        if (::poll(&p, 1, 250) != 1) continue;
        int fd = ::accept(listen_fd_, nullptr, nullptr);
        if (fd < 0) continue;
        net::no_sigpipe(fd);
        net::set_timeouts(fd, 30000);
        {
            std::lock_guard<std::mutex> lock(conn_mu_);
            conns_.insert(fd);
            ++active_;
        }
        std::thread([this, fd] {
            serve(fd);
            std::lock_guard<std::mutex> lock(conn_mu_);
            conns_.erase(fd);
            ::close(fd);
            --active_;
            conn_cv_.notify_all();
        }).detach();
    }
}

void FileServer::serve(int fd) {
    std::string req;
    char buf[4096];
    while (req.find("\r\n\r\n") == std::string::npos) {
        ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || req.size() > 16384) return;
        req.append(buf, static_cast<size_t>(n));
    }
    size_t line_end = req.find("\r\n");
    std::string line = req.substr(0, line_end);
    size_t sp1 = line.find(' '), sp2 = line.rfind(' ');
    if (sp1 == std::string::npos || sp2 <= sp1) return send_simple(fd, 400);
    std::string method = line.substr(0, sp1);
    std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    if (method != "GET" && method != "HEAD") return send_simple(fd, 405, "Allow: GET, HEAD\r\n");

    std::string range_header;
    for (size_t pos = line_end + 2; pos < req.size();) {
        size_t eol = req.find("\r\n", pos);
        if (eol == std::string::npos || eol == pos) break;
        std::string h = req.substr(pos, eol - pos);
        size_t colon = h.find(':');
        if (colon != std::string::npos && lower(trim(h.substr(0, colon))) == "range") range_header = h.substr(colon + 1);
        pos = eol + 2;
    }

    if (target.compare(0, 3, "/t/") != 0) return send_simple(fd, 404);
    std::string token = target.substr(3, target.find('.') == std::string::npos ? std::string::npos : target.find('.') - 3);
    std::string path;
    {
        std::lock_guard<std::mutex> lock(files_mu_);
        auto it = files_.find(token);
        if (it == files_.end()) return send_simple(fd, 404);
        path = it->second;
    }
    int file = ::open(path.c_str(), O_RDONLY);
    struct stat st {};
    if (file < 0 || ::fstat(file, &st) != 0 || !S_ISREG(st.st_mode)) {
        net::close_fd(file);
        return send_simple(fd, 404);
    }
    const uint64_t size = static_cast<uint64_t>(st.st_size);
    ByteRange range{0, size ? size - 1 : 0};
    RangeResult rr = parse_range(range_header, size, &range);
    if (rr == RangeResult::unsatisfiable) {
        ::close(file);
        return send_simple(fd, 416, "Content-Range: bytes */" + std::to_string(size) + "\r\n");
    }
    const bool partial = rr == RangeResult::ok;
    const uint64_t length = size == 0 ? 0 : range.last - range.first + 1;
    std::string head = "HTTP/1.1 " + std::string(partial ? "206 Partial Content" : "200 OK") +
                       "\r\nContent-Type: " + mime_for_path(path) + "\r\nContent-Length: " + std::to_string(length) +
                       "\r\nAccept-Ranges: bytes\r\nConnection: close"
                       "\r\ntransferMode.dlna.org: Streaming"
                       "\r\ncontentFeatures.dlna.org: DLNA.ORG_OP=01;DLNA.ORG_CI=0;DLNA.ORG_FLAGS=01700000000000000000000000000000\r\n";
    if (partial)
        head += "Content-Range: bytes " + std::to_string(range.first) + "-" + std::to_string(range.last) + "/" +
                std::to_string(size) + "\r\n";
    head += "\r\n";
    if (!net::send_all(fd, head) || method == "HEAD" || length == 0) {
        ::close(file);
        return;
    }
    if (::lseek(file, static_cast<off_t>(range.first), SEEK_SET) < 0) {
        ::close(file);
        return;
    }
    static constexpr size_t chunk = 64 * 1024;
    std::string data(chunk, '\0');
    uint64_t left = length;
    // A paused renderer stops reading and the socket send times out (30 s). Keep the stream
    // open for up to 3 hours of pause, while the server runs.
    int timeouts = 0;
    auto keep_waiting = [this, &timeouts] { return running_ && ++timeouts < 360; };
    while (left > 0 && running_) {
        ssize_t n = ::read(file, data.data(), static_cast<size_t>(std::min<uint64_t>(chunk, left)));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || !net::send_all(fd, data.data(), static_cast<size_t>(n), keep_waiting)) break;
        timeouts = 0;
        left -= static_cast<uint64_t>(n);
    }
    ::close(file);
}

}  // namespace wiim
