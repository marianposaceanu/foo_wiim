#pragma once
// HTTP server that streams only the files it was told to publish, each under a random token.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace wiim {

// Content type for a file name, by extension ("audio/flac" for .flac).
std::string mime_for_path(const std::string& path);

class FileServer {
public:
    FileServer() = default;
    FileServer(const FileServer&) = delete;
    FileServer& operator=(const FileServer&) = delete;
    ~FileServer();

    // Listens on bind_ip:port; port 0 picks a free port.
    bool start(const std::string& bind_ip, uint16_t port, std::string* error);
    void stop();
    bool running() const { return running_; }
    uint16_t port() const { return port_; }

    // Makes path reachable and returns its URL: http://ip:port/t/<token>.<ext>
    std::string publish(const std::string& path);
    // Forgets every published file.
    void clear();

private:
    void accept_loop();
    void serve(int fd);

    std::string bind_ip_;
    uint16_t port_ = 0;
    int listen_fd_ = -1;
    std::atomic<bool> running_{false};
    std::thread acceptor_;

    std::mutex files_mu_;
    std::map<std::string, std::string> files_;  // token -> path

    std::mutex conn_mu_;
    std::condition_variable conn_cv_;
    std::set<int> conns_;
    int active_ = 0;
};

}  // namespace wiim
