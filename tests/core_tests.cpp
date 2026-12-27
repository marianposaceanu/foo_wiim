// Tests for the portable core. Network tests run on loopback only.

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../core/controller.h"
#include "../core/file_server.h"
#include "../core/http.h"
#include "../core/upnp.h"

using namespace wiim;

static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                 \
        }                                                               \
    } while (0)

static void test_parsing() {
    ByteRange r;
    CHECK(parse_range("bytes=10-19", 100, &r) == RangeResult::ok && r.first == 10 && r.last == 19);
    CHECK(parse_range("bytes=90-", 100, &r) == RangeResult::ok && r.first == 90 && r.last == 99);
    CHECK(parse_range("bytes=-5", 100, &r) == RangeResult::ok && r.first == 95 && r.last == 99);
    CHECK(parse_range("bytes=50-500", 100, &r) == RangeResult::ok && r.last == 99);
    CHECK(parse_range("bytes=100-", 100, &r) == RangeResult::unsatisfiable);
    CHECK(parse_range("bytes=0-1,5-6", 100, &r) == RangeResult::none);
    CHECK(parse_range("items=0-1", 100, &r) == RangeResult::none);

    auto u = parse_url("http://192.168.1.20:49152/description.xml");
    CHECK(u && u->host == "192.168.1.20" && u->port == 49152 && u->path == "/description.xml");
    CHECK(!parse_url("https://x/") && !parse_url("http://x:99999/"));
    CHECK(resolve_url("http://h:1/a/desc.xml", "ctl") == "http://h:1/a/ctl");
    CHECK(resolve_url("http://h:1/a/desc.xml", "/upnp/ctl") == "http://h:1/upnp/ctl");

    auto loc = ssdp_location("HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nLocation: http://h:2/d.xml\r\n\r\n");
    CHECK(loc && *loc == "http://h:2/d.xml");

    std::string didl = didl_lite("http://h/t/x.flac", {"A & B", "Artist", "Album", "audio/flac", 3725});
    CHECK(didl.find("A &amp; B") != std::string::npos);
    CHECK(didl.find("protocolInfo=\"http-get:*:audio/flac:*\"") != std::string::npos);
    CHECK(didl.find("duration=\"1:02:05.000\"") != std::string::npos);
    CHECK(xml_unescape(xml_escape("<a href=\"x\">'&'</a>")) == "<a href=\"x\">'&'</a>");
    CHECK(mime_for_path("/m/Song.FLAC") == "audio/flac" && mime_for_path("/m/x.y/noext") == "application/octet-stream");
}

static const char* kDescription =
    "<?xml version=\"1.0\"?><root xmlns=\"urn:schemas-upnp-org:device-1-0\"><device>"
    "<friendlyName>WiiM Ultra-Test</friendlyName><manufacturer>Linkplay</manufacturer><modelName>WiiM Ultra</modelName>"
    "<serviceList><service><serviceType>urn:schemas-upnp-org:service:RenderingControl:1</serviceType>"
    "<controlURL>/upnp/control/rendercontrol1</controlURL></service>"
    "<service><serviceType>urn:schemas-upnp-org:service:AVTransport:1</serviceType>"
    "<controlURL>upnp/control/rendertransport1</controlURL></service></serviceList></device></root>";

static void test_description() {
    auto r = parse_description(kDescription, "http://10.0.0.5:49152/description.xml");
    CHECK(r && r->name == "WiiM Ultra-Test" && r->manufacturer == "Linkplay");
    CHECK(r && r->av_control_url == "http://10.0.0.5:49152/upnp/control/rendertransport1");
    CHECK(!parse_description("<root><device/></root>", "http://h/"));
    Renderer tv{"TV", "Acme", "T1", "http://10.0.0.9:1/d.xml", "http://10.0.0.9:1/c"};
    CHECK(!choose_renderer({tv}, "") && choose_renderer({tv, *r}, "")->name == "WiiM Ultra-Test");
    CHECK(choose_renderer({tv, *r}, "10.0.0.9")->name == "TV");
}

static std::string temp_file(size_t size) {
    char path[] = "/tmp/foo_wiim_testXXXXXX";
    int fd = mkstemp(path);
    std::string data;
    for (size_t i = 0; i < size; ++i) data += static_cast<char>('a' + i % 26);
    CHECK(write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size()));
    close(fd);
    return path;
}

static void test_file_server(const std::string& file) {
    FileServer s;
    std::string err;
    CHECK(s.start("127.0.0.1", 0, &err));
    std::string url = s.publish(file);
    auto u = parse_url(url);
    CHECK(u && u->path.compare(0, 3, "/t/") == 0);
    auto whole = http_request(*u, "GET", {}, "", 2000);
    CHECK(whole && whole->status == 200 && whole->body.size() == 1000 && whole->headers["accept-ranges"] == "bytes");
    auto part = http_request(*u, "GET", {{"Range", "bytes=26-30"}}, "", 2000);
    CHECK(part && part->status == 206 && part->body == "abcde" && part->headers["content-range"] == "bytes 26-30/1000");
    auto head = http_request(*u, "HEAD", {}, "", 2000);
    CHECK(head && head->status == 200 && head->body.empty() && head->headers["content-length"] == "1000");
    auto bad = http_request(*u, "GET", {{"Range", "bytes=5000-"}}, "", 2000);
    CHECK(bad && bad->status == 416);
    Url other = *u;
    other.path = "/t/0000.flac";
    CHECK(http_request(other, "GET", {}, "", 2000)->status == 404);
    other.path = file;  // a real path that was never published
    CHECK(http_request(other, "GET", {}, "", 2000)->status == 404);
    s.stop();
}

// Answers description and SOAP requests like a renderer and records the SOAP actions.
struct FakeRenderer {
    int fd = -1;
    uint16_t port = 0;
    std::atomic<bool> running{true};
    std::mutex mu;
    std::vector<std::string> actions;
    std::string last_uri;
    std::string state = "PLAYING";
    std::thread thread;

    FakeRenderer() {
        fd = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
        listen(fd, 8);
        socklen_t len = sizeof a;
        getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
        thread = std::thread([this] { loop(); });
    }
    ~FakeRenderer() {
        running = false;
        thread.join();
        close(fd);
    }
    void loop() {
        while (running) {
            pollfd p{fd, POLLIN, 0};
            if (poll(&p, 1, 100) != 1) continue;
            int c = accept(fd, nullptr, nullptr);
            std::string req;
            char buf[4096];
            for (;;) {
                size_t end = req.find("\r\n\r\n");
                if (end != std::string::npos) {
                    size_t cl = req.find("Content-Length: ");
                    size_t want = cl == std::string::npos ? 0 : std::stoul(req.substr(cl + 16));
                    if (req.size() >= end + 4 + want) break;
                }
                ssize_t n = recv(c, buf, sizeof buf, 0);
                if (n <= 0) break;
                req.append(buf, static_cast<size_t>(n));
            }
            std::string body;
            if (req.compare(0, 4, "GET ") == 0) {
                body = kDescription;
            } else {
                size_t hash = req.find("AVTransport:1#");
                std::string action = req.substr(hash + 14, req.find('"', hash) - hash - 14);
                std::lock_guard<std::mutex> lock(mu);
                actions.push_back(action);
                if (action == "SetAVTransportURI") last_uri = xml_unescape(*xml_text(req, "CurrentURI"));
                if (action == "GetTransportInfo")
                    body = "<s:Envelope><s:Body><u:GetTransportInfoResponse><CurrentTransportState>" + state +
                           "</CurrentTransportState></u:GetTransportInfoResponse></s:Body></s:Envelope>";
                if (action == "GetMediaInfo")
                    body = "<s:Envelope><s:Body><u:GetMediaInfoResponse><CurrentURI>" + xml_escape(last_uri) +
                           "</CurrentURI></u:GetMediaInfoResponse></s:Body></s:Envelope>";
            }
            std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nContent-Length: " +
                               std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
            send(c, resp.data(), resp.size(), 0);
            close(c);
        }
    }
    std::vector<std::string> snapshot() {
        std::lock_guard<std::mutex> lock(mu);
        return actions;
    }
    void set_state(const std::string& s) {
        std::lock_guard<std::mutex> lock(mu);
        state = s;
    }
    size_t count(const std::string& action) {
        auto a = snapshot();
        return static_cast<size_t>(std::count(a.begin(), a.end(), action));
    }
    // Waits up to 2 s for at least n calls of action.
    bool wait_for(const std::string& action, size_t n) {
        for (int i = 0; i < 100; ++i) {
            if (count(action) >= n) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    }
};

static void test_controller(const std::string& file) {
    FakeRenderer fake;
    std::vector<std::string> logs;
    std::mutex log_mu;
    Controller c([&](const std::string& m) {
        std::lock_guard<std::mutex> lock(log_mu);
        logs.push_back(m);
    });
    ControllerOptions o;
    o.target = "http://127.0.0.1:" + std::to_string(fake.port) + "/description.xml";
    o.poll_interval = std::chrono::milliseconds(50);
    c.configure(o);
    c.play({{file, {"Song", "Artist", "Album", "audio/flac", 0}}});
    for (int i = 0; i < 100 && fake.snapshot().size() < 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto actions = fake.snapshot();
    CHECK(actions.size() >= 3 && actions[0] == "SetAVTransportURI" && actions[1] == "Play" &&
          actions[2] == "GetTransportInfo");
    // The URI the renderer received must stream the file.
    std::string uri;
    {
        std::lock_guard<std::mutex> lock(fake.mu);
        uri = fake.last_uri;
    }
    auto u = parse_url(uri);
    auto got = u ? http_request(*u, "GET", {{"Range", "bytes=0-2"}}, "", 2000) : std::nullopt;
    CHECK(got && got->status == 206 && got->body == "abc");
    c.shutdown();
    actions = fake.snapshot();
    CHECK(!actions.empty() && actions.back() == "Stop");
}

// After a track ends the next one starts; a Stop pressed early on the WiiM ends the queue.
static void test_queue_advance(const std::string& file, unsigned duration_s, bool expect_advance) {
    FakeRenderer fake;
    Controller c([](const std::string&) {});
    ControllerOptions o;
    o.target = "http://127.0.0.1:" + std::to_string(fake.port) + "/description.xml";
    o.poll_interval = std::chrono::milliseconds(50);
    c.configure(o);
    TrackMeta meta{"Song", "", "", "audio/flac", duration_s};
    c.play({{file, meta}, {file, meta}});
    CHECK(fake.wait_for("GetTransportInfo", 2));  // seen PLAYING
    fake.set_state("STOPPED");
    if (expect_advance) {
        CHECK(fake.wait_for("SetAVTransportURI", 2));
    } else {
        CHECK(fake.wait_for("GetMediaInfo", 1));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        CHECK(fake.count("SetAVTransportURI") == 1);
    }
    c.shutdown();
}

int main() {
    std::string file = temp_file(1000);
    test_parsing();
    test_description();
    test_file_server(file);
    test_controller(file);
    test_queue_advance(file, 0, true);
    test_queue_advance(file, 600, false);
    std::remove(file.c_str());
    if (failures) std::fprintf(stderr, "%d check(s) failed\n", failures);
    else std::printf("all checks passed\n");
    return failures ? 1 : 0;
}
