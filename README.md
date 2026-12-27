# foo_wiim

A foobar2000 component for macOS that plays tracks on a WiiM streamer, such as the WiiM Ultra,
at full quality.

foobar2000 can't play directly to a WiiM: the WiiM has no AirPlay, and Spotify Connect can't play
local files. This component uses UPnP/DLNA instead. foobar2000 serves the original files over
HTTP on your local network and tells the WiiM to play them. The WiiM decodes the files itself, so
a FLAC file arrives unchanged, at up to the 24-bit/192 kHz the WiiM supports.

## Status

Version 0.1.0. CI shows that the component builds against the foobar2000 SDK, and the network
code passes tests against a simulated renderer. It hasn't yet been loaded in foobar2000 or tried
with a real WiiM.

## Use

1. Download the `foo_wiim-macos` artifact of a CI run and unzip it to get
   `foo_wiim.fb2k-component`. Install that file from **Preferences > Components** in foobar2000.
   A downloaded build may be quarantined. If foobar2000 won't load it, run
   `xattr -dr com.apple.quarantine foo_wiim.fb2k-component` before you install it.
2. Select tracks, right-click, then choose **WiiM > Play on WiiM** or **WiiM > Add to WiiM queue**.
3. Use **Playback > WiiM** for Play/Pause, Next track, Stop and Reconnect.

Messages appear in the foobar2000 console (**View > Console**). The first time, macOS may ask
whether foobar2000 may find devices on your local network, and whether it may accept incoming
connections if the firewall is on. Allow both: the first finds the WiiM, and the second lets the
WiiM fetch the files.

Pause, resume and Stop on the WiiM app or remote also work. foobar2000 follows the WiiM's state,
and Stop ends the queue.

## Settings

The settings are in **Preferences > Advanced > Playback > WiiM**:

| Setting | Default | Notes |
| --- | --- | --- |
| Renderer | blank | Blank finds a WiiM by itself. You can also enter its IP address, or the full URL of its UPnP description |
| HTTP server port | 0 | 0 picks any free port. Set a fixed port if a firewall needs one |

## Limitations

- foobar2000's own player isn't used. Its DSP, ReplayGain and volume don't apply. Use the WiiM
  app for volume.
- Only plain local files work. The component skips tracks from cue sheets, archives and SACD ISOs,
  and streams, and says so in the console.
- The WiiM must be able to decode the format. FLAC, WAV, AIFF, ALAC/AAC (m4a) and MP3 work on a
  WiiM. DSF and APE depend on the model.
- foobar2000 moves to the next track after the WiiM stops, so there is a short gap between tracks.
- foobar2000 tells Stop apart from the end of a track by how long the track played. A long
  seek forward in the WiiM app can therefore read as Stop.
- Album art isn't sent yet.

## How it works

- **Discovery:** an SSDP search finds UPnP MediaRenderers. The component picks the first one made
  by WiiM or Linkplay, or the one at the IP you set.
- **Streaming:** a small HTTP server binds to the Mac's address on the WiiM's network. It serves
  only the queued files, each under a random URL, and supports range requests so seeking works.
- **Control:** UPnP AVTransport SOAP calls (`SetAVTransportURI`, `Play`, `Pause`, `Stop`). Every
  second it reads `GetTransportInfo` to tell when a track ends. If the WiiM switches to another
  source, foobar2000 stops sending it tracks.
- All network work runs on one worker thread, so menus never wait on the network.

## Code layout

| Path | Contents |
| --- | --- |
| `core/` | Portable C++17 code with no foobar2000 dependency: HTTP client and file server, UPnP and SSDP, and the queue controller |
| `component/` | The foobar2000 part (menus, settings, startup and shutdown) and the Xcode project |
| `tests/core_tests.cpp` | Unit tests, plus loopback tests against a fake renderer |
| `tools/wiimctl.cpp` | Command-line tool to try the core without foobar2000 |
| `tools/make_xcodeproj.py` | Generates the Xcode project from the SDK's sample project |

## Build

Core and tests (macOS or Linux):

```sh
cmake -S . -B build && cmake --build build && ctest --test-dir build
build/wiimctl discover                       # list renderers on the network
build/wiimctl play "" ~/Music/song.flac      # play on the first WiiM found
```

Component (macOS, needs Xcode). CI does the same:

1. Download the SDK version that `.github/workflows/ci.yml` pins from
   <https://www.foobar2000.org/SDK>, and extract it into `sdk/`.
2. Copy `component/` into `sdk/foobar2000/foo_wiim/`, and `core/` into
   `sdk/foobar2000/foo_wiim/core/`.
3. Run `xcodebuild -workspace sdk/foobar2000/foo_wiim/foo_wiim.xcworkspace -scheme foo_wiim -configuration Release build`.

After an SDK update, run `tools/make_xcodeproj.py sdk` to regenerate the project, then update
`SDK_VERSION` and `SDK_SHA256` in the workflow.

## SDK license

The foobar2000 SDK is © Peter Pawlowski and isn't stored in this repository. CI downloads it and
checks its SHA-256. The Xcode project and workspace come from the SDK's `foo_sample`, and the
SDK's license applies to them. A copy is in `component/sdk-license.txt`.
