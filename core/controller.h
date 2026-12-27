#pragma once
// Plays a queue of local files on a UPnP renderer. Every network call runs on one worker
// thread; the public methods only post commands, so they are safe to call from a UI thread.

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "file_server.h"
#include "upnp.h"

namespace wiim {

struct Track {
    std::string path;  // local file
    TrackMeta meta;
};

struct ControllerOptions {
    // "" = discover by SSDP, an IP or host name, or a full description URL.
    std::string target;
    uint16_t port = 0;  // HTTP server port, 0 = any free port
    std::chrono::milliseconds poll_interval{1000};
    std::chrono::milliseconds start_timeout{20000};
};

class Controller {
public:
    using Log = std::function<void(const std::string&)>;

    explicit Controller(Log log);
    ~Controller();

    void configure(ControllerOptions options);  // takes effect on the next connection
    void play(std::vector<Track> tracks);        // replace the queue and start
    void enqueue(std::vector<Track> tracks);     // append; starts if idle
    void pause_resume();
    void next();
    void stop();
    void reconnect();  // forget the renderer and find it again
    void shutdown();   // stop the worker and the server; idempotent

private:
    void post(std::function<void()> fn);
    void run();
    bool ensure_connected();
    void start_track(size_t index);
    void poll();

    Log log_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> commands_;
    bool quit_ = false;
    std::thread worker_;

    // Worker-thread state only.
    ControllerOptions options_;
    std::optional<Renderer> renderer_;
    std::unique_ptr<AVTransport> avt_;
    FileServer server_;
    std::vector<Track> queue_;
    size_t index_ = 0;
    std::string current_url_;
    bool active_ = false;
    bool paused_ = false;
    bool seen_playing_ = false;
    int poll_failures_ = 0;
    std::chrono::steady_clock::time_point started_at_;
    std::chrono::steady_clock::time_point last_poll_;
    std::chrono::steady_clock::duration played_{};  // time seen in PLAYING for the current track
};

// Picks the renderer whose host is host_hint if one is given, otherwise the first WiiM or
// Linkplay device. Other renderers (TVs, speakers) are never picked without a hint.
std::optional<Renderer> choose_renderer(const std::vector<Renderer>& candidates, const std::string& host_hint);

}  // namespace wiim
