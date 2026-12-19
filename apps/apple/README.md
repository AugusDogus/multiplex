# Multiplex for Apple platforms

Native Swift 6 clients for iPhone, iPad (iOS/iPadOS 26) and Apple TV (tvOS 26). Native system
chrome (Liquid Glass tab bar, sidebar, sheets, tvOS top tab bar and focus engine) wraps the
shared Multiplex primitives, styled only from the compiled Multiplex tokens. Every Plex call is
client-direct: `plex.tv` PIN sign-in, verified Plex Media Server endpoints, `together.plex.tv`
rooms and SyncPlay 1.6.4.

## Module graph (`Package.swift`)

| Target                  | Depends on       | Role                                                                                                                                                                                                                                                                                                                                                                                                                                                                        |
| ----------------------- | ---------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `MultiplexDesignTokens` | none             | `MultiplexTokens.swift` is a symlink to `packages/tokens/generated/MultiplexTokens.swift`. Never copied or edited.                                                                                                                                                                                                                                                                                                                                                          |
| `MultiplexCore`         | Foundation only  | Plex PIN auth, HTTPS-first machine-ID-verified discovery, all 5 media kinds (Movies, TV, Live TV DVR/EPG/tuners, Music queue, Photos), playback planner (Direct Play vs HLS with `waitForSegments=1`), Watch Together rooms, SyncPlay 1.6.4 frames + `URLSessionWebSocketTask` session, monotonic arbiter with drift soft-nudge (40..400 ms) / hard-seek (>400 ms), capability leader election, bounded deduplicated chat and reactions. Runs and tests on Linux and macOS. |
| `MultiplexDesign`       | tokens           | Theme resolution per tier, the single Liquid Glass gate (`multiplexGlass`, backed by the generated `Glass.isAvailable(on:)`, withdrawn over HDR video and under Reduce Transparency), Lift focus/hover, and the shared primitives `MultiplexTile`, `MultiplexShelf`, `MultiplexHero`, `MultiplexSheet`, `MultiplexTransport`, `MultiplexRoom`.                                                                                                                              |
| `MultiplexMedia`        | core             | `PlaybackController` with `AVPlayerPlaybackEngine` (AVPlayer, HLS, Live TV, AirPlay, SharePlay via `AVPlaybackCoordinator`, background audio, Now Playing) and opt-in `MPVPlaybackEngine` (libmpv: Metal, VideoToolbox, libass).                                                                                                                                                                                                                                            |
| `MultiplexFeatures`     | all of the above | `AppModel`, `PlayerModel`, `RoomModel` and the screens both shells share.                                                                                                                                                                                                                                                                                                                                                                                                   |
| `MultiplexApp`          | features         | iPhone/iPad `@main`: sidebar-adaptable tab view, tab bar minimises on scroll, music mini-player on glass, full-screen player.                                                                                                                                                                                                                                                                                                                                               |
| `MultiplexTV`           | features         | Apple TV `@main`: top tab bar, `.card` focus lift/parallax, tier 2 overscan insets.                                                                                                                                                                                                                                                                                                                                                                                         |
| `MultiplexCoreTests`    | core             | Swift Testing. Loads `spec/conformance/syncplay.vectors.json` directly and asserts every SyncPlay, leader-election and social vector, plus auth, discovery, playback planning, frames and the SyncPlay session against fakes.                                                                                                                                                                                                                                               |

The tokens module is not named `MultiplexTokens` because the generated file declares a
`MultiplexTokens` enum (a same-named module would shadow it) and a `Glass` enum that collides
with SwiftUI's `Glass`. Call sites write `MultiplexDesignTokens.Glass.isAvailable(on:)`.

UI targets compile only for iOS/tvOS (`#if os(iOS) || os(tvOS)`), so `swift build` and
`swift test` work on Linux and on a macOS host.

## Core tests (Linux or macOS)

```sh
cd apps/apple
swift test
```

Needs a Swift 6.2 toolchain. On Linux, `URLSession` comes from `FoundationNetworking`.

## iOS / iPadOS on Linux with xtool

[xtool](https://xtool.sh) cross-builds and signs iOS apps from SwiftPM on Linux. It does not
support tvOS.

```sh
xtool setup            # once: installs the Darwin SDK from your Xcode.xip
cd apps/apple
xtool dev              # build, sign and install MultiplexApp to a connected device
```

`xtool.yml` names the `MultiplexApp` product and merges `Resources/Info.plist` (background
audio, local network usage, `NSAllowsLocalNetworking` for the emulator).

## macOS / Xcode 26 Simulator Build (`iOS 26.0`)

`apps/apple` includes both a self-contained `MultiplexApp.xcodeproj` (shared scheme `MultiplexiOS`,
bundle ID `gg.multiplex.ios`) and an XcodeGen spec (`project.yml`) wrapping `MultiplexFeatures`:

```sh
cd apps/apple
swift test                                                                                   # core on the host
xcodebuild -project MultiplexApp.xcodeproj -scheme MultiplexiOS \
  -destination 'platform=iOS Simulator,name=iPhone 17 Pro' build
```

If you regenerate the project with [XcodeGen](https://github.com/yonaskolb/XcodeGen):

```sh
cd apps/apple
xcodegen generate
```

For SwiftPM target builds across iOS and tvOS:

```sh
cd apps/apple
xcodebuild -scheme Multiplex-Package -destination 'platform=iOS Simulator,name=iPhone 17 Pro' test
xcodebuild -scheme MultiplexApp -destination 'generic/platform=iOS Simulator' build
xcodebuild -scheme MultiplexTV -destination 'generic/platform=tvOS Simulator' build
```

## Debug Launch-Env Bootstrap (`#if DEBUG`)

For automated simulator testing in Debug builds only, set `MPX_DEBUG_TOKEN` in the process
environment (for example via `SIMCTL_CHILD_MPX_DEBUG_TOKEN=...`). The token is kept in memory only,
never written to Keychain or logged, and compiled out of Release builds.

## Pointing at the local emulator

Run `bun run emulate` from the repo root, then launch with
`MULTIPLEX_EMULATOR_ORIGIN=http://<mac-ip>:<port>` in the scheme's environment. Emulator mode
is the only case where plain-HTTP LAN servers are accepted; live Plex is HTTPS-only.

## Opt-in libmpv backend

```sh
MULTIPLEX_MPV=1 swift build        # or set it in Xcode's environment before resolving packages
```

This adds [MPVKit](https://github.com/mpvkit/MPVKit) and compiles `MPVPlaybackEngine`
(`#if canImport(Libmpv)`), which then becomes the preferred backend and switches the planner to
the mpv decoder profile (MKV, HEVC, TrueHD, ASS and more play directly instead of transcoding).
Without it, AVPlayer plays Apple-native files directly and everything else through PMS HLS.

## Known gaps

- Nothing here has been compiled yet: this Linux box has no `swiftc` or `xtool`.
- EPG grid filters (`beginsAt<`, `endsAt>`) follow Plex's filter syntax but are only exercised
  against the emulator, which ignores them.
- HDR detection inspects file-backed assets; HLS transcodes from PMS are treated as SDR.
- Geist is not bundled; the token font stack falls back to the system face.
