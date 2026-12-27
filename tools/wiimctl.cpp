// wiimctl: try the core without foobar2000.
//   wiimctl discover                 list UPnP renderers on the network
//   wiimctl play TARGET FILE...      play files on TARGET ("" = auto, IP, or description URL)
//   wiimctl serve FILE [IP]          serve one file and print its URL (for curl tests)

#include <csignal>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "../core/controller.h"
#include "../core/file_server.h"
#include "../core/upnp.h"

using namespace wiim;

static volatile std::sig_atomic_t stop_requested = 0;

static void wait_for_signal() {
    std::signal(SIGINT, [](int) { stop_requested = 1; });
    std::signal(SIGTERM, [](int) { stop_requested = 1; });
    while (!stop_requested) std::this_thread::sleep_for(std::chrono::milliseconds(200));
}

static std::string base_name(const std::string& path) {
    size_t slash = path.find_last_of('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    return name.substr(0, name.find_last_of('.'));
}

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (!args.empty() && args[0] == "discover") {
        for (const auto& location : ssdp_search(3000)) {
            std::string err;
            auto r = fetch_renderer(location, &err);
            if (r) std::printf("%s | %s %s | %s\n", r->name.c_str(), r->manufacturer.c_str(), r->model.c_str(), location.c_str());
            else std::printf("(unusable) %s: %s\n", location.c_str(), err.c_str());
        }
        return 0;
    }
    if (args.size() >= 3 && args[0] == "play") {
        Controller c([](const std::string& m) { std::printf("%s\n", m.c_str()); std::fflush(stdout); });
        ControllerOptions o;
        o.target = args[1];
        c.configure(o);
        std::vector<Track> tracks;
        for (size_t i = 2; i < args.size(); ++i) tracks.push_back({args[i], {base_name(args[i]), "", "", mime_for_path(args[i]), 0}});
        c.play(std::move(tracks));
        std::printf("Ctrl-C stops playback.\n");
        wait_for_signal();
        c.shutdown();
        return 0;
    }
    if (args.size() >= 2 && args[0] == "serve") {
        FileServer s;
        std::string err;
        if (!s.start(args.size() > 2 ? args[2] : "127.0.0.1", 0, &err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        std::printf("%s\n", s.publish(args[1]).c_str());
        std::fflush(stdout);
        wait_for_signal();
        return 0;
    }
    std::fprintf(stderr, "usage: wiimctl discover | play TARGET FILE... | serve FILE [IP]\n");
    return 2;
}
