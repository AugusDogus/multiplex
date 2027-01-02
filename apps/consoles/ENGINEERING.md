# Console engineering notes

What the console apps share. What only concerns one console is on its page: [Dreamcast](dreamcast/README.md), [GameCube](gamecube/README.md) and [Wii](wii/README.md) (with [`gx-common`](gx-common/README.md) for both), [PlayStation 2](ps2/README.md), [Xbox](xbox/README.md), [PlayStation 3](ps3/README.md), [Xbox 360](xbox360/README.md), [Switch](switch/README.md), [PlayStation 4](ps4/README.md), [PlayStation 5](ps5/README.md), [Xbox One and One X](xbox-one/README.md).

How far each console is stands in one place, the [status table](../../docs/status.md#apps). Do not repeat it here: change it there. Speeds on the console pages come from emulators or estimates, never from a console.

- [How the code fits together](#how-the-code-fits-together)
- [The interface](#the-interface), [photos](#photos), [music](#music), [other speeds](#playing-faster-or-slower) and [settings](#playback-settings)
- [Drawing speed](#drawing-speed)
- [Network and HTTPS](#network-and-https), [Plex](#plex) and [Watch Together](#watch-together)
- [The shared runner](#the-shared-runner-console_apph) and [building](#building)
- [Controllers with one pair of shoulder buttons](#controllers-with-one-pair-of-shoulder-buttons)
- [Tests](#tests)
- [Licensing and third-party code](#licensing-and-third-party-code)

## How the code fits together

- **The core**, `packages/mpx-core`, is C11 and never allocates memory. It holds the interface, the Plex requests, the player and the sync rules.
- **A HAL per console** (its hardware layer, `<console>_hal.c`) shows the picture, plays the sound, reads the controller and keeps the sign-in. There are ten: GameCube and Wii share `gx-common/gx_hal.c`, and one package serves Xbox One and One X. A HAL does not allocate either, but the decoders and TLS that a console links do.
- **The runner**, `console_app.h` and the headers in `runner/`, ties the two together. Every console uses it.
- **The tokens** for colors, sizes and motion are compiled to `packages/tokens/generated/mpx_tokens.h`.
- **Drawing.** Every page is a list of simple shapes, `MpxDrawList`. Dreamcast, GameCube, Wii, PS2 and the original Xbox draw it with their graphics chip. PS3, Xbox 360, Switch, PS4, PS5 and Xbox One draw it on the CPU (see [Drawing speed](#drawing-speed)).
- **Decoding.** Every console but the Xbox 360 decodes H.264, MPEG-2 and AAC on the CPU with a small FFmpeg 7.1.1, through `shared/mpx_media_decoder.c`. No console uses its video chip (IPU, NVDEC, `libSceVideodec`, Direct3D 11 video) yet. The Xbox 360 has no decoder.
- A call that a console cannot serve returns `MPX_ERR_UNSUPPORTED`. In a target build every HAL reads its controller. The builds for the host tests return `MPX_ERR_UNSUPPORTED` there.

Where a HAL makes random numbers with splitmix64 from a counter, they only feed WebSocket nonces and frame masks. TLS has its own source of randomness, which each console's page names.

## The interface

One C11 interface follows [`spec/design/tv.md`](../../spec/design/tv.md) on every console. `MpxAppConfig.pad` picks the button symbols. It lives in `packages/mpx-core` and never touches the network:

| File                                                                                               | Holds                                                                                                                                                                                        |
| -------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `mpx_app.h`, `mpx_app.c`                                                                           | State, input, playback and room state, the offline catalog                                                                                                                                   |
| `mpx_nav.c`                                                                                        | Lists, page stack and focus restore, menu, item actions                                                                                                                                      |
| `mpx_play_list.c`                                                                                  | What Play starts in an album, a collection or a playlist, and what its page says of it. A list of more than 48 titles is looked through 64 at a time, with little asked of each, up to 1,000 |
| `mpx_panel.c`                                                                                      | Side panel: options, pickers, player settings                                                                                                                                                |
| `mpx_settings.c`                                                                                   | What titles start with, and how it is stored                                                                                                                                                 |
| `mpx_touch.c`                                                                                      | Taps, holds and swipes on a touch screen, turned into focus and buttons                                                                                                                      |
| `mpx_draw_ui.c`, `mpx_ui.h`                                                                        | Frame, tiles, shelves, ambient artwork, button hints                                                                                                                                         |
| `mpx_page_*.c`                                                                                     | One file per page                                                                                                                                                                            |
| `mpx_page_idle.c`                                                                                  | Dims what is left alone, unless `MpxConsoleHooks.system_dims`                                                                                                                                |
| `mpx_hangul.c`                                                                                     | Puts Korean letters together as they are typed                                                                                                                                               |
| `mpx_cjk.c`                                                                                        | Letters of other scripts, line breaking                                                                                                                                                      |
| `mpx_loader.c`                                                                                     | Fills the state from Plex                                                                                                                                                                    |
| `mpx_known.c`                                                                                      | What pages seen before showed, so that they are there at once and only brought up to date                                                                                                    |
| `mpx_recall.c`                                                                                     | The searches, the menu and the top of Home, as they are stored                                                                                                                               |
| `mpx_plex.c`, `mpx_plex_items.c`, `_live.c`, `_info.c`, `_playlists.c`, `_filters.c`, `_account.c` | Requests and parsing                                                                                                                                                                         |

`sources.mk` lists them for every console Makefile. Artwork is asked for while drawing and uploaded one picture per frame; a HAL needs `MPX_ART_POOL_SD`, `_HD` or `_FHD` bytes of texture memory (`mpx_fb_render.h`). Backdrops are 960x540 at 1080p, 640x360 at 720p and 240x136 on SD. Title logos are PNGs with a clear background (`mpx_png.c`), at 720p and 1080p only. Channel logos are too, on every console: 40x40 on SD, where they are put on the color of their box, since not every one of those consoles keeps clear pixels. A console that defines a smaller `MPX_ART_RGBA_BYTES` also gets a 64 KB answer buffer instead of 256 KB.

### What went wrong

`mpx_plex_explain` turns a failed request into the sentences every Multiplex app uses: what stays as it was, why, and what to do. Status codes go to the log (`MPX_PLEX said http=...`), never to the screen. `test_plain_errors` checks that every message is shown whole at every size, also beside an open panel, which leaves the least room.

### Chinese, Japanese and Korean

`mpx_cjk.c` holds one copy of each letter as an outline and draws it at the size asked, with integers and no heap. `mpx_cjk.c.bin` (2.9 MB, embedded in every build) has 33,132 characters: all 20,902 ideographs of GBK (which contain those of JIS X 0208, GB 2312, Big5 and KS X 1001), others of JIS X 0213 that names use, all 11,172 modern Hangul syllables, kana, bopomofo, and their punctuation and symbols. [`packages/mpx-core/fonts`](../../packages/mpx-core/fonts/README.md) has the font, its license and how to make the file again.

A character that Japan, China and Taiwan write differently takes its shape from the text: Japanese if it has kana, simplified or traditional Chinese if it has a character only one of them uses, else the language of its library (`/library/sections`), else Japanese. 5,624 characters have a second shape for that.

- PS3, Xbox 360, Switch, PS4, PS5 and Xbox One draw it in `mpx_fb_render.c`, which keeps 384 KB of drawn letters.
- GameCube, Wii, Dreamcast, PS2 and the original Xbox keep 256 letters in a texture. A letter in use is never replaced. A page with more shows boxes for the rest. They draw at most 8 new letters a frame, so a new page fills in over several.
- MSVC cannot embed a file, so `xbox-one/CMakeLists.txt` turns both files into arrays.

### Other alphabets

`mpx_cjk.c.letters.bin` (164 KB, embedded in every build) has 1,294 letters in three weights, drawn the same way: Greek with its old accents, Cyrillic, Armenian, Georgian, rarer Latin letters, and symbols such as ⅓, × and €. Each alphabet is shown as itself, never spelled out in Latin letters. Vietnamese is in the atlas, as Latin letters under up to two accents, so a word is even throughout.

- A line grows for a capital with two accents, its letters stay level with those beside it, and one under it in a summary moves down a little.
- Letters and accents that a file system took apart are put together again.
- Not there: Hebrew, Arabic, Thai, Lao, Ethiopic, the scripts of India, Khmer and Burmese, and a few Cyrillic letters of Abkhaz and Komi. They show a box.

## Photos

A photo library has shelves and a list of albums, photos and home videos. A video opens and plays like a film. A photo opens as large as the screen, and Left and Right go through the list or shelf it was opened from (`mpx_page_photo.c`). The server is asked for all of it as a JPEG of 1920x1080, 1280x720, or 504x378 on SD consoles, whose textures are small: it is decoded from the top in strips, each in the buffer other artwork uses, and those are cut into tiles of 252x64 on SD (`console_artwork.h`). One photo is in memory at a time. Photos do not show on Home or in search.

## Music

A song comes from `/music/:/transcode/universal` as stereo AAC in MPEG-TS, up to 256 kbps, with no video in it. That is what every decoder here takes already, and none opens a video decoder for it. It uses the player's own state (`player_*` in `mpx_app.h`) with `music_on` set, so a video and a song never play at once. A server lists a track a second at a time, however long it is: 3 MB for a day. So the player reads that list 4 KB at a time with `Range`, about once a minute. For a jump it works out where a second should be, reads there, and corrects itself by the number the part it finds is named by. A list that is not like that is read in order. A track of twenty minutes or more keeps its place and shows its chapters, for books and mixes.

`mpx_page_music.c` holds the queue, which is the list a song was chosen in, and its pages.

A console that draws with its CPU has about 128 ms of sound ahead of a frame that takes long. On a GameCube in Dolphin browsing never interrupts the music. On real hardware that has not been tried.

## Video speed

What each console asks the server for, and how it then plays a film of 24 pictures a second. **No real console has been measured, and one will be slower**: Flycast, Dolphin and PCSX2 do not model the processor's cache misses. RPCS3 and shadPS4 are as fast as the computer they run on, so they say little about a console.

| Console       | Asks for at most                   | A widescreen film | Shown a second | In the worst half minute | Over 100 ms behind the sound | Worst        | Measured in                                                                                             |
| ------------- | ---------------------------------- | ----------------- | -------------- | ------------------------ | ---------------------------- | ------------ | ------------------------------------------------------------------------------------------------------- |
| Dreamcast     | 256x160, 300 kbps                  | 256x144           | 19             | 17                       | 1% of the time               | 0.3 s        | Flycast                                                                                                 |
| GameCube      | 320x240, 500 kbps                  | 320x180           | 23             | 23                       | Never                        | 0.1 s        | Dolphin                                                                                                 |
| Wii           | 320x240, 500 kbps                  | 320x180           | 23             | 23                       | Never                        | 0.1 s        | Dolphin                                                                                                 |
| PlayStation 2 | 256x192, 300 kbps                  | 256x144           | 23             | 22                       | Never                        | 0.1 s        | PCSX2                                                                                                   |
| PlayStation 3 | 720p, 4 Mbps, but starts at 480p   | 480p              | 23 to 24       | 23                       | 1% of the time               | 0.1 s        | RPCS3. There is an [estimate](ps3/README.md#video) for a console                                        |
| PlayStation 4 | 1080p, 12 Mbps, but starts at 720p | 720p              | 24             | Not measured             | Never                        | 0.1 s        | shadPS4, in the seconds when it drew at least 30 times                                                  |
| Xbox One      | 1080p, 12 Mbps                     | 1080p             | 24             | Not measured             | Not measured                 | Not measured | A Windows PC with four cores, earlier version                                                           |
| Switch        | 720p, 4 Mbps                       | 720p              | Not measured   | Not measured             | Not measured                 | Not measured | Ryujinx is far too slow. There is an [estimate](switch/README.md#video) for a console                   |
| Xbox          | 480x360, 1 Mbps                    | 480x270           | Not measured   | Not measured             | Not measured                 | Not measured | xemu, earlier version, played 20 minutes without an error. On a busy computer it is too slow to measure |
| PlayStation 5 | 1080p, 12 Mbps                     | 1080p             | Not measured   | Not measured             | Not measured                 | Not measured | It has not played a film yet                                                                            |

- Measured in December 2026 with two to three minutes of Tears of Steel. The Dreamcast, GameCube and Wii also played Sintel, and the table has the lower result. The sound had no gaps, except for 7 or 8 short ones in two minutes on the Wii. It had them before as well, and why is not known.
- **Look at the pictures and at how late they are together.** A decoder can show more pictures only by letting them fall behind the sound. The Dreamcast showed 23 a second that way, and was over 100 ms late 40% of the time.
- `MPX_LONG_FILM=<file>` with `MPX_LONG_MINUTES=4` measures it again and gives all of these numbers. It fails when the picture is over 100 ms late for more than a tenth of the time. Without a film it plays moving bars under noise, which are easier to decode.

How `shared/mpx_media_decoder.c` keeps up on a slow console:

- Playback goes on after every picture (`play_on` in `mpx_player.h`), so sound never waits for a second one.
- A turn of the main loop shows only the last picture it decodes. So it decodes one, or more if they are quick.
- When a picture comes late, those that no other needs are skipped.
- Only when that is not enough, 80 ms behind, may a turn decode several. A console that draws fewer than 24 times a second needs that.
- Faster than normal, most pictures are left out already (below), and a turn may always decode several.

## Playing faster or slower

Films, episodes and long tracks play at 0.5x to 2x. `mpx_stretch.c` keeps the pitch (WSOLA: pieces of 20 ms, each placed where it fits the one before best) and always hands a console 48 frames for each real millisecond, so its sound queue never notices. A room's nudge of a few hundredths does not go through it.

At a higher speed there are more pictures to decode. When a quarter of them go by unseen, the decoder leaves out the ones no other needs, and after that every B picture. What is left comes evenly. In emulators, at the size each console asks for:

| Console                                | Stretching sound | Pictures shown a second at 1x, 1.25x, 1.5x and 2x |
| -------------------------------------- | ---------------- | ------------------------------------------------- |
| GameCube (Dolphin)                     | 2% of the CPU    | 22, 25, 18, 15                                    |
| PlayStation 2 (PCSX2), earlier version | 3% of the CPU    | 22, 19, 13, 16                                    |
| Dreamcast (Flycast)                    | 5% of the CPU    | 19, 12, 13, 11                                    |

The Dreamcast played Tears of Steel. Its sound had 3 to 5 short gaps in a minute and a half at 1.25x and 1.5x, and one a second at 2x. The other two rows are from an earlier version.

## Playback settings

The account panel has a Playback page with the settings of every Multiplex app: quality at home and away, audio and subtitle language, when subtitles show, and Auto Play. `mpx_settings.c` holds them and decides which tracks a title starts with. `test_mpx_settings.c` runs the 29 cases all apps share (`spec/conformance/playback-preferences.vectors.json`).

- **Tracks**: the server makes every stream a console plays, so it is told of the tracks before the title opens, as after a pick in the player. The settings themselves are never sent.
- **Picks**: tracks chosen in the player count for that title from then on. A console keeps the last 100, not 500 as other apps do, because one stored value holds 1 KB.
- **Quality**: a console offers the qualities its player has. One picked in the player lasts through the episodes that follow by themselves.
- **Home** is a server that plex.tv lists as local. A server set at build time is at home if its address is a private one.
- **The console's language** decides which audio is foreign when no audio language is set. Every console says its own (`MpxConsoleHooks.language`) except the Xbox 360: libxenon reads only its region and network settings, so With Foreign Audio needs an audio language there. A PS2 whose menus are in Russian, Korean or Chinese says English.
- **Storage**: they are kept beside the sign-in under the name `playback`, and signing out keeps them. A memory card is slow to write, so a change made during a film is stored at the next pause or stream.

## Drawing speed

`mpx_fb_render.c` draws on the CPU, with `mpx_fb_prims.c` for the pixels: SSE2, NEON or AltiVec where the compiler has them (`mpx_fb_simd.h`), and integer code elsewhere. Both give the same pixels as the plain renderer kept in `tests/fb_reference.c`. `make -C apps/consoles/host-sim test` compares them on every scene, and on partial redraws after random presses.

`shared/mpx_console_bands.h` keeps the last frame and redraws only what changed, on as many cores as a HAL offers. The Switch draws on 3 cores and the PS5 on 5.

A graphics chip that shows the video can also lay the controls over it. With the format `MPX_FB_PIX_ABGR8888_OVER_VIDEO` the frame has a hole where the video is, and the controls are drawn when they change, not for every picture of the film.

```sh
make -C apps/consoles/host-sim bench               # this computer, one core
podman build -t mpx-estimate apps/consoles/host-sim/estimate
podman run --rm -v "$PWD":/w:ro mpx-estimate \
  sh /w/apps/consoles/host-sim/estimate/estimate.sh switch
```

**These are estimates, not measurements**: the slowest frame of each kind, in milliseconds on one core. The instructions are counted in QEMU; clock, caches and instructions per cycle are assumptions, listed in `estimate.sh`. Expect them to be off by up to a factor of two. A 60 Hz frame is 16.7 ms. Decoding is not included.

| Console       | Still page | Focus moves on Home | Focus moves in a library | Video | Video and controls |
| ------------- | ---------- | ------------------- | ------------------------ | ----- | ------------------ |
| Xbox          | 0.03       | 66                  | 79                       | 29    | 42                 |
| PS3           | 0.02       | 39                  | 53                       | 11    | 17                 |
| Xbox 360      | 0.02       | 42                  | 56                       | 13    | 19                 |
| Switch        | 0.02       | 38                  | 51                       | 9     | 13                 |
| PS4, Xbox One | 0.02       | 90                  | 116                      | 24    | 33                 |
| PS5           | 0.01       | 23                  | 30                       | 7     | 9                  |

On PS2 the processor only lists what the GS draws. With the same assumptions a page that changes costs it 3 ms on Home, 4 in a library, 2 in the player and 22 on a title page with its round faces.

The slowest focus frame is one that changes the whole page: a new backdrop. It comes a quarter of a second after focus has come to rest, so it never falls together with moving or scrolling. At 1080p it fades in, so each frame of the fade costs that much.

On the consoles that draw with their graphics chip, what counts is how much of the screen is covered, and how often. With its backdrop a library on SD draws 3.4 screens a frame, and Home 2.9; without one it was 1.9. Of the 3.4, 0.3 dims the backdrop under tiles with names. The most is a page of categories, with 3.9. A backdrop is one more picture of 240x136, in a slot the tint used already. Xbox One has nearly the PS4's CPU, 9% faster, and was not estimated on its own.

How long decoding takes is estimated the same way for the [Switch](switch/README.md#video), the [PS3](ps3/README.md#video) and, by counting instructions, the [Xbox](xbox/README.md#what-it-can-play).

## Network and HTTPS

- The core has nonblocking sockets, HTTP/1.1 (chunked, with bodies streamed into sinks) and RFC 6455 WebSockets, without allocating memory.
- `https://` and `wss://` go through Mbed TLS. Consoles link 3.6.3, except the Switch (2.28.10, from devkitPro) and the Xbox 360 (none in the default build). The code also works with 4.x through PSA, which the tests use where the computer has it.
- With no CA override, POSIX builds trust the system's CA bundle. Others (`!__unix__ && !__APPLE__`) trust the roots in `packages/mpx-core/include/mpx_ca_bundle.h`, with `MBEDTLS_SSL_VERIFY_REQUIRED`. `bun run test:c` checks that second path on the host, by compiling `mpx_tls_mbedtls.c` with `-U__unix__ -U__APPLE__` and refusing a server that signed its own certificate.

## Plex

- **Streaming**: HLS (`start.m3u8` with `waitForSegments=1`; master, media and live playlists; discontinuities) feeds an MPEG-TS demuxer, which hands H.264 and AAC slices to the console's decoder.
- **Signing in**: `GET /identity` comes first, without a token. Credentials are stored for each server's `machineIdentifier`. A `401` clears the stored token and leads to a new PIN, also when it answers the final `stopped` report to `/:/timeline`. Servers found through `/api/v2/resources` are looked for again after the new PIN.
- **Closing a video** reports to `/:/timeline` and stops the transcode (`/video/:/transcode/universal/stop`). Stops that fail wait in a queue of four in `MpxMediaPlayer`. Each keeps its own server and headers, so stops for several servers are all tried again.
- **Browsing**: `mpx_loader.c` makes at most one blocking request a frame, and only for what is asked for or on screen. Lists keep a window of rows (18 on a shelf, 48 in a grid) however large the library is, and page with `X-Plex-Container-Start` and `-Size`. `test_mpx_app` walks a library of 900 titles this way.

## Watch Together

- Choosing it on a title opens the lobby at once. The loader builds the title's `sourceUri` (`server://<machineIdentifier>/com.plexapp.plugins.library/library/metadata/<ratingKey>`), joins the account's room for it (`GET /rooms` on `together.plex.tv`) or creates one (`POST /rooms`), and the runner joins over the SyncPlay WebSocket.
- Consoles announce themselves as Plex apps do (`userID`, `deviceIdentifier`, `deviceName`). People are matched by account.
- Anyone in the lobby can press Start, as soon as the room has said where it is, and it waits for nobody. Everybody in the lobby goes to the player when the room plays. Only the host can invite, because Plex allows nobody else.
- Leave Room takes only this viewer out of the room (`DELETE /rooms/{id}`), host or guest. Closing the console or losing the network does not: the room stays in the viewer's list, where its options have Leave Room too.
- An episode's room goes on to the next one in a room of its own, by the rules in `spec/conformance/README.md`, which are `mpx_succession.c`. The loader makes one request a frame for it, and there is only ever one socket: a console hangs up in the old room before it joins the new one. It looks whether the others have gone on when somebody leaves the room, not every 1.5 seconds as the web app does, because each look is a new request beside a playing film.
- A seat says that it is not ready while its picture stands still because the server is away, during the spinner as well as behind the card. It neither follows the room nor tells it a place until the picture runs again. If every seat had said so for 5 seconds, whoever has a picture first takes the room back to where the last one lost it, with a seek, and then says that it is ready (`mpx_standstill.c`, the rule `standstill` in `spec/conformance/README.md`). Otherwise it joins the room where that is. The room's clock may even have run past the end meanwhile. In a room the first late piece gets 5 seconds instead of 15, so that the others hear of it. While a request waits a console cannot read what the room says, so it looks at the room only when it has read all of it. Until then it does not measure how long the way to the room takes either. A jump to where the room is aims ahead by as long as the last one took.
- The address a room gives (`syncplayUrl`, or `syncplayHost` and `syncplayPort`) goes through `mpx_plex_resolve_syncplay_url`. With a `plex.tv` sign-in only TLS hosts under `*.plex.tv` or `*.syncplay.plex.services` are accepted. Otherwise it must match the configured SyncPlay or sign-in address. Any other address fails the join. Connections to live `*.plex.tv` SyncPlay hosts carry no Plex token.
- Each new room starts again from `commandId` 0. Local claims carry the room's `commandId`, and are rolled back if the link drops before an answer.
- A `State` from the room drives the player (jump, small change of speed, pause or play) and is not echoed. Live servers send `ignoringOnTheFly` counters and no `commandId`. `mpx_plex_ws_poll_sync` takes them as acknowledgements, never as command IDs.

## The shared runner (`console_app.h`)

`mpx_console_app_run(hal, player, net_ctx, cfg, server_url_opt)` is a header-only, zero-malloc loop used by every console. GameCube and Wii drive `mpx_console_app_start`/`_frame` from `gx_app.c`, Dreamcast from its own `main.c`, with `MpxConsoleHooks` for their decoders. Tests drive several clients the same way.

It is one program in several headers, each building on the ones above it:

| Header             | Holds                                                                |
| ------------------ | -------------------------------------------------------------------- |
| `runner/state.h`   | Its state, limits, endpoints and clock                               |
| `runner/tls.h`     | Which certificates HTTPS trusts                                      |
| `runner/connect.h` | Signing in, finding the server, what is said when neither works      |
| `runner/places.h`  | Where a title stopped that the server does not know of               |
| `runner/media.h`   | Opening, stopping and seeking, segments ahead, reports to the server |
| `runner/room.h`    | Watch Together                                                       |
| `runner/idle.h`    | Drawing, and what goes on while a request waits                      |
| `runner/browse.h`  | The loader's requests, and a server that does not answer at a start  |
| `runner/away.h`    | A server that goes away while in use, and what waits for it          |
| `console_app.h`    | Starting, each frame, what is stored, and the loop                   |

1. `mpx_app_init`. With `MPX_ENABLE_TLS`, `mpx_tls_mbedtls_init` attaches Mbed TLS to `net_ctx->tls_ops` before any request (system CA bundle by default; on POSIX hosts `MPX_CONSOLE_CA_PEM` or `MPX_CONSOLE_CA_FILE` replaces it for local testing). Then `mpx_plex_init` with endpoints from `server_url_opt` or the compile-time `MPX_PLEX_SERVER_URL`, `MPX_PLEX_AUTH_URL` (default `https://plex.tv`), `MPX_PLEX_TOGETHER_URL` (default `https://together.plex.tv`), and `MPX_PLEX_SYNCPLAY_URL` (default `https://syncplay.plex.tv`). Defining a custom `MPX_PLEX_AUTH_URL` selects local emulator mode: Together and SyncPlay then default to that same origin. On POSIX targets environment variables of the same names override the last three at runtime.
2. `mpx_plex_check_identity` (no token sent), then `mpx_plex_load_token` for that server, then the libraries. A missing token or `MPX_ERR_UNAUTHORIZED` shows the PIN page (`mpx_plex_pin_request`, polled every second). Without a server URL it authenticates by PIN and calls `mpx_plex_discover_server`. A failed poll or a server error keeps the PIN page and tries again.
   - The server in use is stored with its address, its machine identifier, its name and who is signed in (`last_server`), so the next boot takes up the sign-in before anything has answered. It shows the last Home, and after a failed try, or after six seconds without one, a card (`mpx_page_reach.c`) with the reason, Try Again, Choose Server (unless plex.tv lists no server), Switch Profile (once plex.tv lists more than one, asked after each failed try) and Sign Out. The runner tries by itself after 3 s, then twice as long each time up to a minute: the stored address first, asked who it is without a token, then plex.tv for another address of the same machine. Only a `401` or Sign Out gives the sign-in up. A console that brings its network up beside the interface says when it is there through `MpxConsoleHooks.network_up`.
   - The top of Home is stored beside it, a shelf each under `home` and `home_next`: Continue Watching and the server's first shelf, for that profile and server only. A memory card has 1 KB for each, which is four to six titles without most summaries. On a disk (`MpxStorageHal.roomy`: PS3, Switch, PS4, PS5, Xbox One) they are whole, and the last 256 pictures are stored too. On a memory card, the Wii's own memory and the first Xbox the pictures come from the server. Writing to a card stops the app for up to a second, so a Home that changed waits there until nobody has pressed anything for 10 seconds. Signing out deletes all of it.
   - Nothing on screen moves for an answer: see [the design](../../spec/design/tv.md#nothing-moves-by-itself). Pages opened before come from memory (`MpxKnown`, 250 KB on SD consoles and 2 MB on the others) and are read again in place.
3. With nobody signed in and no answer from plex.tv, the same page says so and asks again every 10 seconds, or at once on Try Again.
   - **A network that is not there yet.** The GameCube, Wii, Dreamcast, PS2 and first Xbox bring it up beside the interface and never stop trying, and the Switch starts its sockets again. Until `MpxConsoleHooks.network_up` says yes, nothing is asked of it, and it may name what is missing (`MpxConsoleFault`): the adapter, the cable, an address, or the network as a whole. The page appears once it does.
   - **The number** in small type is `MpxStatus` (5 not found, 13 no secure connection or not understood, 14 connection failed, 15 timed out), then in brackets what the system (`errno` or its like), the network driver, Mbed TLS or the server (an HTTP status) gave. So `Error 14 (-111)` was refused, and `Error 13 (-9984)` is a certificate that is not trusted.
4. Each frame: input, `mpx_app_tick`, media (with `/:/timeline` every 10 s), Watch Together, one loader step, one picture, render, and `MPX_PERF` JSON every 60 frames. While a request waits, the idle hook in `mpx_sock_hal` keeps the interface running (`MpxConsoleWait`): it draws, takes presses at once, and plays on through the segment that is buffered. Leaving a page cancels what was loading for it, and Back calls off a tune or an opening title. Changes to the account or a room queue presses instead, in order, until the answer is in. Frame times come from `mpx_console_now_us()`: `clock_gettime(CLOCK_MONOTONIC)` on POSIX targets (host, Switch, PS4, PS5, Xbox 360), the timebase on PS3, `QueryPerformanceCounter` on Xbox One, the CPU's cycle counter on Xbox, and the system timer on PS2. Player steps are capped at 250 ms after a stall.
5. Playback asks the transcoder for `/decision` with the same session and query before every start, declares stereo AAC in H.264 MPEG-TS, and starts a new transcode for a seek the running one cannot reach quickly. A channel begins three segments from the server's newest, skips back as far as the server's playlist and forward to as near live as it has been playing, and says how far behind live it is after a skip or a pause. Held triggers scrub, faster the longer they are held. An episode that ends is followed by the next one, across seasons.
6. SyncPlay: local pause/play/seek become claims with the room's next `commandId`, so the room accepts them and the echo is ignored. A remote `State` is measured against the player position and applied to the media player (`HARD_SEEK`: `seek_ms` + rate 1000; `SOFT_NUDGE`: `set_rate_milli`; pause/play), and is never echoed back.
7. A `401` from playback start, an HLS fetch, `/:/timeline` (including the final `stopped` report), or `/rooms` closes the media, clears the token, and returns to PIN auth (`authenticated = false`, fresh PIN). When the server came from `/api/v2/resources`, discovery runs again after the PIN so a shared PMS's resource `accessToken` is refreshed. Leaving the player reports `stopped` and closes the transcode. Queued transcode stops are retried every 5 s while any slot is pending, and once more on exit.

### A server that goes away while in use

- **Noticing**: any request to the server that fails, or a 503, sets `MpxPlexClient.server_away`. That is only a suspicion, so `runner/away.h` asks `/identity`, and then every 5 seconds until it answers. A server that is well is never asked. While it is gone, Home says so as other pages do, and no pictures are asked for. Once it is back, those that failed are.
- **A film** waits 30 seconds for its next segment with a spinner. A 5xx counts as no answer. After that a card says why it stopped, and for ten minutes the film goes on by itself once the server answers, unless the viewer left or had paused it. If the server answers and the film still does not play, that is tried three times. Channels and music wait for the viewer.
- **Opening** a title takes as many requests as it needs, 20 seconds for each. The first that is not answered ends it.
- **Its place** is kept when the last report does not get through (`mpx_places.h`): the last eight titles, each for its server and profile, under the name `places` beside the sign-in. It is stored when a title stops, never while one plays, and signing out deletes it. When the server is back it is asked first when the title was last watched. A later view there wins. Both times are the server's own, taken from its `Date` header. The Xbox and the Xbox 360 have no storage yet, so there places last until power-off.

## Building

`make -C apps/consoles/<console> podman-build` builds each app in a container that holds its toolchain, with everything pinned. The Xbox One needs Windows. CI builds PS2, PS3, PS4, PS5, Switch and Xbox this way, and GameCube, Wii and Dreamcast as part of their smoke test. It leaves out the Xbox 360, whose compiler takes too long to build.

- **Another server**: pass endpoints at build time, for example `make -C apps/consoles/ps4 podman-build PLEX_SERVER_URL=http://192.168.1.10:32400` (CMake: `-DPLEX_SERVER_URL=...`).
- **Without HTTPS or decoders**: `ENABLE_TLS=0` and `ENABLE_CODECS=0` leave them out on PS2, PS3, PS4, PS5, Switch and Xbox.
- **With your own toolchain**: `make -C apps/consoles/ps4 ENABLE_TLS=1 MBEDTLS_CFLAGS=-I<include> MBEDTLS_LIBS='-L<lib> -lmbedtls -lmbedx509 -lmbedcrypto'` (CMake: `-DMPX_ENABLE_TLS=ON` with the `MbedTLS` package).
- **A short run**: `MPX_CONSOLE_APP_MAX_FRAMES` ends the loop after that many frames, for smoke tests on the host.

## Controllers with one pair of shoulder buttons

GameCube, Dreamcast and the Wii Remote have one pair, so it does both jobs: a press skips at once, and holding it scrubs, faster the longer it is held. The Wii's three controllers are on [its page](wii/README.md#controllers).

## Tests

```sh
# 1. The core, the network, the player and every HAL's contract, with ASan and UBSan
bun run test:c

# 2. Every page at 480i, 720p and 1080p, with the checks below
make -C apps/consoles/host-sim run

# 3. Two consoles in one room over HTTPS and WSS, and the journeys
make -C apps/consoles/host-sim test

# 4. The whole app against the local Plex emulator, without playing
bun run emulate   # prints the listening URL
apps/consoles/host-sim/build/mpx-host-sim --out-dir /tmp/mpx-live \
  --live-server http://127.0.0.1:32401 --auto-approve-emulate --no-play
```

Without `--no-play` the fourth also decodes films and sound, but at the moment it never ends. After the music it waits in `mpx_console_hear_out` for the last sound, and the tour's own clock stands still meanwhile, so the time limit there never comes. A console has a real clock.

They need `bun`, `openssl`, FFmpeg (`libavcodec`, `libavutil`), Mbed TLS and the development files of OpenSSL. Nothing here needs a console's toolchain or emulator.

`bun run test:c` also checks with `nm -u` that neither `packages/mpx-core` nor a HAL calls `malloc`. It compiles every HAL as strict C11 for the host.

### host-sim

`host-sim` builds with `libavcodec`/`libavutil` (required) and links `mpx_tls_mbedtls.c` with `-DMPX_ENABLE_TLS` when `pkg-config` finds Mbed TLS. Output PNGs go to `--out-dir <dir>` or a positional `<out_dir>` (default `./out`, created if missing). It decodes H.264 and AAC with FFmpeg, paints the picture into `MPX_DRAW_VIDEO_PLANE`, takes the sound through the same `MpxMediaPlayer` path as a console, and empties both decoders on a jump.

Without a server `host-sim` draws over 100 fixed scenes at each tier, and at Tier 4 for a 16:9 TV too (`scenes.c`), among them long titles, accents, pages in Japanese, Chinese, Korean, Vietnamese, Russian, Greek, Georgian and Armenian, missing artwork, empty and loading pages, and a season of 214 episodes. With `--live-server` it runs the real `console_app.h` runner and drives it with button presses only (`live_tour.c`): sign-in, Home, a library to its last row, a title, a season, search, Live TV, playback, settings and Watch Together, checking each page and photographing it. Playback decodes H.264 and AAC with FFmpeg and fails without pictures and sound. Against a real server, `--token-file` and `--account-token-file` read tokens from private files, `--no-play` only browses, and Live TV is never tuned.

`make -C apps/consoles/host-sim test` builds `host-sim/test_console_sync.c` with the real PS4 and Switch HALs, `console_app.h`, `mpx_tls_mbedtls.c` (`-DMPX_ENABLE_TLS`) and ASan/UBSan. `test-console-sync.sh` starts `@multiplex/emulate` on an ephemeral port behind an OpenSSL TLS proxy with a throwaway CA and `127.0.0.1` certificate (passed to the clients as `MPX_CONSOLE_CA_FILE`). Four independent groups use only `https://`, `wss://` and button presses, and run side by side with `make -j`:

- `watch`: PIN auth, discovery and Home on both consoles. The PS4 creates a room for movie `102` past a decoy room for `101`, the Switch finds it, and they stay together through pause, skips (`HARD_SEEK`), 180 ms of drift (`SOFT_NUDGE`), a failed send, a failed connect and a lost claim. A dropped transcode stop is retried until `activeTranscodes` is `0`.
- `rooms`: a fresh room starts again at `commandId` 0, readiness follows the buffer, a room without an endpoint uses the configured SyncPlay origin, and a room replaced while it is being watched is found again.
- `recovery`: a token refused during playback, or on the final `stopped` report, leads to a new PIN, rediscovery and clean playback. A saved sign-in finds a server that has moved without a PIN.
- `library`: unpin and re-pin a library, resume from Continue Watching, skip intro and credits, Mark Unwatched and Remove from Continue Watching.

It also runs `test_journeys.c`: 32 journeys, with the controller, a finger or both, through the same runner, each against its own `journey-server.ts`, which wraps the emulator and can answer 700 ms late, hold 2,000 movies, go away and come back, or refuse a token. Presses land while requests are running, and every press must show something, and no frame may be late, within 500 ms: sooner than any answer. `make journey-live` runs one; `MEASURE=1` prints the times without failing on slow ones. They cover first start, browsing, title logos, filters, playlists and collections, playing, episodes, chapters and a video that breaks off, Back from everywhere, search, Live TV with two DVRs, a room, a Russian and a Korean title typed in their own letters, a server that goes away, a revoked sign-in, and the playback settings. The eight `reach-` ones start with a saved sign-in and a server that is off, slow, moved, failing or without a network, or that refuses it.

### What a drawn page has to pass

At 480i, for a CRT television:

1. **Nothing in the overscan**: no pixel outside the title-safe area, 7.5% in from each edge (`x in [24, 616)`, `y in [18, 462)`, so 592x444).
2. **No flicker**: no line that is a single pixel high, anywhere on the 640x480 screen.
3. **Contrast**: at least 4.5:1 (WCAG 2.1) for all text and for the border around what has focus.

At every size a page also fails if a text or icon is cut off at any edge, comes within 4 px of another, or has a thin line through it.

The atlas draws Latin letters with their accents, and outlines draw other scripts (above). Emoji are left out, and a script nobody has shows a box. Chinese, Japanese and Korean may differ by 112 of 255 from both neighbouring lines at 480i, where other letters may by 24: characters with a dozen strokes in twenty lines would otherwise turn grey.

### In console emulators

`make -C apps/consoles/<gamecube|wii|dreamcast> smoke` runs the app in Dolphin 2609 or Flycast 2.6, inside a container, with no window and no sound. CI does the same (`.github/workflows/ci.yml`). Each one signs in, shows Home with artwork, plays a title with moving pictures and sound, joins a Watch Together room, plays a channel, goes back in it and returns to live, starts again without a code, and asks for a new one when the server refuses the old. The steps are in [`smoke/smoke.sh`](smoke/smoke.sh).

- `MPX_LONG_MINUTES=25` plays a film that long instead (`MPX_LONG_OF=channel` for live TV, `MPX_LONG_FILM=<file>` for a real film), and reports every two minutes what could grow or drift: memory, sound, pictures and connections. The _Long console playback_ workflow does that for all three.
- `MPX_LEAVE_TIMES=20` opens and leaves videos that often.

CI also installs the Xbox One app on Windows and uses it ([how](xbox-one/README.md#what-works)). The other consoles have a script in their `scripts` folder that starts their emulator. Those are run by hand.

## Licensing and third-party code

- `packages/mpx-core` and every console HAL are our own C11 code under the MIT license.
- Every console build contains data made from Inter and Noto Sans (CJK, Armenian and Georgian), under the SIL Open Font License 1.1, and the outline of Lucide's Command icon, under the ISC and MIT licenses.
- **Every console app except the Xbox 360's links FFmpeg 7.1.1**: `libavcodec` and `libavutil` with only the H.264, MPEG-2 and AAC decoders, under the LGPL and built without its GPL parts. All of them link it statically.
- **They also link Mbed TLS**: 3.6.3 (Apache-2.0 or GPL-2.0-or-later), or 2.28.10 on the Switch (Apache-2.0). The default Xbox 360 build has neither library.
- **Whoever passes a build on has to pass these on with it**: the license texts, and the sources of FFmpeg and Mbed TLS with their build flags, in the same place as the program. `scripts/licenses.sh xbox-one|gamecube|wii <directory> <directory for the sources>` writes all of that. It takes the versions and flags from the files that do the building. The LGPL also requires that people can link the program again with a changed FFmpeg, which this repository and the container builds make possible.
- CI publishes one console program, `xbox-one-developer-mode`, and `package.ps1` does not make that package without the licenses. The sources are beside the package in the same download.

Each console's own libraries come on top. `licenses.sh` refuses the consoles whose texts nobody has collected yet:

| Console       | Also in the program                                                                                            | `licenses.sh` |
| ------------- | -------------------------------------------------------------------------------------------------------------- | ------------- |
| Xbox One      | Microsoft's C and C++ runtime                                                                                  | Yes           |
| GameCube      | libogc (zlib license, parts BSD) with lwIP (BSD), newlib (mostly BSD)                                          | Yes           |
| Wii           | libogc with lwBT (BSD) and wiiuse (GPL-3.0 with an exception for programs that link it), newlib                | Yes           |
| Dreamcast     | KallistiOS (its own BSD-like license), newlib                                                                  | Not yet       |
| PlayStation 2 | ps2sdk and gsKit (Academic Free License 2.0), newlib                                                           | Not yet       |
| PlayStation 3 | PSL1GHT (MIT), newlib                                                                                          | Not yet       |
| Switch        | libnx (ISC), newlib                                                                                            | Not yet       |
| Xbox          | nxdk: OpenXDK and pbkit (MIT), lwIP (BSD), PDCLib (CC0), parts of LLVM (Apache-2.0 with its exception, or MIT) | Not yet       |
| PlayStation 4 | OpenOrbis startup code and libraries, **GPL-3.0**                                                              | Not yet       |
| PlayStation 5 | ps5-payload-sdk startup code, **GPL-3.0 or later**                                                             | Not yet       |
| Xbox 360      | libxenon (BSD), newlib                                                                                         | Not yet       |

So a PlayStation 4 or 5 build can only be passed on as a whole under the GPL-3.0, with all of its source. Our own code and the libraries above allow that, and all of ours is in this repository. The source itself stays under the MIT license.

- `switch/Containerfile` removes devkitPro's own FFmpeg, which is built with `--enable-gpl`, so that nothing links it by accident.
- **The Xbox is the only console whose C library is PDCLib**, which leaves out some of the standard: its `sscanf` crashes on `%*[`. The PS4 and PS5 use Sony's own, the Xbox One Microsoft's, and all others newlib.
- Both libraries allocate memory, so the rule that nothing calls `malloc` holds for the core and the HALs, not for a finished app.
- `host-sim` links the computer's own FFmpeg and Mbed TLS. It is a test tool and is not shipped.
