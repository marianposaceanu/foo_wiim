<h1 align="center">foo_wiim</h1>

<p align="center">
  Play your foobar2000 library on a WiiM streamer from a Mac, bit-perfect.
</p>

<p align="center">
  <a href="https://github.com/marianposaceanu/foo_wiim/releases/latest">Download the latest release</a>
  &nbsp;&nbsp;
  <a href="CHANGELOG.md">Changelog</a>
</p>

<br>

Select tracks in foobar2000, choose **WiiM > Play on WiiM**, and the WiiM plays the original
files. FLAC arrives unchanged, up to the 24-bit/192 kHz the WiiM supports, and no audio is
re-encoded or passes through macOS.

```
  foobar2000  ──►  foo_wiim  ──►  wiimd  ──►  WiiM
                   C++ plug-in    Ruby helper, compiled with Spinel
                   menus and      finds the WiiM, serves the files
                   settings       and drives playback over UPnP
```

<br>

## Why

A WiiM has no AirPlay, and Spotify Connect can't play local files. A WiiM does speak UPnP/DLNA,
so you can give it the URL of a file and it fetches and plays the file itself. foo_wiim gives
foobar2000 that ability.

foobar2000 2.26 on macOS can also send its output to a WiiM, through **Preferences > Output >
Device**. That route sends a live stream of foobar2000's own playback, which was 16-bit in our
test, so a 24-bit file loses detail. foo_wiim sends the file as it is on disk.

<br>

## Status

<dl>
  <dt>In foobar2000</dt>
  <dd>Installed in foobar2000 2.26 on an Apple Silicon Mac and used with a WiiM Mini. Play,
  queue, next, pause and resume, Stop from the menu and from the device, reconnect and the
  settings all work. A file with spaces, accents and Cyrillic in its name played, and the
  bytes the WiiM received matched the file on disk.</dd>

  <dt>wiimd, the helper</dt>
  <dd>Its tests run in CI on CRuby and as a Spinel binary, on macOS and Linux. The macOS
  build was also played on the WiiM Mini with 24-bit/96 kHz FLAC files.</dd>

  <dt>The plug-in's helper launcher</dt>
  <dd>Runs in CI against wiimd and checks its output, restart after a crash, and
  shutdown.</dd>
</dl>

<br>

## Install

1. Download `foo_wiim-<version>.fb2k-component` from the
   [latest release](https://github.com/marianposaceanu/foo_wiim/releases/latest).
2. Quit foobar2000.
3. The `.fb2k-component` file is a zip. Unzip it, then move `mac/foo_wiim.component` into a new
   folder, `~/Library/foobar2000-v2/user-components/foo_wiim/`.
4. Start foobar2000. A **WiiM** entry appears in the **Playback** menu.

To update, quit foobar2000 and replace `foo_wiim.component` in that folder with the new one.
Builds of every change to `main` are also in the repository's **Actions** tab, as the
`foo_wiim-macos` artifact.

If foobar2000 doesn't load the plug-in, macOS may have quarantined the download. Run
`xattr -dr com.apple.quarantine ~/Library/foobar2000-v2/user-components/foo_wiim`, then start
foobar2000 again.

The first time you send a track, macOS may ask whether foobar2000 may find devices on your local
network, so it can find the WiiM. If the firewall is on, it may also ask whether foobar2000 may
accept incoming connections, so the WiiM can fetch the files. Allow both.

The plug-in runs on Intel and Apple Silicon Macs. The `wiimd` helper inside it is built for
Apple Silicon only for now.

<br>

## Use

<dl>
  <dt>Play tracks now</dt>
  <dd>Select them, right-click, and choose <b>WiiM > Play on WiiM</b>. The selection replaces
  whatever the WiiM was playing from foobar2000.</dd>

  <dt>Add tracks to the end of the queue</dt>
  <dd>Right-click and choose <b>WiiM > Add to WiiM queue</b>.</dd>

  <dt>Pause, resume, skip and stop</dt>
  <dd>Use the <b>Playback > WiiM</b> menu, or the WiiM app and remote.</dd>

  <dt>See what is happening</dt>
  <dd>Open <b>View > Console</b>. Every message from the plug-in starts with
  <code>WiiM:</code>.</dd>
</dl>

foobar2000 follows the WiiM, so pausing or resuming in the WiiM app works. Pressing Stop on the
WiiM ends the queue, and switching the WiiM to another source, e.g., Spotify or an input,
releases it. After a stop, start again with **Play on WiiM**, because **Play/Pause** doesn't
restart a queue that has ended.

<br>

## Settings

The settings are in **Preferences > Advanced > Playback > WiiM**.

<dl>
  <dt>Renderer</dt>
  <dd>Blank by default, which finds a WiiM by itself. Enter an IP address, e.g.,
  <code>192.168.1.50</code>, or a device description URL to choose one.</dd>

  <dt>HTTP server port</dt>
  <dd>The port the WiiM fetches files from. The default, 0, picks a free port. Set a fixed
  port if your firewall needs one.</dd>
</dl>

If you have more than one WiiM, a blank Renderer uses the first one that answers, which can
change from one session to the next. The console lists the WiiMs it found and the one it chose.
Set the IP to always use the same WiiM, and find the addresses with `wiimd discover` (see below)
or in the WiiM app.

<br>

## Limitations

- foobar2000's own playback isn't used, so its DSP, ReplayGain and volume don't apply. Use the
  WiiM app or remote for volume.
- Only plain local files work. Tracks in cue sheets, archives and SACD ISOs, and streams, are
  skipped, and the console says how many.
- The WiiM must be able to decode the format. FLAC, WAV, AIFF, ALAC/AAC (m4a) and MP3 work, and
  DSF and APE depend on the model.
- There is a short gap between tracks, because the next track starts after the WiiM reports that
  the previous one stopped.
- Album art isn't sent yet.

<br>

## wiimd on its own

`wiimd` also works from a terminal, without foobar2000:

```sh
wiimd discover                    # list the renderers on your network
wiimd play 192.168.1.50 *.flac    # play files on that WiiM (Ctrl-C stops)
wiimd play "" song.flac           # play on the first WiiM found
wiimd serve song.flac             # serve one file and print its URL
```

With no arguments, it reads commands on standard input, which is how the plug-in drives it. The
commands are described at the top of [`wiimd/lib/wiimd/protocol.rb`](wiimd/lib/wiimd/protocol.rb).

<br>

## How it works

1. **Finding the WiiM.** `wiimd` sends an SSDP search for UPnP media renderers, reads each
   device description, and keeps the first one made by WiiM (Linkplay), or the one at the IP
   you set.
2. **Serving files.** It starts a small HTTP server on the Mac's address on the WiiM's network.
   The server serves only the tracks you sent, each under a random URL, and it answers range
   requests, so seeking works.
3. **Playing.** It sends UPnP AVTransport commands, first `SetAVTransportURI` with the track's
   URL and metadata, then `Play`. Every second it reads the WiiM's state and position, so it can
   move to the next track, follow pause and resume, and tell Stop apart from the end of a track.

The plug-in starts `wiimd` the first time you use it and stops it when foobar2000 quits. If
foobar2000 crashes, `wiimd` sees its input close and exits as well.

<br>

## Development

```
component/   the foobar2000 plug-in (C++): menus, settings, starting wiimd
wiimd/       the helper (Ruby): lib/ holds the code, test/ the tests, bin/ the command
tools/       make_xcodeproj.rb generates the Xcode project from the SDK's sample,
             helper_check.cpp runs the plug-in's helper launcher without foobar2000
```

### wiimd

`wiimd` is plain Ruby, written in the subset that [Spinel](https://github.com/matz/spinel)
compiles. The same code runs on CRuby, so day-to-day work needs only Ruby:

```sh
ruby wiimd/test/all.rb             # the tests, on loopback against a fake renderer
ruby wiimd/bin/wiimd.rb discover   # try it against your network
```

To build the native binary, build Spinel from its
[release](https://github.com/matz/spinel/releases) with `make`, then run:

```sh
spinel wiimd/bin/wiimd.rb -o build/wiimd
```

The binary links only the system library, so it runs on any Apple Silicon Mac with the same or a
newer macOS than the one it was built on.

One part is specific to Spinel. Spinel's strings end at the first NUL byte, and audio files are
full of them, so file bytes never pass through a Ruby string. In the Spinel build, a short C
function embedded in [`wiimd/lib/wiimd/native.rb`](wiimd/lib/wiimd/native.rb) copies them from
the file to the socket. On CRuby, the file server uses `IO.copy_stream`.

### The plug-in

Building the plug-in needs Xcode and the foobar2000 SDK, and CI does the same steps:

1. Download the SDK version pinned in [`.github/workflows/ci.yml`](.github/workflows/ci.yml)
   from <https://www.foobar2000.org/SDK>, and extract it into `sdk/`.
2. Copy `component/` into `sdk/foobar2000/foo_wiim/`.
3. Build it with
   `xcodebuild -workspace sdk/foobar2000/foo_wiim/foo_wiim.xcworkspace -scheme foo_wiim -configuration Release build`.
4. Copy `build/wiimd` into `foo_wiim.component/Contents/MacOS/`, then sign both ad hoc with
   `codesign --force --sign -`, first the helper and then the bundle.

After an SDK update, run `tools/make_xcodeproj.rb sdk` and update `SDK_VERSION` and
`SDK_SHA256` in the workflow.

### CI

Pushes to `main` and pull requests run two jobs:

- **wiimd** on Linux runs the tests on CRuby and as a Spinel binary, then checks with curl that
  the Spinel build streams binary data and byte ranges exactly.
- **Component** on macOS runs the tests as a Spinel binary, checks that `wiimd` links only system
  libraries, runs the helper launcher against `wiimd`, builds the plug-in, and uploads the
  packaged `foo_wiim.fb2k-component` as an artifact.

### Versions and releases

foo_wiim follows [Semantic Versioning](https://semver.org/). The version is in `VERSION`, and
CI checks that the plug-in, `wiimd` and `CHANGELOG.md` agree with it. A change that breaks how
you install or use the plug-in, or the `wiimd` command line, raises the major version. A new
feature raises the minor version, and a fix raises the patch version.

To release a version, first update `VERSION`, the two version strings in
`component/main.cpp` and `wiimd/lib/wiimd/cli.rb`, and `CHANGELOG.md`, and merge the change.
Then tag the merge commit and push the tag:

```sh
git tag -a v1.0.1 -m "foo_wiim 1.0.1"
git push origin v1.0.1
```

CI builds the tag and publishes a GitHub release with the `.fb2k-component` file and the
version's notes from `CHANGELOG.md`.

### Commits

Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/), e.g.,
`feat(wiimd): …`, `fix(component): …`, `ci: …` and `docs: …`.

<br>

## Licenses

The foobar2000 SDK is © Peter Pawlowski and isn't stored in this repository. CI downloads it and
checks its SHA-256. The Xcode project and workspace come from the SDK's `foo_sample`, so the SDK
license applies to them, and a copy is in [`component/sdk-license.txt`](component/sdk-license.txt).
Spinel is MIT-licensed and is used only to build `wiimd`.
