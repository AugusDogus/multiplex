# Status and evidence

How far each app is, what was tried where, and what nobody has checked yet. The [readme](../README.md) has the short version.

## Apps

- **Plays**: signs in, browses and plays films. "Emulator only" means an emulator or simulator on a computer, not the device itself.
- **Starts only**: it is experimental and cannot be used yet.

| App                        | How far                | Where it has run                                                                                                                                                       |
| -------------------------- | ---------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Web                        | Plays                  | Chromium on a computer, also with a real Plex server. It is live at [its own site](https://multiplex.gg)                                                               |
| Desktop, Linux             | Plays                  | A Linux computer, also with a real Plex server                                                                                                                         |
| Desktop, macOS and Windows | Not tried              | No run on record                                                                                                                                                       |
| Android phone              | Plays, emulator only   | Android emulator                                                                                                                                                       |
| Android TV                 | Plays, emulator only   | Android TV emulator                                                                                                                                                    |
| iPhone and iPad            | Plays, emulator only   | iPhone and iPad simulators                                                                                                                                             |
| Apple TV                   | Plays, emulator only   | Apple TV simulator, also with a real Plex server                                                                                                                       |
| Dreamcast                  | Plays, emulator only   | Flycast. Video 256x144 at 300 kbps, 19 of 24 pictures a second, 17 in the worst half minute                                                                            |
| GameCube                   | Plays, emulator only   | Dolphin. Video 320x180 at 500 kbps, 23 of 24 pictures a second                                                                                                         |
| Wii                        | Plays, emulator only   | Dolphin. Video 320x180 at 500 kbps, 23 of 24 pictures a second, with 7 or 8 short gaps in the sound in two minutes                                                     |
| PlayStation 2              | Plays, emulator only   | PCSX2. Video 256x144 at 300 kbps, 23 of 24 pictures a second, 22 in the worst half minute                                                                              |
| Xbox (2001)                | Plays, emulator only   | xemu. Video 480x270 at 1 Mbps. Speed not measured: the emulator is too slow for that on a busy computer                                                                |
| PlayStation 3              | Plays, emulator only   | RPCS3. Films start at 480p, 23 to 24 of 24 pictures a second. Up to 720p at 4 Mbps can be picked                                                                       |
| Nintendo Switch            | Plays, emulator only   | Ryubing. Video 720p at 4 Mbps. Speed not measured: the emulator is far too slow                                                                                        |
| PlayStation 4              | Plays, emulator only   | shadPS4. Films start at 720p, 24 of 24 pictures a second, counting only the seconds in which the emulator drew at least 30 times. Up to 1080p at 12 Mbps can be picked |
| Xbox One                   | Plays, Windows PC only | The same app on Windows. An earlier version showed 24 of 24 pictures a second at 1080p and 12 Mbps                                                                     |
| Xbox One X                 | Not tried              | It is the Xbox One app                                                                                                                                                 |
| PlayStation 5              | Starts only            | KytyPS5. It shows Home with built-in examples, and has not reached a server                                                                                            |
| Xbox 360                   | Starts only            | Xenon. It stops before the first picture. It has no HTTPS, so it cannot sign in, and no video decoder                                                                  |

The runs on record of the phone and TV apps are from emulators and simulators. A Watch Together room has been played in the web app, the Linux app and every console app that plays. On 28 December 2026 an iPhone and an iPad simulator also stayed in step in one room, against the local test server. The same day the Android phone, Android TV and Apple TV apps, in emulators and a simulator, were each in a room with the web app, with starts, pauses and seeks from both sides, two quick seeks, and a seek and a pause at once. While playing they were typically less than 0.3 seconds apart and at worst 0.4, except for two stalls: 0.8 seconds on Android TV, and 2.7 when the phone started. This was against a copy of the test server changed to act like Plex's, not Plex's own room server, and on no real device.

**The first GameCube app, in version 1, ran on a real GameCube.** The console apps of version 2 are new code, and have only run in emulators so far. The sizes are those of a widescreen film. The pictures a second were counted in emulators in December 2026, with two to three minutes of Tears of Steel, and for the Xbox One on a PC with another clip. A real console will be slower: the emulators of the older ones do not model the processor's cache misses, and those of the PlayStation 3 and 4 are as fast as the computer they run on. By our estimate a real PlayStation 3 is too slow for 720p. On the Dreamcast and PlayStation 3 the picture was more than a tenth of a second behind the sound 1% of the time. [All the numbers](../apps/consoles/ENGINEERING.md#video-speed) are in the console notes.

If you have one of these consoles and it already runs homebrew, [trying it](../apps/consoles/README.md) is the most useful thing you can do for this project.

## Not there yet

- Anything to install: no store page and no download, except a [test package](../apps/consoles/xbox-one/README.md) of the Xbox One app that GitHub builds.
- Chromecast and other casting. The iPhone and iPad app has AirPlay.
- Room links that show a preview, or open the installed app without asking.
- Sharp video on the older consoles: the Dreamcast, GameCube, Wii, PlayStation 2 and first Xbox get a small picture, as the table says.
- On all consoles: 4K, HDR, downloads, and decoding video on the video chip.
- A run of version 2 on a real console.

The smaller gaps are on each app's page: [Android](../apps/android/README.md#known-gaps), [Apple](../apps/apple/README.md#known-gaps), [Dreamcast](../apps/consoles/dreamcast/README.md#known-limits) and [all consoles](../apps/consoles/README.md#not-on-consoles).

## Staying in step

"In sync" means this: a player that is up to 40 ms off is left alone. Up to 400 ms it runs at most 3% faster or slower until it is back in step. Beyond that it jumps. These are [the rules every app follows](../spec/conformance/README.md), not a measurement of two screens side by side.

The rules that keep a room together are written five times: in TypeScript for the web, Rust for the desktop, Kotlin for Android, Swift for Apple and C for the consoles. That way no app has to call into another language, and the C core can run on consoles without allocating memory. The price is that every change to the rules has to be made five times. [Shared cases](../spec/conformance/README.md) hold them together: situations in a room, each with its right answer, which all five cores have to pass in CI. Every written rule has at least one, and a check fails when one is missing. It was not always so. Several rules had no shared case at first, and adding them showed that the cores disagreed, for example about two quick seeks in a row. On 28 December 2026 eleven sequences of quick changes also ran in real Plex rooms, with the web app's core on two connections of one account: all eleven ended in the right place, where the code before had left five in the wrong one. The other four cores have not been in a real room with these rules and stand on the shared cases alone. A rule that nobody wrote down can still be missed, and the same page lists where the apps still differ.

## Privacy

There is no Multiplex account, and your Plex sign-in, library and video never pass through a Multiplex server: the website only hands out the app's files and, like any website, sees which address you open. The apps have no analytics or tracking code, and keep your sign-in on your device.

They talk to Plex, to your Plex servers and to the addresses Plex gives for pictures. The one exception is [open-vsx.org](https://open-vsx.org), when you search there for a color theme. The [privacy page](https://multiplex.gg/privacy) has the details for the web app.

## How AI was used

Most of the code and most of the text in this repository was written by AI agents. [AugusDogus](https://github.com/AugusDogus) owns the project, decides what gets built and directs them.

The commits do not show it. Version 2, which this is, began on 18 December 2026, and its commits carry only the owner's name. The pull requests do: every one merged for version 2 has a line that names the models, from [the first](https://github.com/AugusDogus/multiplex/pull/155) on 21 December, which brought in the work of the days before. The 466 commits by Cursor Agent in the history are all from version 1, the last of them from 18 August 2026.

How the work is checked:

- **Tests on every pull request**: the web app and its tools, the desktop app on Linux, Android, the shared Apple code, and the console code. The iPhone and Apple TV apps are built.
- **Emulators.** When console code changes, a script signs in on an emulated Dreamcast, GameCube and Wii, plays a film and a channel, and joins a room. It does the same with the Xbox One app on Windows. The other consoles were tried in their emulators by hand, now and then.
- **A stand-in for Plex** in this repository, written apart from the apps, which the tests run against.
- **A real Plex server**, now and then: for the player, for speed, and for a room with two accounts. Many pull requests say that they were not tried on one.

What no person has checked, as far as this repository shows:

- The code, line by line. No pull request for version 2 has a review by a person on GitHub.
- The console apps of version 2 on a console.
- The sound of the console apps in emulators. It was measured, not listened to.
- Titles in Chinese, Japanese, Korean, Vietnamese, Cyrillic, Greek and other scripts on consoles. Nobody who reads them has looked at the pages.

Every pull request for version 2 has a Verification section that says what was tried, and most also say what was not.
