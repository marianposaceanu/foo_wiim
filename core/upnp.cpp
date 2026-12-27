#include "upnp.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>

#include "http.h"
#include "net.h"

namespace wiim {

std::string xml_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out += c;
        }
    }
    return out;
}

std::string xml_unescape(const std::string& s) {
    static const std::pair<const char*, char> entities[] = {
        {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&amp;", '&'}};
    std::string out;
    for (size_t i = 0; i < s.size();) {
        bool matched = false;
        if (s[i] == '&') {
            for (const auto& [name, ch] : entities) {
                size_t n = std::char_traits<char>::length(name);
                if (s.compare(i, n, name) == 0) {
                    out += ch;
                    i += n;
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) out += s[i++];
    }
    return out;
}

namespace {
// Local name of the element whose name starts at s[pos] (after '<' or '</').
std::string element_name(const std::string& s, size_t pos, size_t* name_end) {
    size_t e = pos;
    while (e < s.size() && !std::isspace(static_cast<unsigned char>(s[e])) && s[e] != '>' && s[e] != '/') ++e;
    *name_end = e;
    std::string name = s.substr(pos, e - pos);
    size_t colon = name.find(':');
    return colon == std::string::npos ? name : name.substr(colon + 1);
}
}  // namespace

std::optional<std::string> xml_text(const std::string& xml, const std::string& tag, size_t from, size_t* end) {
    for (size_t p = xml.find('<', from); p != std::string::npos; p = xml.find('<', p + 1)) {
        if (p + 1 >= xml.size() || xml[p + 1] == '/' || xml[p + 1] == '?' || xml[p + 1] == '!') continue;
        size_t name_end = 0;
        if (element_name(xml, p + 1, &name_end) != tag) continue;
        size_t gt = xml.find('>', name_end);
        if (gt == std::string::npos) return std::nullopt;
        if (xml[gt - 1] == '/') {
            if (end) *end = gt + 1;
            return std::string();
        }
        int depth = 0;
        for (size_t q = xml.find('<', gt + 1); q != std::string::npos; q = xml.find('<', q + 1)) {
            if (q + 1 >= xml.size()) break;
            bool closing = xml[q + 1] == '/';
            size_t ne = 0;
            if (element_name(xml, q + (closing ? 2 : 1), &ne) != tag) continue;
            if (!closing) {
                size_t g = xml.find('>', ne);
                if (g != std::string::npos && xml[g - 1] != '/') ++depth;
                continue;
            }
            if (depth-- > 0) continue;
            if (end) *end = xml.find('>', q) + 1;
            return xml.substr(gt + 1, q - gt - 1);
        }
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<Renderer> parse_description(const std::string& xml, const std::string& location) {
    Renderer r;
    r.location = location;
    r.name = trim(xml_unescape(xml_text(xml, "friendlyName").value_or("")));
    r.manufacturer = trim(xml_unescape(xml_text(xml, "manufacturer").value_or("")));
    r.model = trim(xml_unescape(xml_text(xml, "modelName").value_or("")));
    std::string base = trim(xml_text(xml, "URLBase").value_or(""));
    if (base.empty()) base = location;
    size_t pos = 0, next = 0;
    while (auto service = xml_text(xml, "service", pos, &next)) {
        pos = next;
        if (xml_text(*service, "serviceType").value_or("").find(":AVTransport:") == std::string::npos) continue;
        std::string control = trim(xml_unescape(xml_text(*service, "controlURL").value_or("")));
        if (control.empty()) continue;
        r.av_control_url = resolve_url(base, control);
        return r;
    }
    return std::nullopt;
}

std::optional<Renderer> fetch_renderer(const std::string& location, std::string* error) {
    auto url = parse_url(location);
    if (!url) {
        if (error) *error = "not an http URL: " + location;
        return std::nullopt;
    }
    auto resp = http_request(*url, "GET", {}, "", 4000, error);
    if (!resp) return std::nullopt;
    if (resp->status != 200) {
        if (error) *error = "description returned HTTP " + std::to_string(resp->status);
        return std::nullopt;
    }
    auto r = parse_description(resp->body, location);
    if (!r && error) *error = "no AVTransport service in " + location;
    return r;
}

std::string didl_lite(const std::string& url, const TrackMeta& meta) {
    std::string res = "<res protocolInfo=\"http-get:*:" + xml_escape(meta.mime) + ":*\"";
    if (meta.duration_s) {
        char d[32];
        std::snprintf(d, sizeof d, "%u:%02u:%02u.000", meta.duration_s / 3600, meta.duration_s / 60 % 60,
                      meta.duration_s % 60);
        res += std::string(" duration=\"") + d + "\"";
    }
    res += ">" + xml_escape(url) + "</res>";
    std::string item = "<dc:title>" + xml_escape(meta.title.empty() ? "Track" : meta.title) + "</dc:title>";
    if (!meta.artist.empty())
        item += "<upnp:artist>" + xml_escape(meta.artist) + "</upnp:artist><dc:creator>" + xml_escape(meta.artist) +
                "</dc:creator>";
    if (!meta.album.empty()) item += "<upnp:album>" + xml_escape(meta.album) + "</upnp:album>";
    return "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
           "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">"
           "<item id=\"0\" parentID=\"-1\" restricted=\"1\">" +
           item + "<upnp:class>object.item.audioItem.musicTrack</upnp:class>" + res + "</item></DIDL-Lite>";
}

std::string soap_envelope(const std::string& action, const std::string& args_xml) {
    return "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
           "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
           "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
           "<u:" + action + " xmlns:u=\"urn:schemas-upnp-org:service:AVTransport:1\">"
           "<InstanceID>0</InstanceID>" + args_xml + "</u:" + action + "></s:Body></s:Envelope>";
}

std::optional<std::string> AVTransport::call(const std::string& action, const std::string& args, std::string* error) {
    auto url = parse_url(control_url_);
    if (!url) {
        if (error) *error = "bad control URL " + control_url_;
        return std::nullopt;
    }
    auto resp = http_request(*url, "POST",
                             {{"Content-Type", "text/xml; charset=\"utf-8\""},
                              {"SOAPACTION", "\"urn:schemas-upnp-org:service:AVTransport:1#" + action + "\""}},
                             soap_envelope(action, args), 5000, error);
    if (!resp) return std::nullopt;
    if (resp->status != 200) {
        if (error) {
            std::string why = xml_text(resp->body, "errorDescription").value_or("");
            *error = action + " failed: HTTP " + std::to_string(resp->status) + (why.empty() ? "" : " (" + why + ")");
        }
        return std::nullopt;
    }
    return resp->body;
}

bool AVTransport::set_uri(const std::string& url, const std::string& didl, std::string* error) {
    return call("SetAVTransportURI",
                "<CurrentURI>" + xml_escape(url) + "</CurrentURI><CurrentURIMetaData>" + xml_escape(didl) +
                    "</CurrentURIMetaData>",
                error)
        .has_value();
}

bool AVTransport::play(std::string* error) { return call("Play", "<Speed>1</Speed>", error).has_value(); }
bool AVTransport::pause(std::string* error) { return call("Pause", "", error).has_value(); }
bool AVTransport::stop(std::string* error) { return call("Stop", "", error).has_value(); }

std::optional<std::string> AVTransport::transport_state(std::string* error) {
    auto body = call("GetTransportInfo", "", error);
    if (!body) return std::nullopt;
    return trim(xml_text(*body, "CurrentTransportState").value_or(""));
}

std::optional<std::string> AVTransport::current_uri(std::string* error) {
    auto body = call("GetMediaInfo", "", error);
    if (!body) return std::nullopt;
    return trim(xml_unescape(xml_text(*body, "CurrentURI").value_or("")));
}

std::optional<std::string> ssdp_location(const std::string& response) {
    size_t pos = 0;
    while (pos < response.size()) {
        size_t eol = response.find("\r\n", pos);
        if (eol == std::string::npos) eol = response.size();
        std::string line = response.substr(pos, eol - pos);
        size_t colon = line.find(':');
        if (colon != std::string::npos && lower(trim(line.substr(0, colon))) == "location")
            return trim(line.substr(colon + 1));
        pos = eol + 2;
    }
    return std::nullopt;
}

std::vector<std::string> ssdp_search(int timeout_ms) {
    std::vector<std::string> found;
    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return found;
    unsigned char ttl = 2;
    setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    sockaddr_in group{};
    group.sin_family = AF_INET;
    group.sin_port = htons(1900);
    inet_pton(AF_INET, "239.255.255.250", &group.sin_addr);
    const std::string msg =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\n"
        "ST: urn:schemas-upnp-org:device:MediaRenderer:1\r\n\r\n";
    for (int i = 0; i < 2; ++i)
        ::sendto(fd, msg.data(), msg.size(), 0, reinterpret_cast<sockaddr*>(&group), sizeof group);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    char buf[2048];
    for (;;) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) break;
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, static_cast<int>(left.count())) != 1) break;
        ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) continue;
        auto loc = ssdp_location(std::string(buf, static_cast<size_t>(n)));
        if (loc && std::find(found.begin(), found.end(), *loc) == found.end()) found.push_back(*loc);
    }
    ::close(fd);
    return found;
}

}  // namespace wiim
