#include "helper.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>

extern char** environ;

namespace foo_wiim {

std::string helper_path() {
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void*>(&helper_path), &info) || !info.dli_fname) return "";
    std::string self = info.dli_fname;
    return self.substr(0, self.rfind('/') + 1) + "wiimd";
}

std::string escape_field(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (c == '\\') out += "\\\\";
        else if (c == '\t') out += "\\t";
        else if (c == '\n') out += "\\n";
        else if (c != '\r') out += c;
    }
    return out;
}

Helper::Helper(std::string path, Log log) : path_(std::move(path)), log_(std::move(log)) {}

Helper::~Helper() { stop(); }

bool Helper::start() {
    int in[2], out[2];
    if (pipe(in) != 0) {
        log_(std::string("cannot create a pipe: ") + std::strerror(errno));
        return false;
    }
    if (pipe(out) != 0) {
        log_(std::string("cannot create a pipe: ") + std::strerror(errno));
        close(in[0]);
        close(in[1]);
        return false;
    }
    for (int fd : {in[0], in[1], out[0], out[1]}) fcntl(fd, F_SETFD, FD_CLOEXEC);
    // An installer may drop the executable bit; the component's own binary doesn't need it.
    if (access(path_.c_str(), X_OK) != 0) chmod(path_.c_str(), 0755);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in[0], 0);
    posix_spawn_file_actions_adddup2(&actions, out[1], 1);
    posix_spawn_file_actions_adddup2(&actions, out[1], 2);
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    // Only stdin, stdout and stderr reach wiimd, none of foobar2000's other files.
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT);
#endif
    char* argv[] = {const_cast<char*>(path_.c_str()), nullptr};
    int rc = posix_spawn(&pid_, path_.c_str(), &actions, &attr, argv, environ);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    close(in[0]);
    close(out[1]);
    if (rc != 0) {
        close(in[1]);
        close(out[0]);
        pid_ = -1;
        std::string why = std::strerror(rc);
#ifdef EBADARCH
        if (rc == EBADARCH) why = "it is built for Apple Silicon Macs only";
#endif
        log_("cannot start " + path_ + ": " + why);
        return false;
    }
    input_ = in[1];
#ifdef F_SETNOSIGPIPE
    // If wiimd has died, a write fails with EPIPE instead of killing foobar2000.
    fcntl(input_, F_SETNOSIGPIPE, 1);
#endif
    int output = out[0];
    reader_ = std::thread([this, output] { read_output(output); });
    return true;
}

void Helper::read_output(int fd) {
    std::string pending;
    char buf[4096];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        pending.append(buf, static_cast<size_t>(n));
        for (size_t eol; (eol = pending.find('\n')) != std::string::npos; pending.erase(0, eol + 1))
            log_(pending.substr(0, eol));
    }
    if (!pending.empty()) log_(pending);
    close(fd);
}

bool Helper::write_all(const std::string& data) {
    const char* p = data.data();
    size_t left = data.size();
    while (left > 0) {
        ssize_t n = write(input_, p, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        left -= static_cast<size_t>(n);
    }
    return true;
}

void Helper::send(const std::string& lines) {
    if (input_ < 0 && !start()) return;
    if (write_all(lines)) return;
    log_("wiimd stopped; starting it again.");
    stop();
    if (start()) write_all(lines);
}

void Helper::stop() {
    if (input_ >= 0) {
        close(input_);  // end of input: wiimd stops the WiiM and exits
        input_ = -1;
    }
    if (pid_ > 0) {
        using clock = std::chrono::steady_clock;
        auto deadline = clock::now() + std::chrono::seconds(6);
        int signal_sent = 0;
        for (;;) {
            if (waitpid(pid_, nullptr, WNOHANG) != 0) break;
            if (clock::now() > deadline) {
                if (signal_sent == SIGKILL) {
                    waitpid(pid_, nullptr, 0);
                    break;
                }
                signal_sent = signal_sent == 0 ? SIGTERM : SIGKILL;
                kill(pid_, signal_sent);
                deadline = clock::now() + std::chrono::seconds(1);
            }
            usleep(20 * 1000);
        }
        pid_ = -1;
    }
    if (reader_.joinable()) reader_.join();
}

}  // namespace foo_wiim
