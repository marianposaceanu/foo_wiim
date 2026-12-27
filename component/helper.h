#pragma once
// Runs wiimd, the helper program that talks to the WiiM, and sends it commands on its
// standard input. Its output lines go to the foobar2000 console.

#include <sys/types.h>

#include <functional>
#include <string>
#include <thread>

namespace foo_wiim {

class Helper {
public:
    using Log = std::function<void(const std::string&)>;

    Helper(std::string path, Log log);
    Helper(const Helper&) = delete;
    Helper& operator=(const Helper&) = delete;
    ~Helper();

    // Sends command lines, starting wiimd first if it isn't running (or has died).
    void send(const std::string& lines);
    // Closes wiimd's input so it stops the WiiM and exits; kills it if it takes too long.
    void stop();
    // wiimd's process id, or -1 when it isn't running.
    pid_t pid() const { return pid_; }

private:
    bool start();
    bool write_all(const std::string& data);
    void read_output(int fd);

    std::string path_;
    Log log_;
    pid_t pid_ = -1;
    int input_ = -1;
    std::thread reader_;
};

// wiimd's path: next to the component's own binary, in Contents/MacOS.
std::string helper_path();

// Escapes a tab-separated field of the command protocol (wiimd/lib/wiimd/protocol.rb).
std::string escape_field(const std::string& text);

}  // namespace foo_wiim
