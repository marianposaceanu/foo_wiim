# foo_wiim

Play your foobar2000 library on a WiiM streamer from a Mac, bit-perfect.

Select tracks in foobar2000, choose **WiiM > Play on WiiM**, and the WiiM plays the original
files: FLAC arrives unchanged, up to the 24-bit/192 kHz the WiiM supports. Nothing is
re-encoded and no audio passes through macOS.

```
 foobar2000 ──► foo_wiim (C++ plug-in) ──► wiimd (Ruby, compiled with Spinel) ──► WiiM
               menus and settings          finds the WiiM, serves the files,
                                           and drives playback over UPnP
```

## Why

A WiiM has no AirPlay, and Spotify Connect can't play local files. What a WiiM does speak is
UPnP/DLNA: tell it the URL of a file and it fetches and plays it. foo_wiim gives foobar2000 that
ability.

## Status

| What | Tested how |
| --- | --- |
| wiimd: discovery, streaming, play, pause, next, queue, Stop on the device | On a real WiiM Mini, with 24-bit/96 kHz FLAC files |
| wiimd built with Spinel | Its tests run in CI as a Spinel binary on macOS and Linux. The macOS build was also played on the WiiM Mini |
| The plug-in's helper launcher | Runs in CI against wiimd: output, restart after a crash, shutdown. Played a file with spaces, accents and Cyrillic in its name on the WiiM Mini |
| The foobar2000 plug-in | Builds in CI against the official SDK. **Not yet loaded in foobar2000** |

## Install

1. Open the latest successful run in the repository's **Actions** tab. Download the
   `foo_wiim-macos` artifact, then unzip it to get `foo_wiim.fb2k-component`.
2. In foobar2000, open **Preferences > Components**, then install that file.
3. If foobar2000 won't load it, the download may be quarantined. Run
   `xattr -dr com.apple.quarantine foo_wiim.fb2k-component`, then install it again.

The first time you send a track, macOS may ask two questions. Allow both:

- Whether foobar2000 may **find devices on your local network**. This lets it find the WiiM.
- Whether it may **accept incoming connections**, if the firewall is on. This lets the WiiM
  fetch the files.

The plug-in itself runs on Intel and Apple Silicon Macs. The `wiimd` helper inside it is built
for Apple Silicon only for now.

## Use

| To | Do this |
| --- | --- |
| Play tracks now | Select them, right-click, then choose **WiiM > Play on WiiM** |
| Add tracks to the end of the queue | **WiiM > Add to WiiM queue** |
| Pause, resume, skip, stop | **Playback > WiiM** menu, or the WiiM app and remote |
| See what is happening | **View > Console**. Every message starts with `WiiM:` |

foobar2000 follows the WiiM: pausing or resuming in the WiiM app works. Pressing Stop on the
WiiM ends the queue, and switching the WiiM to another source (Spotify, an input) releases it.

## Settings

The settings are in **Preferences > Advanced > Playback > WiiM**:

| Setting | Default | What it does |
| --- | --- | --- |
| Renderer | blank | Blank finds a WiiM by itself. Enter an IP address (such as `192.168.1.50`) or a description URL to choose one |
| HTTP server port | 0 | The port the WiiM fetches files from. 0 picks a free port. Set a fixed port if your firewall needs one |

**If you have more than one WiiM**, blank picks the first one that answers. The console lists
the WiiMs it found and which one it chose. Set the IP to always use the same one. To find the
addresses, run `wiimd discover` (see below) or look in the WiiM app.

## Limitations

- foobar2000's own playback isn't used, so its DSP, ReplayGain and volume don't apply. Use the
  WiiM app or remote for volume.
- Only plain local files work. Tracks in cue sheets, archives and SACD ISOs, and streams, are
  skipped, and the console says so.
- The WiiM must be able to decode the format. FLAC, WAV, AIFF, ALAC/AAC (m4a) and MP3 work. DSF
  and APE depend on the model.
- There is a short gap between tracks, because the next track starts after the WiiM reports the
  previous one stopped.
- Album art isn't sent yet.

## wiimd on its own

`wiimd` also works from a terminal, without foobar2000:

```sh
wiimd discover                          # list the renderers on your network
wiimd play 192.168.1.50 *.flac          # play files on that WiiM (Ctrl-C stops)
wiimd play "" song.flac                 # play on the first WiiM found
wiimd serve song.flac                   # serve one file and print its URL
```

With no arguments it reads commands on standard input, which is how the plug-in drives it. The
commands are described at the top of [`wiimd/lib/wiimd/protocol.rb`](wiimd/lib/wiimd/protocol.rb).

## How it works

1. **Finding the WiiM:** `wiimd` sends an SSDP search for UPnP media renderers, reads each
   device description, and keeps the first one made by WiiM (Linkplay), or the one at the IP you
   set.
2. **Serving files:** it starts a small HTTP server on the Mac's address on the WiiM's network.
   It serves only the tracks you sent, each under a random URL, and answers range requests, so
   seeking works.
3. **Playing:** it sends UPnP AVTransport commands: `SetAVTransportURI` with the track's URL and
   metadata, then `Play`. Every second it reads the WiiM's state and position, to move to the
   next track, follow pause and resume, and tell Stop apart from the end of a track.

The plug-in starts `wiimd` the first time you use it and stops it when foobar2000 quits. If
foobar2000 crashes, `wiimd` sees its input close and exits as well.

## Development

```
component/   the foobar2000 plug-in (C++): menus, settings, starting wiimd
wiimd/       the helper (Ruby): lib/ holds the code, test/ the tests, bin/ the command
tools/       make_xcodeproj.py generates the Xcode project from the SDK's sample;
             helper_check.cpp runs the plug-in's helper launcher without foobar2000
```

### wiimd

`wiimd` is plain Ruby in the subset that [Spinel](https://github.com/matz/spinel) compiles.
The same code runs on CRuby, so day-to-day work needs only Ruby:

```sh
ruby wiimd/test/all.rb           # the tests, on loopback against a fake renderer
ruby wiimd/bin/wiimd.rb discover # try it against your network
```

To build the native binary, build Spinel from its
[release](https://github.com/matz/spinel/releases) (`make`), then run:

```sh
spinel wiimd/bin/wiimd.rb -o build/wiimd
```

The binary is self-contained: it links only the system library, so it runs on any Apple Silicon
Mac with the same or a newer macOS than the one it was built on.

One part is Spinel-specific. Spinel's strings end at the first NUL byte, and audio files are
full of them, so file bytes never pass through a Ruby string. In the Spinel build, a short C
function embedded in [`wiimd/lib/wiimd/native.rb`](wiimd/lib/wiimd/native.rb) copies them from
the file to the socket. On CRuby, the file server uses `IO.copy_stream`.

### The plug-in

It needs Xcode and the foobar2000 SDK. CI does the same steps:

1. Download the SDK version pinned in [`.github/workflows/ci.yml`](.github/workflows/ci.yml)
   from <https://www.foobar2000.org/SDK>, and extract it into `sdk/`.
2. Copy `component/` into `sdk/foobar2000/foo_wiim/`.
3. Build it with
   `xcodebuild -workspace sdk/foobar2000/foo_wiim/foo_wiim.xcworkspace -scheme foo_wiim -configuration Release build`.
4. Copy `build/wiimd` into `foo_wiim.component/Contents/MacOS/`, then sign both ad hoc:
   `codesign --force --sign -`, first the helper, then the bundle.

After an SDK update, run `tools/make_xcodeproj.py sdk` and update `SDK_VERSION` and
`SDK_SHA256` in the workflow.

### CI

CI has two jobs:

- **wiimd (Linux):** the tests on CRuby and as a Spinel binary, then a curl check that the
  Spinel build streams binary data and byte ranges exactly.
- **Component (macOS):** the tests as a Spinel binary, a check that `wiimd` links only system
  libraries, the helper launcher against `wiimd`, the plug-in build, and the packaged
  `foo_wiim.fb2k-component` as an artifact.

Pushes to `main` and pull requests run it.

### Commits

Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/):
`feat(wiimd): …`, `fix(component): …`, `ci: …`, `docs: …`.

## Licenses

The foobar2000 SDK is © Peter Pawlowski and isn't stored in this repository. CI downloads it and
checks its SHA-256. The Xcode project and workspace come from the SDK's `foo_sample`, so the SDK
license applies to them. A copy is in [`component/sdk-license.txt`](component/sdk-license.txt).
Spinel is MIT-licensed and is used only to build `wiimd`.
