#pragma once
// Small POSIX socket helpers shared by the HTTP client, the file server and SSDP.

#include <cstddef>
#include <cstdint>
#include <string>

namespace wiim::net {

// Connects to host:port (IPv4) within timeout_ms. Returns the socket or -1.
int connect_tcp(const std::string& host, uint16_t port, int timeout_ms, std::string* error);

// Sends every byte; returns false on error. Never raises SIGPIPE.
bool send_all(int fd, const char* data, size_t size);
inline bool send_all(int fd, const std::string& s) { return send_all(fd, s.data(), s.size()); }

void set_timeouts(int fd, int timeout_ms);
void no_sigpipe(int fd);
void close_fd(int fd);

// The local IPv4 address the OS would use to reach remote_host, or "" if unknown.
std::string local_ip_for(const std::string& remote_host);

}  // namespace wiim::net
