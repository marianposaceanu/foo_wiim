#pragma once
// UPnP pieces for driving a MediaRenderer: device description, SOAP AVTransport calls,
// DIDL-Lite metadata and SSDP discovery.

#include <optional>
#include <string>
#include <vector>

namespace wiim {

std::string xml_escape(const std::string& s);
std::string xml_unescape(const std::string& s);

// Text inside the first <tag> (any namespace prefix) at or after `from`, or nullopt.
// If end is given, it receives the offset just past the closing tag.
std::optional<std::string> xml_text(const std::string& xml, const std::string& tag, size_t from = 0,
                                    size_t* end = nullptr);

struct Renderer {
    std::string name;
    std::string manufacturer;
    std::string model;
    std::string location;        // description URL
    std::string av_control_url;  // absolute AVTransport control URL
};

// Reads a device description. Returns nullopt if it has no AVTransport service.
std::optional<Renderer> parse_description(const std::string& xml, const std::string& location);

// Downloads and parses a device description.
std::optional<Renderer> fetch_renderer(const std::string& location, std::string* error);

struct TrackMeta {
    std::string title, artist, album;
    std::string mime;
    unsigned duration_s = 0;
};

std::string didl_lite(const std::string& url, const TrackMeta& meta);
std::string soap_envelope(const std::string& action, const std::string& args_xml);

class AVTransport {
public:
    explicit AVTransport(std::string control_url) : control_url_(std::move(control_url)) {}
    bool set_uri(const std::string& url, const std::string& didl, std::string* error);
    bool play(std::string* error);
    bool pause(std::string* error);
    bool stop(std::string* error);
    // CurrentTransportState: PLAYING, PAUSED_PLAYBACK, STOPPED, TRANSITIONING, NO_MEDIA_PRESENT.
    std::optional<std::string> transport_state(std::string* error);
    // CurrentURI from GetMediaInfo, to tell whether the renderer is still playing our stream.
    std::optional<std::string> current_uri(std::string* error);

private:
    std::optional<std::string> call(const std::string& action, const std::string& args, std::string* error);
    std::string control_url_;
};

// Description URLs (LOCATION headers) of the MediaRenderers that answer an SSDP search.
std::vector<std::string> ssdp_search(int timeout_ms);
std::optional<std::string> ssdp_location(const std::string& response);

}  // namespace wiim
