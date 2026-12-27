# Changelog

All notable changes to foo_wiim are recorded here. The project follows
[Semantic Versioning](https://semver.org/), and the format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [1.0.0] - 2026-12-27

The first release. The plug-in was installed in foobar2000 2.26 on an Apple Silicon Mac and
tested with a WiiM Mini.

### Added

- **Play on WiiM** and **Add to WiiM queue** in the context menu of foobar2000, and Play/Pause,
  Next track, Stop and Reconnect in **Playback > WiiM**.
- `wiimd`, a helper written in Ruby and compiled with Spinel, which finds the WiiM with SSDP,
  serves the original files over HTTP with range support, and drives playback over UPnP
  AVTransport.
- Following the WiiM, so that pause, resume and Stop from the WiiM app or remote are honoured,
  and Stop on the device is told apart from the end of a track.
- Settings in **Preferences > Advanced > Playback > WiiM** for the renderer (blank, an IP address
  or a description URL) and the HTTP server port.
- The `wiimd` command line, with `discover`, `play`, `serve` and `version`.
- CI that tests `wiimd` on CRuby and as a Spinel binary on Linux and macOS, tests the plug-in's
  helper launcher, builds and signs the plug-in, and publishes a release for each version tag.

[1.0.0]: https://github.com/marianposaceanu/foo_wiim/releases/tag/v1.0.0
