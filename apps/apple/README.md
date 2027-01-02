# Multiplex for Apple platforms

Native Swift 6 clients for iPhone, iPad (iOS/iPadOS 26) and Apple TV (tvOS 26). Native system
chrome (Liquid Glass tab bar, sidebar, sheets, the tvOS sidebar and focus engine) wraps the
shared Multiplex primitives, styled only from the compiled Multiplex tokens. Every Plex call is
client-direct: `plex.tv` PIN sign-in (on Plex's own page on iPhone and iPad, with a code on Apple
TV), verified Plex Media Server endpoints, `together.plex.tv` rooms and SyncPlay 1.6.4.

## Module graph (`Package.swift`)

| Target                  | Depends on       | Role                                                                                                                                                                                                                                                                                                                                                                                                                               |
| ----------------------- | ---------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `MultiplexDesignTokens` | none             | `MultiplexTokens.swift` is a symlink to `packages/tokens/generated/MultiplexTokens.swift`. Never copied or edited.                                                                                                                                                                                                                                                                                                                 |
| `MultiplexCore`         | Foundation only  | Plex PIN auth, HTTPS-first machine-ID-verified discovery, all 5 media kinds (Movies, TV, Live TV DVR/EPG/tuners, Music queue, Photos), playback planner (Direct Play vs HLS with `waitForSegments=1`), Watch Together rooms, SyncPlay 1.6.4 frames + `URLSessionWebSocketTask` session, monotonic arbiter with drift soft-nudge (40..400 ms) / hard-seek (>400 ms), capability leader election. Runs and tests on Linux and macOS. |
| `MultiplexDesign`       | core, tokens     | Theme resolution per tier, the single Liquid Glass gate (`multiplexGlass`, backed by the generated `Glass.isAvailable(on:)`, withdrawn over HDR video and under Reduce Transparency, floating chrome only), solid content buttons (`multiplexButton`), Lift focus/hover, and the shared primitives `MultiplexTile`, `MultiplexShelf`, `MultiplexSheetRow`, `MultiplexRoom`.                                                        |
| `MultiplexMedia`        | core             | `PlaybackController` with `AVPlayerPlaybackEngine` (AVPlayer, HLS, Live TV, AirPlay, background audio, Now Playing) and opt-in `MPVPlaybackEngine` (libmpv: Metal, VideoToolbox, libass).                                                                                                                                                                                                                                          |
| `MultiplexFeatures`     | all of the above | `AppModel`, `AppRouter`, `PlayerModel`, `RoomModel` and the screens. iPhone and iPad follow v1 Web at phone width; `TV/` is Apple TV only and follows [`spec/design/tv.md`](../../spec/design/tv.md).                                                                                                                                                                                                                              |
| `MultiplexApp`          | features         | iPhone/iPad `@main`: Home, Library, You (a drawer, never a page) and Search in a sidebar-adaptable tab view, plus the app delegate that turns iPhones to landscape for the player.                                                                                                                                                                                                                                                 |
| `MultiplexTV`           | features         | Apple TV `@main` around `TVShell`: the system sidebar, with every page on the shared 10-foot frame.                                                                                                                                                                                                                                                                                                                                |
| `MultiplexCoreTests`    | core             | Swift Testing. Loads `spec/conformance/syncplay.vectors.json` directly and asserts every SyncPlay and leader-election vector, plus auth, discovery, playback planning, frames and the SyncPlay session against fakes.                                                                                                                                                                                                              |

The tokens module is not named `MultiplexTokens` because the generated file declares a
`MultiplexTokens` enum (a same-named module would shadow it) and a `Glass` enum that collides
with SwiftUI's `Glass`. Call sites write `MultiplexDesignTokens.Glass.isAvailable(on:)`.

UI targets compile only for iOS/tvOS (`#if os(iOS) || os(tvOS)`), so `swift build` and
`swift test` work on Linux and on a macOS host.

## Icons

The iPhone and iPad icon, the layered Apple TV icon, its top shelf images and `MultiplexMark.swift`
are drawn from `apps/android/icons/mark.svg` and `wordmark.svg` in token colors. To change the logo,
replace `mark.svg` and run `bun apps/android/icons/make.ts` from the repository root. It needs
`rsvg-convert`.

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
xcodebuild -project MultiplexApp.xcodeproj -scheme MultiplextvOS \
  -destination 'platform=tvOS Simulator,name=Apple TV 4K (3rd generation)' build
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

## What stays on the device

`PageKeeper` keeps the servers' answers that pages are made of in `Caches/Multiplex/Pages`, for each profile and server
apart and up to 40 MB, and a cold start draws from them before anybody answers. `PictureStore` keeps up to 150 MB of
pictures beside them. What was not used for the longest time goes first, and signing out removes both. No token is
written to either: the last account with its servers' tokens is in the Keychain. The last five searches of each
profile are in the app's settings, and go with the sign-in too. The system's own web cache is off,
because it stores addresses with their tokens.

Downloads are in Application Support on iPhone and iPad. On Apple TV everything beyond 500 kB of settings has to be the
system's to clear, so they are in Caches there, and a record in the settings names those the system took.

## Known gaps

- EPG grid filters (`beginsAt<`, `endsAt>`) follow Plex's filter syntax but are only exercised
  against the emulator, which ignores them.
- HDR detection inspects file-backed assets; HLS transcodes from PMS are treated as SDR.
- Geist is not bundled; the token font stack falls back to the system face.
