# Multiplex for Android

Native Tier 1 Android client: Kotlin, Jetpack Compose Material 3 Expressive, `chrisbanes/haze` glass chrome, Media3 ExoPlayer and Coil 3. It talks to Plex directly (no Multiplex backend): `plex.tv` PIN auth, machine-ID-verified PMS discovery, `together.plex.tv` rooms and SyncPlay 1.6.4 over `syncplay.plex.tv`.

One APK serves phones, tablets and televisions. On a television (`UiModeManager` reports `UI_MODE_TYPE_TELEVISION`) `MainActivity` shows `ui/tv/TvApp.kt` instead of the phone shell, over the same `AppViewModel`, clients, playback engine, rooms and downloads.

## Modules

| Module  | Kind                | Contents                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| ------- | ------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `:core` | Pure JVM Kotlin     | `net` (typed `PlexResult`/`PlexError`, OkHttp boundary), `auth` (PIN, on Plex's own sign-in page or at `plex.tv/link`), `discovery` (HTTPS-first ranking, no silent downgrade, `/identity` machine-ID check), `media` (Movies, TV, Live TV DVR/channels/EPG grid, Music queue, Photos, home and section hubs, server-driven library types, filters, sorts and categories, collections, playlists, next-episode choice, Get Info, search across servers, Continue Watching removal), `playback` (Direct vs HLS with `waitForSegments=1`, quality caps through the universal transcoder, sidecar subtitles), `account` (Plex Home profiles and PIN switch, friends from `/api/users` XML merged with community `allFriendsV2`, Home Guest excluded), `discover` (Discover Watchlist), `together` (room CRUD and the lobby roster), `syncplay` (arbiter, drift nudge/seek, leader election, frames, WebSocket session). |
| `:app`  | Android application | Material 3 Expressive shell (`ui/Shell.kt`: a floating bar over Haze on phones, `WideNavigationRail` on wide windows, one `Navigator` for both), shared primitives (`MultiplexTile`, `MultiplexShelf`, `MultiplexSheet`, `MultiplexScrubber`, `MultiplexMiniPlayer`, `Skeleton`), Media3 `PlaybackService` + `MediaController`, SurfaceView video with on-screen subtitles, offline downloads, room deep links.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                      |

`:core` has no Android dependency, so its tests run on any JVM in seconds.

## Icons

The launcher icon, its themed layer, the television banner and the logo inside the app are drawn from `icons/mark.svg` and `icons/wordmark.svg` in token colors. To change the logo, replace `mark.svg` and run `bun apps/android/icons/make.ts` from the repository root.

## Design tokens

`app/build.gradle.kts` registers `syncMultiplexTokens`, which copies `packages/tokens/generated/MultiplexTokens.kt` (package `gg.multiplex.tokens`) into `app/build/generated/kotlin/syncMultiplexTokens/` and adds it as a generated Kotlin source directory. Nothing is hand-copied: colors, radii, focus lift, motion, typography (vh-based), and primitive sizes all come from that file. Spacing is derived from the tier's `posterGapPx` token. Regenerate tokens with `bun run tokens:build` from the repo root.

`glassAvailable()` in `ui/theme/MultiplexTheme.kt` mirrors the generated Swift `Glass.isAvailable(on:)` gate: Haze blur is applied to chrome only when the tier has `blur && alphaLayers`.

## Television

`ui/tv/` follows [`spec/design/tv.md`](../../spec/design/tv.md) on `androidx.tv` Material at the Tier 2 tokens. `Tv` in `TvTheme.kt` turns `primitive.Frame` pixels (a 1920x1080 page) into dp for any panel, so nothing there is a literal size.

**Focus is data.** Every page, panel and overlay lists its `FocusRow`s, and `FocusMemory` alone decides where a press, a refresh or coming back leads. `TvFocus` carries that out on Compose focus, and `TvFocusScope` keeps exactly one element focused in whichever layer is `active`. To add something focusable:

1. Put its key in the page's rows.
2. Give it `Modifier.focusSpot(row, item)`, or use `TvCard`, `TvButton`, `TvPressable` or `TvRowItem`, which do.
3. While it loads, list a skeleton row instead. A scope whose rows are all empty has nothing to focus.

Only one layer may be active at a time: `TvShell` picks it (photos, panel, player, music, menu, page), and what is open but covered must be told it is not.

| Remote           | What it does                                                                                     |
| ---------------- | ------------------------------------------------------------------------------------------------ |
| Left at the edge | Opens the menu. Right or Back closes it.                                                         |
| Back             | Closes the panel, then the page, then goes to the top, then opens the menu, then leaves the app. |
| Long press, Menu | Options for the focused title, room or library.                                                  |
| Play             | Plays the focused title.                                                                         |
| Media keys       | Drive the player, through the room when there is one.                                            |

`TvFocusTest` drives real Compose trees with remote keys on the JVM (Robolectric), `FocusMemoryTest` covers the decisions, and `TvPagesTest` holds menus, tabs, shelves, actions and settings to `tvNavigation` in the parity contract.

An Android TV system image is needed to run it: `sdkmanager "system-images;android-36;android-tv;x86_64"`.

## Toolchain

- Gradle 9.9.2 (wrapper), AGP 9.5.3 with built-in Kotlin, Kotlin 2.4.21, JDK 17 runtime (`:core` targets JVM 17).
- `compileSdk` 37.1, `targetSdk` 37, `minSdk` 26. Current Compose 1.13, Coil 3.7 and Haze 2.3 AARs require compileSdk 37.1. Install it with `sdkmanager "platforms;android-37.1"`.
- Strong Skipping Mode is always on with the Kotlin 2.4 Compose compiler. The old opt-in flag is a deprecation error there, so it is not declared.
- Predictive back is enabled (`android:enableOnBackInvokedCallback`). Sheets use the Material predictive-back behavior, and the player shrinks with `PredictiveBackHandler` progress.

## Build and test

```sh
cd apps/android
./gradlew :core:test :app:testDebugUnitTest :app:assembleDebug
```

- `:core:test` loads `spec/conformance/syncplay.vectors.json` (path passed by Gradle as the `multiplex.vectors` system property) and requires every SyncPlay and leader-election vector to pass. It also covers PIN status, HTTPS-only ranking, machine-ID mismatch rejection (MockWebServer), the playback planner and EPG layout.
- `:app:testDebugUnitTest` covers how the player applies SyncPlay steps, the glass tier gate, token aspect mapping and formatting, room deep links, track label disambiguation, the navigation bar's places and selector geometry, the top bar that goes up with the page, signing in and out, Home's row order, item menus, the library switcher and pins, paged listings, player settings, lobby copy, watched-state updates across screens, and the download manager (MockWebServer).
- The APK lands in `app/build/outputs/apk/debug/multiplex-debug.apk`.

## A fast build for your own phone

A debug build is slow: Compose runs unoptimized in it, and Android compiles none of it ahead of time. To see how the app really scrolls, install the release build, signed with this computer's debug key. It goes over a debug build and keeps its sign-in, settings and downloads, and a later debug build goes over it the same way. `adb devices` lists the serial.

```sh
./gradlew :app:assembleRelease -Pmultiplex.debugKey
adb -s <serial> install -r app/build/outputs/apk/release/multiplex-release.apk
adb -s <serial> shell cmd package compile -m speed -f gg.multiplex.android
```

The last line compiles what the app starts and scrolls with. Without it Android does that only on some night when the phone charges, and the app stutters until then. Without the property the release build stays unsigned. `app/src/main/baseline-prof.txt` lists the app's own code for Android to compile ahead of time; without it only the libraries' is.

## Run on the Android Emulator

```sh
# Live plex.tv
./gradlew :app:installDebug

# Against the local emulator (`bun run emulate` from the repo root). 10.0.2.2 is the host loopback.
./gradlew :app:installDebug -Pmultiplex.emulatorOrigin=http://10.0.2.2:32401
```

Plain HTTP to a media server is allowed only when an emulator origin is configured and the server does not set `httpsRequired`. Against live Plex, only HTTPS candidates are tried. Debug builds ship `app/src/debug/res/xml/network_security_config.xml`, which permits cleartext only to `10.0.2.2` and `127.0.0.1`, as does a release build made with an emulator origin; other release builds allow no cleartext at all. Saved tokens are scoped per environment (`live` or the canonical emulator origin), so switching to the emulator never sends a live Plex token. Phones and tablets sign in on Plex's own page, over the app; televisions, and any device against the emulator, show a code for `plex.tv/link`. Debug builds can skip the PIN flow with a token you already have (never commit it; the extra is dropped after use and never logged, and release builds compile this path out):

```sh
adb shell am start -n gg.multiplex.android/.MainActivity --es mpx_debug_token "$PLEX_TOKEN"
```

After that, check Home (Watch Together, Continue Watching, then the server's rows), Library (the switcher and its five tabs), Search across servers, and You, which opens the account drawer over whatever is showing, with Settings behind it. Then an item page and its menu, Live TV tuning, Music background playback (notification controls and mini-player), and Watch Together (create a room from an item's menu, start it from its lobby, reopen it from its card on Home). Room links open the app directly:

```sh
adb shell am start -a android.intent.action.VIEW -d "multiplex://room/<id>"
adb shell am start -a android.intent.action.VIEW -d "https://multiplex.gg/r/<id>"
adb shell am start -a android.intent.action.VIEW -d "https://multiplex.gg/item/<ratingKey>?server=<machineIdentifier>"
```

The `https` App Link only opens without a chooser once `multiplex.gg/.well-known/assetlinks.json` lists this app's signing certificate.

## Playback

- **ExoPlayer (default):** `PlaybackService` owns one ExoPlayer and its `MediaSession`, so Music continues in the background. The UI drives it through a `MediaController`. HLS items are tagged `application/x-mpegURL` so `?waitForSegments=1` URLs still use the HLS source. Video renders through Media3 Compose `PlayerSurface` with `SURFACE_TYPE_SURFACE_VIEW`.
- **FFmpeg audio:** the renderers factory uses `EXTENSION_RENDERER_MODE_PREFER`, so a locally built `media3-decoder-ffmpeg` module on the classpath is picked up automatically (TrueHD, DTS, and others). It is not published to Maven, so it is not bundled.
- **Subtitles:** Plex sidecar subtitle files (`Stream.key`: SRT, ASS/SSA, VTT, TTML) are side-loaded as `MediaItem.SubtitleConfiguration`s with authenticated same-origin URLs. The player renders text and bitmap cues from Media3. PMS burns selected image subtitles into transcoded video.
- **Quality:** `PlaybackQuality` (Original, 1080p 12 Mbps, 720p 4 Mbps, 480p 1.5 Mbps) caps the PMS universal transcoder. Picking a step, or Lower quality on a playback error, re-plans the current video at its position. What a video starts with is set under You, Settings, Playback (`PlaybackDefaults`): quality on the server's own network and away from it, audio and subtitle language, and when subtitles show. A pick in the player wins for that video.
- **Downloads** live under `filesDir/downloads/<profile>/<server>/`. They have a place of their own on the navigation bar, with what is under way on top. If connection fails at launch, choose **Open Offline Downloads** to play this profile's files across servers. Progress syncs when the app reconnects. Copies from older builds without ownership metadata stay hidden.
- **Fullscreen** hides system bars and holds phones in landscape. Tap for controls, double tap to skip 10 seconds, hold for 2x (never in a room), and swipe down or go back to keep it playing in the mini player. One settings menu has quality, speed, audio, subtitles and Auto Play, which is remembered. Leaving the app while a video plays moves it to picture-in-picture, and closing that window pauses it (only on this device in a room).
- **Direct play decisions:** these come from `MediaCodecList` (`AndroidDecoderSupport`). Anything else is transcoded by PMS over HLS, and so is a video that fails to play as it is: once per item, converting only what failed.
- **Posters:** Coil 3 loads them with hardware bitmaps over the shared OkHttp client, and keeps up to 512 MB of them on the device. Lists and grids make one more screen ready past their edge, pictures and all.

## What was here before

- **Start:** `LastVisits` holds the first rows of each profile's last Home, and `KeptAnswers` all of it. `AppViewModel.openKept` reads the first rows off the main thread, and the others once they are on screen, and `MainActivity` keeps Android's launch screen until it can be drawn with its pictures. After a second without it there is a skeleton. Live TV is loaded after Home, never for it.
- **New answers** go in where they move nothing that was seen (`ui/primitives/SettledRows.kt`): rows on screen keep their places, a late one goes in below them, and the server's order is taken on the next visit.

## When the server is away

`Servers` in the core knows how each server is reached right now, and every library request goes through it: a page keeps the server it was opened with, also when that has another address since. `ServerWatch` notices that one is gone. A request that fails or takes over five seconds has the server looked at once, and only when that fails too does the notice come (`ReachNotice`, `TvReachNotice`). It is tried again at most half a minute apart while the app is on screen, and a server that answers is never polled. On television, Up from the top of a page leads to the notice.

- **Before the server answers** the app shows its own frame (`WaitingShell`, `TvWaitingShell`) around a skeleton. What is opened in it goes over to the real one (`Navigator.takeOver`).
- **Long grids** are as long as the listing from the start (`Slots`), with empty tiles for what is not here, and `PagedItems.show` loads only the places on screen. So the handle at the edge (`FastScroll`) goes anywhere without what lies between. It takes a finger that rests on it or pulls it; a tap belongs to the tile under it, a swipe from the side to the system.
- **Menus** on a phone are `touchMenu`, which adds to what every screen lists (`itemMenu`, also Android TV's). When it is empty, there is no button for it.
- **What was opened** is kept in `cacheDir/library`, by profile, server and request (`KeptAnswers`): 48 MB, longest unused first, and gone after signing out. No token is written. A cold start opens on it (`LastVisits`), and `LibraryClient.kept()` answers from it.
- **Pictures** are kept by server, path and size (`PictureAddress`), never by an address with a token. A size that is missing is drawn from another one.
- **An error that the notice already says** is not repeated on the page: ask `isSaid`, and keep the page's skeleton instead, which stands still meanwhile.
- **A film** plays what it has loaded, then waits ten minutes for the server (`StreamRecovery`, `PatientLoads`). A server that has just started has forgotten its streams, and answers 404 for some seconds also to a new one. So the stream is opened up to four times, 3, 6 and 9 s apart, each time with a new decision. The pause is part of the load: the player never stops in between.
- **In a room** a seat whose picture stands because its server is away says that it is not ready, reports no place and is not corrected (`RoomFollower.isStill`). Whoever has the picture back first takes the room to where the last picture stopped, if every seat had said so for five seconds (`Standstill` in the core), and only then says that it is ready. Otherwise it joins the room where it is.

## Emulator notes

If the Android Emulator itself exits while the app scrolls (the Android TV 36 image did, twice, with `-gpu host`), check its renderer with `adb shell dumpsys SurfaceFlinger | grep GLES`. The legacy "Google SwiftShader" GLES backend crashed repeatedly on an API 36 image; starting the AVD with `-gpu swangle -no-snapshot-load` did not.

## Known gaps

- The plex.tv token is encrypted with an AES key that stays in the Android Keystore (`TokenSeal.kt`) and kept in app-private `SharedPreferences`, scoped per environment. A lost or damaged key leads to a new sign-in. A device whose Keystore does not work at all keeps the token only until the app closes.
- The FFmpeg decoder module is an integration point. Its binary is not included.
- No instrumented (on-device) tests yet. Emulator checks are manual (see above).
