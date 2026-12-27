#include "controller.h"

#include "http.h"
#include "net.h"

namespace wiim {

namespace {
std::string describe(const TrackMeta& m) {
    if (m.artist.empty()) return m.title;
    return m.artist + " - " + m.title;
}
}  // namespace

std::optional<Renderer> choose_renderer(const std::vector<Renderer>& candidates, const std::string& host_hint) {
    for (const auto& r : candidates) {
        if (host_hint.empty()) {
            std::string id = lower(r.manufacturer + " " + r.name + " " + r.model);
            if (id.find("wiim") != std::string::npos || id.find("linkplay") != std::string::npos) return r;
        } else if (auto u = parse_url(r.location); u && u->host == host_hint) {
            return r;
        }
    }
    return std::nullopt;
}

Controller::Controller(Log log) : log_(std::move(log)) {
    worker_ = std::thread([this] { run(); });
}

Controller::~Controller() { shutdown(); }

void Controller::shutdown() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        quit_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) worker_.join();
}

void Controller::post(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (quit_) return;
        commands_.push_back(std::move(fn));
    }
    cv_.notify_all();
}

void Controller::configure(ControllerOptions o) {
    post([this, o = std::move(o)] {
        bool changed = o.target != options_.target || o.port != options_.port;
        options_ = o;
        if (changed) {
            server_.stop();
            avt_.reset();
            renderer_.reset();
            active_ = false;
        }
    });
}

void Controller::play(std::vector<Track> tracks) {
    post([this, tracks = std::move(tracks)]() mutable {
        if (tracks.empty() || !ensure_connected()) return;
        server_.clear();
        queue_ = std::move(tracks);
        start_track(0);
    });
}

void Controller::enqueue(std::vector<Track> tracks) {
    post([this, tracks = std::move(tracks)]() mutable {
        if (tracks.empty() || !ensure_connected()) return;
        size_t first_new = queue_.size();
        for (auto& t : tracks) queue_.push_back(std::move(t));
        log_("Added " + std::to_string(queue_.size() - first_new) + " track(s); queue has " +
             std::to_string(queue_.size()) + ".");
        if (!active_) start_track(first_new);
    });
}

void Controller::pause_resume() {
    post([this] {
        if (!active_ || !avt_) return log_("Nothing is playing on the WiiM from foobar2000.");
        std::string err;
        bool ok = paused_ ? avt_->play(&err) : avt_->pause(&err);
        if (!ok) return log_(err);
        paused_ = !paused_;
        log_(paused_ ? "Paused." : "Resumed.");
    });
}

void Controller::next() {
    post([this] {
        if (!active_) return log_("Nothing is playing on the WiiM from foobar2000.");
        if (index_ + 1 >= queue_.size()) return log_("This is the last track in the queue.");
        start_track(index_ + 1);
    });
}

void Controller::stop() {
    post([this] {
        std::string err;
        if (avt_ && !avt_->stop(&err)) log_(err);
        active_ = paused_ = false;
    });
}

void Controller::reconnect() {
    post([this] {
        server_.stop();
        avt_.reset();
        renderer_.reset();
        active_ = false;
        ensure_connected();
    });
}

bool Controller::ensure_connected() {
    if (avt_ && server_.running()) return true;
    std::string err;
    const std::string& target = options_.target;
    std::optional<Renderer> r;
    if (lower(target.substr(0, 7)) == "http://") {
        r = fetch_renderer(target, &err);
    } else {
        log_(target.empty() ? "Looking for a WiiM on the network..." : "Looking for the renderer at " + target + "...");
        std::vector<Renderer> found;
        for (const auto& location : ssdp_search(3000))
            if (auto x = fetch_renderer(location, nullptr)) found.push_back(*x);
        r = choose_renderer(found, target);
        // Linkplay devices usually serve their description here; used only when SSDP finds nothing.
        if (!r && !target.empty()) r = fetch_renderer("http://" + target + ":49152/description.xml", &err);
        if (!r && err.empty()) {
            std::string names;
            for (const auto& f : found) names += (names.empty() ? "" : ", ") + f.name;
            err = found.empty() ? "no UPnP renderer answered (check that the Mac and the WiiM share a network, "
                                  "and that foobar2000 may use the local network)"
                                : "found renderers, but none is a WiiM: " + names +
                                      ". Set its IP in Preferences > Advanced > Playback > WiiM.";
        }
    }
    if (!r) {
        log_("Cannot reach the WiiM: " + err);
        return false;
    }
    auto control = parse_url(r->av_control_url);
    std::string ip = control ? net::local_ip_for(control->host) : "";
    if (ip.empty()) {
        log_("Cannot find a local network address that reaches " + r->name);
        return false;
    }
    if (!server_.start(ip, options_.port, &err)) {
        log_("Cannot start the file server: " + err);
        return false;
    }
    renderer_ = r;
    avt_ = std::make_unique<AVTransport>(r->av_control_url);
    log_("Connected to " + r->name + " (" + control->host + "); serving files from " + ip + ":" +
         std::to_string(server_.port()) + ".");
    return true;
}

void Controller::start_track(size_t index) {
    index_ = index;
    const Track& t = queue_[index];
    current_url_ = server_.publish(t.path);
    std::string err;
    if (!avt_->set_uri(current_url_, didl_lite(current_url_, t.meta), &err) || !avt_->play(&err)) {
        active_ = false;
        return log_("Could not start " + describe(t.meta) + ": " + err);
    }
    active_ = true;
    paused_ = false;
    seen_playing_ = false;
    started_at_ = last_poll_ = std::chrono::steady_clock::now();
    played_ = {};
    log_("Playing on " + renderer_->name + " [" + std::to_string(index + 1) + "/" + std::to_string(queue_.size()) +
         "]: " + describe(t.meta));
}

void Controller::poll() {
    static constexpr int max_failures = 5;
    std::string err;
    auto state = avt_->transport_state(&err);
    if (!state) {
        if (++poll_failures_ == max_failures) {
            active_ = false;
            poll_failures_ = 0;
            log_("Lost contact with the WiiM: " + err);
        }
        return;
    }
    poll_failures_ = 0;
    const auto now = std::chrono::steady_clock::now();
    const auto since_last = now - last_poll_;
    last_poll_ = now;
    // Follow the device, so pausing or resuming from the WiiM app or remote stays in step.
    if (*state == "PLAYING") {
        seen_playing_ = true;
        paused_ = false;
        played_ += since_last;
        return;
    }
    if (*state == "PAUSED_PLAYBACK") {
        seen_playing_ = paused_ = true;
        return;
    }
    if (*state == "TRANSITIONING") return;
    // STOPPED or NO_MEDIA_PRESENT
    const TrackMeta& meta = queue_[index_].meta;
    if (!seen_playing_) {
        if (now - started_at_ < options_.start_timeout) return;
        log_("The WiiM did not start " + describe(meta) + "; skipping it.");
    } else if (auto uri = avt_->current_uri(&err); uri && !uri->empty() && *uri != current_url_) {
        active_ = false;
        return log_("The WiiM switched to another source; foobar2000 stopped sending it tracks.");
    } else if (meta.duration_s > 0 &&
               played_ + std::chrono::seconds(15) < std::chrono::seconds(meta.duration_s)) {
        // Stopped well before the end: someone pressed Stop on the WiiM.
        active_ = paused_ = false;
        return log_("Stopped on the WiiM.");
    }
    if (index_ + 1 < queue_.size()) {
        start_track(index_ + 1);
    } else {
        active_ = false;
        log_("Queue finished.");
    }
}

void Controller::run() {
    for (;;) {
        std::function<void()> fn;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait_for(lock, options_.poll_interval, [this] { return quit_ || !commands_.empty(); });
            if (quit_) break;
            if (!commands_.empty()) {
                fn = std::move(commands_.front());
                commands_.pop_front();
            }
        }
        if (fn) {
            fn();
        } else if (active_ && avt_) {
            poll();
        }
    }
    std::string err;
    if (active_ && avt_) avt_->stop(&err);  // the stream dies with the server
    server_.stop();
}

}  // namespace wiim
