#include "stdafx.h"

#include <vector>

#include "component.h"
#include "core/file_server.h"

namespace foo_wiim {
namespace {

static constexpr GUID guid_ctx_group = {0x54f56ff2, 0xbdc8, 0x4191, {0x9f, 0x6f, 0x94, 0x67, 0x89, 0xe0, 0xfc, 0x36}};
static constexpr GUID guid_ctx_play = {0xc751d0ff, 0xe5e3, 0x4ad5, {0xae, 0xe0, 0x06, 0x48, 0xb8, 0x0f, 0xa7, 0x99}};
static constexpr GUID guid_ctx_enqueue = {0x98962c89, 0x5aa2, 0x46ab, {0x95, 0xd6, 0xe7, 0xe0, 0xda, 0x82, 0xa5, 0x76}};
static constexpr GUID guid_mm_group = {0x2cad4235, 0x728e, 0x4bc4, {0xa8, 0xa4, 0xf9, 0x36, 0x49, 0xd8, 0xd5, 0x97}};
static constexpr GUID guid_mm_pause = {0xe772fe5c, 0x748a, 0x4dfe, {0x82, 0x95, 0x00, 0x63, 0x59, 0x58, 0x72, 0x90}};
static constexpr GUID guid_mm_next = {0xbce3dcdc, 0x5fc6, 0x4f61, {0x80, 0x61, 0x97, 0xc6, 0x7e, 0xb8, 0x72, 0x23}};
static constexpr GUID guid_mm_stop = {0xe88dae21, 0xbb67, 0x42ba, {0xbc, 0xa1, 0xb1, 0xeb, 0x5c, 0xb3, 0xad, 0xb2}};
static constexpr GUID guid_mm_reconnect = {0xa5df6b29, 0xc3cd, 0x4b1d, {0xb8, 0x7a, 0xc4, 0xee, 0x9c, 0x70, 0xee, 0xe2}};

// Turns the selection into local files. Tracks inside archives or cue sheets, subsongs
// (SACD ISOs, multi-track files) and network streams cannot be served as plain files.
std::vector<wiim::Track> to_tracks(metadb_handle_list_cref items) {
    // Compiled per call: service pointers must not outlive the service system in statics.
    titleformat_object::ptr title, artist, album;
    auto compiler = titleformat_compiler::get();
    compiler->compile_safe(title, "%title%");
    compiler->compile_safe(artist, "%artist%");
    compiler->compile_safe(album, "%album%");
    std::vector<wiim::Track> tracks;
    size_t skipped = 0;
    for (size_t i = 0; i < items.get_count(); ++i) {
        const metadb_handle_ptr& h = items[i];
        pfc::string8 native;
        if (h->get_subsong_index() != 0 || !filesystem::g_get_native_path(h->get_path(), native)) {
            ++skipped;
            continue;
        }
        wiim::Track t;
        t.path = native.c_str();
        pfc::string8 text;
        h->format_title(nullptr, text, title, nullptr);
        t.meta.title = text.c_str();
        h->format_title(nullptr, text, artist, nullptr);
        t.meta.artist = text.c_str();
        h->format_title(nullptr, text, album, nullptr);
        t.meta.album = text.c_str();
        if (t.meta.artist == "?") t.meta.artist.clear();
        if (t.meta.album == "?") t.meta.album.clear();
        t.meta.mime = wiim::mime_for_path(t.path);
        double length = h->get_length();
        t.meta.duration_s = length > 0 ? static_cast<unsigned>(length + 0.5) : 0;
        tracks.push_back(std::move(t));
    }
    if (skipped)
        FB2K_console_formatter() << "WiiM: skipped " << skipped
                                 << " track(s) that are not plain local files (cue sheet, archive, SACD ISO or stream).";
    return tracks;
}

contextmenu_group_popup_factory g_ctx_group(guid_ctx_group, contextmenu_groups::root, "WiiM", 0);

class wiim_contextmenu : public contextmenu_item_simple {
public:
    enum { cmd_play, cmd_enqueue, cmd_total };
    GUID get_parent() override { return guid_ctx_group; }
    unsigned get_num_items() override { return cmd_total; }
    void get_item_name(unsigned index, pfc::string_base& out) override {
        out = index == cmd_play ? "Play on WiiM" : "Add to WiiM queue";
    }
    GUID get_item_guid(unsigned index) override { return index == cmd_play ? guid_ctx_play : guid_ctx_enqueue; }
    bool get_item_description(unsigned index, pfc::string_base& out) override {
        out = index == cmd_play ? "Plays the selected tracks on the WiiM, replacing its queue."
                                : "Adds the selected tracks to the end of the WiiM queue.";
        return true;
    }
    void context_command(unsigned index, metadb_handle_list_cref data, const GUID&) override {
        auto* c = controller();
        if (!c) return;
        auto tracks = to_tracks(data);
        if (tracks.empty()) return;
        apply_settings();
        if (index == cmd_play) c->play(std::move(tracks));
        else c->enqueue(std::move(tracks));
    }
};

contextmenu_item_factory_t<wiim_contextmenu> g_ctx_factory;

mainmenu_group_popup_factory g_mm_group(guid_mm_group, mainmenu_groups::playback, mainmenu_commands::sort_priority_dontcare,
                                        "WiiM");

class wiim_mainmenu : public mainmenu_commands {
public:
    enum { cmd_pause, cmd_next, cmd_stop, cmd_reconnect, cmd_total };
    t_uint32 get_command_count() override { return cmd_total; }
    GUID get_command(t_uint32 index) override {
        static const GUID guids[cmd_total] = {guid_mm_pause, guid_mm_next, guid_mm_stop, guid_mm_reconnect};
        return index < cmd_total ? guids[index] : pfc::guid_null;
    }
    void get_name(t_uint32 index, pfc::string_base& out) override {
        static const char* names[cmd_total] = {"Play/Pause", "Next track", "Stop", "Reconnect"};
        out = index < cmd_total ? names[index] : "";
    }
    bool get_description(t_uint32 index, pfc::string_base& out) override {
        static const char* text[cmd_total] = {
            "Pauses or resumes what foobar2000 sent to the WiiM.", "Skips to the next track in the WiiM queue.",
            "Stops playback on the WiiM.", "Finds the WiiM again, after a network or settings change."};
        if (index >= cmd_total) return false;
        out = text[index];
        return true;
    }
    GUID get_parent() override { return guid_mm_group; }
    void execute(t_uint32 index, ctx_t) override {
        auto* c = controller();
        if (!c) return;
        apply_settings();
        switch (index) {
            case cmd_pause: c->pause_resume(); break;
            case cmd_next: c->next(); break;
            case cmd_stop: c->stop(); break;
            case cmd_reconnect: c->reconnect(); break;
            default: break;
        }
    }
};

mainmenu_commands_factory_t<wiim_mainmenu> g_mm_factory;

}  // namespace
}  // namespace foo_wiim
