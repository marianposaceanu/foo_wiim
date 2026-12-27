#include "stdafx.h"

#include <helpers/advconfig_impl.h>

#include <memory>

#include "component.h"
#include "core/http.h"

DECLARE_COMPONENT_VERSION("WiiM Sender", "0.1.0",
                          "Plays the selected tracks on a WiiM streamer (or another UPnP/DLNA renderer) on the "
                          "local network.\n\nfoobar2000 serves the original files over HTTP, so FLAC arrives "
                          "unchanged, up to what the renderer supports.");

VALIDATE_COMPONENT_FILENAME("foo_wiim.dll");

FOOBAR2000_IMPLEMENT_CFG_VAR_DOWNGRADE;

namespace foo_wiim {
namespace {

static constexpr GUID guid_adv_branch = {0xbc9e2582, 0x5b7f, 0x4750, {0x84, 0x34, 0xe9, 0xba, 0x66, 0x68, 0x58, 0xf7}};
static constexpr GUID guid_adv_target = {0x90afd379, 0x4e2b, 0x46e7, {0xba, 0x27, 0xa8, 0x41, 0xfa, 0x7f, 0x15, 0xae}};
static constexpr GUID guid_adv_port = {0xd33a6c75, 0x8c60, 0x4919, {0x91, 0xda, 0x40, 0xa5, 0x13, 0xa9, 0x0a, 0x87}};

advconfig_branch_factory g_branch("WiiM", guid_adv_branch, advconfig_branch::guid_branch_playback, 0);
advconfig_string_factory g_target("Renderer: blank finds a WiiM automatically, or an IP address, or a description URL",
                                  "foo_wiim.target", guid_adv_target, guid_adv_branch, 0, "");
advconfig_integer_factory g_port("HTTP server port (0 = any free port)", "foo_wiim.port", guid_adv_port,
                                 guid_adv_branch, 1, 0, 0, 65535);

std::unique_ptr<wiim::Controller> g_controller;

class wiim_initquit : public initquit {
public:
    void on_init() override {
        g_controller = std::make_unique<wiim::Controller>([](const std::string& message) {
            // console is thread safe; the controller logs from its worker thread.
            FB2K_console_formatter() << "WiiM: " << message.c_str();
        });
    }
    void on_quit() override {
        if (g_controller) g_controller->shutdown();
        g_controller.reset();
    }
};

FB2K_SERVICE_FACTORY(wiim_initquit);

}  // namespace

wiim::Controller* controller() { return g_controller.get(); }

void apply_settings() {
    if (!g_controller) return;
    wiim::ControllerOptions options;
    options.target = wiim::trim(g_target.get().c_str());
    options.port = static_cast<uint16_t>(g_port.get());
    g_controller->configure(options);
}

}  // namespace foo_wiim
