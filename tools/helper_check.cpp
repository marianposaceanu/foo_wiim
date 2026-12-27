// Runs component/helper.cpp against a real wiimd, without foobar2000:
//   helper_check WIIMD                      checks output, restart and shutdown (CI runs this)
//   helper_check WIIMD play TARGET FILE...  plays files through the same path the plug-in uses

#include <signal.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../component/helper.h"

using foo_wiim::escape_field;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: helper_check WIIMD [play TARGET FILE...]\n");
        return 2;
    }
    std::mutex mu;
    std::vector<std::string> lines;
    foo_wiim::Helper helper(argv[1], [&](const std::string& line) {
        std::lock_guard<std::mutex> lock(mu);
        lines.push_back(line);
        std::printf("wiimd: %s\n", line.c_str());
    });

    if (argc >= 5 && std::string(argv[2]) == "play") {
        std::string commands = "configure\t" + escape_field(argv[3]) + "\t0\n";
        for (int i = 4; i < argc; ++i) commands += "track\t" + escape_field(argv[i]) + "\t\t\t\t0\n";
        helper.send(commands + "play\n");
        std::this_thread::sleep_for(std::chrono::seconds(15));
        helper.stop();
        return 0;
    }

    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) ++failures;
        std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    };
    auto saw = [&](const std::string& text) {
        for (int i = 0; i < 50; ++i) {
            {
                std::lock_guard<std::mutex> lock(mu);
                for (const auto& l : lines)
                    if (l.find(text) != std::string::npos) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return false;
    };

    check(escape_field("a\tb\\c\nd") == "a\\tb\\\\c\\nd", "fields are escaped as wiimd unescapes them");
    helper.send("first\n");
    check(saw("Ignored an unknown command: first"), "wiimd starts and its output reaches the log");

    pid_t old_pid = helper.pid();
    kill(old_pid, SIGKILL);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    helper.send("second\n");
    check(saw("starting it again") && saw("Ignored an unknown command: second"), "a dead wiimd is started again");

    pid_t pid = helper.pid();
    auto started = std::chrono::steady_clock::now();
    helper.stop();
    auto took = std::chrono::steady_clock::now() - started;
    check(helper.pid() == -1 && kill(pid, 0) == -1 && errno == ESRCH, "stop() ends wiimd and reaps it");
    check(took < std::chrono::seconds(2), "wiimd exits promptly when its input closes");
    return failures == 0 ? 0 : 1;
}
