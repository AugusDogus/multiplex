# Multiplex Console Suite

All 11 console targets share one pure C11 zero-malloc core (`packages/mpx-core`; GameCube and Wii additionally link third-party decoders and TLS that allocate, see [Licensing](#licensing-and-third-party-code)) and one compiled DTCG token header (`packages/tokens/generated/mpx_tokens.h`). Dreamcast, GameCube, Wii, PS2 and the original Xbox draw `MpxDrawList` with their GPU. The other six draw it on the CPU (see [Drawing speed](#drawing-speed)). Every client talks to Plex directly (no mandatory backend).

> **Current Implementation Status (Honest Contract)**
>
> - **Host-verified today** (`bun run test:c`, `make -C apps/consoles/host-sim run`, `make -C apps/consoles/host-sim test`, live `host-sim --live-server` against `@multiplex/emulate`):
>   - Zero-malloc C11 networking: nonblocking sockets, HTTP/1.1 (chunked, streaming body sinks), RFC 6455 WebSocket, and optional Mbed TLS (3.6 LTS and 4.x via PSA) for `https://` / `wss://`. The host runs Mbed TLS 4.2.0. With no CA override, POSIX builds trust the system CA bundle and non-POSIX builds (`!__unix__ && !__APPLE__`) trust the embedded roots in `mpx_ca_bundle.h` with `MBEDTLS_SSL_VERIFY_REQUIRED`; the non-POSIX path is verified on the host by compiling `console_app.h` + `mpx_tls_mbedtls.c` with `-U__unix__ -U__APPLE__` (`mpx_tls_mbedtls_init` returns `MPX_OK`), not on a console SDK.
>   - Streaming HLS (`start.m3u8` with `waitForSegments=1`, master/media/live playlists, discontinuities) feeding an MPEG-TS demuxer that delivers H.264/AAC PES slices to platform decoders.
>   - Plex auth and catalog: `GET /identity` first with no token, credentials stored per server `machineIdentifier`, `401` clears the stored token and recovers through PIN auth (including a `401` on the final `stopped` `/:/timeline` report; servers found through `/api/v2/resources` are rediscovered after the new PIN), plus `/:/timeline` reporting and explicit transcode teardown (`/video/:/transcode/universal/stop`) on close. Failed stops wait in a 4-slot pending-stop queue in `MpxMediaPlayer`; each entry keeps its own server origin and headers, so stops for several servers are all retried.
>   - Browsing: `mpx_loader.c` fills the interface with at most one blocking request per frame, only for what is asked for or on screen. Lists keep a fixed window of rows (18 on a shelf, 48 in a grid) whatever the library's size, and page with `X-Plex-Container-Start`/`-Size`. `test_mpx_app` walks a 900-title library this way.
>   - Watch Together: choosing it on a title opens the lobby at once. The loader builds the title's `sourceUri` (`server://<machineIdentifier>/com.plexapp.plugins.library/library/metadata/<ratingKey>`), joins the account's room for it (`GET /rooms` on `together.plex.tv`) or creates one (`POST /rooms`), and the runner joins over the SyncPlay WebSocket. Consoles announce themselves as Plex apps do (`userID`, `deviceIdentifier`, `deviceName`), and people are matched by account. A room's advertised endpoint (`syncplayUrl`, or `syncplayHost` + `syncplayPort`) goes through `mpx_plex_resolve_syncplay_url`. With a `plex.tv` auth origin, only TLS hosts under `*.plex.tv` or `*.syncplay.plex.services` are accepted. Otherwise the endpoint must match the configured SyncPlay or auth origin. An untrusted endpoint fails the join. WebSocket connections to live `*.plex.tv` SyncPlay hosts carry no Plex token. Each new room starts SyncPlay arbitration again from `commandId` 0. Local claims carry the room `commandId`; unacknowledged ones roll back when the link drops. Remote `State` drives the media player (hard seek, rate nudge, pause/play) without echo. Live servers send `ignoringOnTheFly` counters with no `commandId`; `mpx_plex_ws_poll_sync` maps them onto the local sync state as acknowledgements, never as command IDs.
>   - `host-sim` decodes real H.264 video and AAC audio with FFmpeg (`libavcodec`), paints the decoded picture into `MPX_DRAW_VIDEO_PLANE`, drains decoded PCM through the same `MpxMediaPlayer` audio path consoles use, and flushes both decoders on HLS seeks.
>   - `make -C apps/consoles/host-sim test`: the real PS4 and Switch HALs run `console_app.h` with Mbed TLS as two clients over HTTPS + WSS (ASan/UBSan), see below.
>   - Host contract tests for all 11 console HALs (strict C11, ASan/UBSan, `nm -u` zero-malloc audit of `packages/mpx-core` and the console HAL objects).
> - **GameCube / Wii** (`gx-common`, built in the `multiplex-devkitppc` image from `gx-common/Containerfile`): GX quads plus a real decode path: the Dreamcast's queued decoder on FFmpeg 7.1.1 (LGPL; H.264, MPEG-2 and AAC only), pictures converted by an 8-stage GX TEV BT.601 combiner, sound through the 48 kHz AI DMA ring. Mbed TLS 3.6.3 with the embedded root CAs in `packages/mpx-core/include/mpx_ca_bundle.h` (`gx_ca_bundle.h` is a thin compatibility shim) for `https://` and Watch Together SyncPlay over `wss://`. PAD/WPAD input, libogc networking (DOL-015 BBA or Wii IOS), tokens on the Slot A memory card (GameCube) or in the NAND (Wii).
> - **Dreamcast** ([`dreamcast/README.md`](dreamcast/README.md)): the same decoder, KallistiOS, PVR quads, tokens on a VMU.
> - **Smoke tests for these three** (`make -C apps/consoles/<gamecube|wii|dreamcast> smoke`): each signs in, shows Home with artwork, plays a title with moving pictures and sound, joins a Watch Together room, plays a channel, goes back in it and returns to live, starts again without a code, and asks for a new one when the server refuses the old. They run in Dolphin 2609 and Flycast 2.6 inside containers, with no window and no sound, and in CI (`.github/workflows/ci.yml`). The GameCube's Broadband Adapter is on a TAP interface there: Dolphin's built-in adapter sends a console with a one-packet TCP window only 4 KB a second. Keep that window. On a real adapter a larger one timed out (`archive/v1-legacy:apps/gamecube/PROGRESS.md`). The steps are in [`smoke/smoke.sh`](smoke/smoke.sh). `MPX_LONG_MINUTES=25` plays a film that long instead (`MPX_LONG_OF=channel` for live TV) and reports every two minutes what could grow or drift: memory, sound, pictures and connections. The _Long console playback_ workflow does that for all three. `MPX_LEAVE_TIMES=20` opens and leaves videos that often. Not proven on real GameCube, Wii or Dreamcast hardware.
> - **Nintendo Switch** (`switch`, built in the `multiplex-devkita64` image): the default build links devkitPro's switch-mbedtls 2.28.10, pinned by the image digest, and a minimal LGPL FFmpeg 7.1.1 with its NEON code, pinned by checksum. H.264, MPEG-2 and AAC are decoded on the CPU into a 1280x720 picture, which fills the handheld screen and is scaled by the system in the dock; sound goes to `audout`, and Joy-Con, Pro Controller and handheld buttons follow Nintendo's own A (confirm) and B (back). The system's `csrng` service is opened before TLS and the app stays offline without it, because switch-mbedtls reports success with an unfilled buffer when that service is closed. Not yet proven on real hardware (see [Video on the Switch](#video-on-the-switch) for estimates).
> - **PlayStation 5** (`ps5`, built in the `multiplex-ps5sdk` image): the default build links Mbed TLS 3.6.3, with entropy from `libSceRandom`, and a minimal FFmpeg 7.1.1 that decodes H.264, MPEG-2 and AAC on the CPU at up to 1080p. It compiles and links in CI's image. In the KytyPS5 emulator it shows Home with the offline demo at 60 frames a second, but has not reached a server. It has never run on a console (see `ps5/README.md`, which also says how to try it on one).
> - **Original Xbox** (`xbox`, built in the `multiplex-nxdk` image): the NV2A draws the interface, from the Dreamcast's quad converter, and samples the decoded picture as a YUY2 texture under it. The default build links Mbed TLS 3.6.3 and a minimal LGPL FFmpeg 7.1.1 with its MMX and SSE code (H.264, MPEG-2 and AAC). It asks the server for at most 480x360 at 1 Mbps, which `xbox/README.md` explains. In xemu 0.8.141 it signs in over HTTPS, browses with the controller, draws Chinese, Japanese and Korean titles, plays on-demand and Live TV at 60 frames a second with sound, seeks, switches audio language and subtitles, watches together with a second client, stays signed in after a restart, and asks again when the sign-in is revoked. It also gets a real code from plex.tv; nobody has approved one there. Not yet run on a real Xbox.
> - **PlayStation 4** ([on your own console](ps4/README.md); `ps4`, built in the `multiplex-openorbis` image, pinned by `ps4/PINS.env`): Mbed TLS 3.6.3 and FFmpeg 7.1.1 (LGPL, H.264, MPEG-2 and AAC) are on by default; `ENABLE_TLS=0` and `ENABLE_CODECS=0` leave them out. Entropy comes from `sceRandomGetRandomNumber` and names from `sceNetResolver`. The CPU draws and decodes, with four helper threads for drawing and one for sound. In shadPS4 it gets a sign-in code from the real `https://plex.tv`, and against `@multiplex/emulate` it signs in, browses with the controller and plays 720p H.264 at 24 fps, every picture shown and the screen at 60 frames a second, with unbroken sound (the emulator's output is muted). Films start at 720p (`MPX_CONSOLE_STEADY_HEIGHT`), because one core decodes and 1080p leaves it little time; 1080p can be picked. Not run on a console.
> - **PlayStation 3** ([on your own console](ps3/README.md); `ps3`, built in the `multiplex-ps3dev` image, pinned by digest and `ps3/PINS.env`): the same Mbed TLS and FFmpeg versions, with AltiVec decoding, also on by default. Entropy comes from the system's generator (syscall 865) and frame times from the timebase. The PPU draws in main memory and copies the frame to the RSX; sound has its own thread. In RPCS3, against `@multiplex/emulate`, it signs in, browses at 60 frames a second and plays 720p H.264 at 24 fps, showing every picture with the controls shown or hidden, with unbroken sound (the output is muted). RPCS3 does not run at the speed of a real Cell, which by [an estimate](#video-on-the-ps3) is too slow for 720p, so films start at 480p (`MPX_CONSOLE_STEADY_HEIGHT`); 720p can be picked. Not run on a console.
> - **PlayStation 2** ([on your own console](ps2/README.md); `ps2`, built in the `multiplex-ps2dev` image, pinned by digest and `ps2/PINS.env`): the same Mbed TLS and FFmpeg versions, also on by default. The console has no random generator, so keys come from the jitter between scanlines and the processor clock, and starting TLS fails if that looks stuck. The server is asked for at most 256x192 at 300 kbps, which is 256x144 for a widescreen film, and the quality menu offers 192x144 at 200 kbps for a slow network. The EE decodes H.264 in software. The GS draws the interface from the Dreamcast's quad converter (`ps2_gs.c`) and scales the film under it. A page that has not changed is not built again, and under a film it is sent again as it is. In PCSX2, against `@multiplex/emulate`, it signs in, browses at 60 frames a second and plays a real film at 24 fps in real time: 17 ms to decode a 256x144 picture, about 23 of the 24 pictures shown each second, with the controls up or hidden, and unbroken sound. The sign-in is kept on the first formatted memory card, in two copies, so that pulling the card out during a save loses nothing. A card is never formatted. PCSX2 does not model the processor's cache misses. By the estimate of `host-sim/estimate` a real console needs 22 ms for that picture, and 37 ms at 320x180, which is why it asks for no more. Not run on one.
> - **Other 2 consoles** (Xbox 360, Xbox One / One X): every entry point runs the shared live runner (`console_app.h`) over `mpx_sock_hal`, with optional Mbed TLS (`ENABLE_TLS=1`, or `-DMPX_ENABLE_TLS=ON` for Xbox One). That TLS path is verified only on the Linux host (Mbed TLS 4.2.0) and in the 2-client HTTPS/WSS SyncPlay suite with the PS4 and Switch HALs built in host-contract mode. Every HAL wires target SDK network bring-up and a target entropy source for WebSocket nonces, and POSIX-filesystem consoles persist tokens to disk. Xbox 360 compiles in its `podman-build` image (without TLS), but CI leaves it out because its compiler takes too long to build there. Xbox One is a UWP app with Mbed TLS, the shared FFmpeg decoder and Direct3D 11 that CI builds on Windows and packages for Developer Mode. CI also installs it there and signs in, plays, seeks, changes quality, joins a room and tunes Live TV over HTTPS and WSS (`xbox-one/README.md`); it has not run on a console. CI builds PS2, PS3, PS4, PS5, Switch and Xbox in those images. None is proven on hardware. No controller or playback test is on record for any of them. Xbox 360 starts in the Xenon emulator and stops in libxenon's video setup (`xbox360/README.md`). Every HAL reads its controller in a target build; host contract builds return `MPX_ERR_UNSUPPORTED`. Hardware video decode (IPU, NVDEC, libSceVideodec, Direct3D 11) remains unimplemented.

## The interface

One C11 interface follows [`spec/design/tv.md`](../../spec/design/tv.md) on every console. `MpxAppConfig.pad` picks the button symbols. It lives in `packages/mpx-core` and never touches the network:

| File                                                                                               | Holds                                                                   |
| -------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| `mpx_app.h`, `mpx_app.c`                                                                           | State, input, playback and room state, the offline catalog              |
| `mpx_nav.c`                                                                                        | Lists, page stack and focus restore, menu, item actions                 |
| `mpx_panel.c`                                                                                      | Side panel: options, pickers, player settings                           |
| `mpx_touch.c`                                                                                      | Taps, holds and swipes on a touch screen, turned into focus and buttons |
| `mpx_draw_ui.c`, `mpx_ui.h`                                                                        | Frame, tiles, shelves, ambient artwork, button hints                    |
| `mpx_page_*.c`                                                                                     | One file per page                                                       |
| `mpx_page_idle.c`                                                                                  | Dims what is left alone, unless `MpxConsoleHooks.system_dims`           |
| `mpx_hangul.c`                                                                                     | Puts Korean letters together as they are typed                          |
| `mpx_cjk.c`                                                                                        | Letters of other scripts, line breaking                                 |
| `mpx_loader.c`                                                                                     | Fills the state from Plex                                               |
| `mpx_plex.c`, `mpx_plex_items.c`, `_live.c`, `_info.c`, `_playlists.c`, `_filters.c`, `_account.c` | Requests and parsing                                                    |

`sources.mk` lists them for every console Makefile. Artwork is asked for while drawing and uploaded one picture per frame; a HAL needs `MPX_ART_POOL_SD`, `_HD` or `_FHD` bytes of texture memory (`mpx_fb_render.h`). Backdrops are 960x540 at 1080p, 640x360 at 720p and 240x136 on SD. Title logos are PNGs with a clear background (`mpx_png.c`), at 720p and 1080p only. A console that defines a smaller `MPX_ART_RGBA_BYTES` also gets a 64 KB answer buffer instead of 256 KB.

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

Not offered on consoles: downloads.

## Photos

A photo library is one list of albums, photos and home videos. A video opens and plays like a film. A photo opens as large as the screen, and Left and Right go through the list it was opened from (`mpx_page_photo.c`). The server is asked for all of it as a JPEG of 1920x1080, 1280x720, or 504x378 on SD consoles, whose textures are small: it is decoded from the top in strips, each in the buffer other artwork uses, and those are cut into tiles of 252x64 on SD (`console_artwork.h`). One photo is in memory at a time. Photos do not show on Home or in search.

## Music

A song comes from `/music/:/transcode/universal` as stereo AAC in MPEG-TS, up to 256 kbps, with no video in it. That is what every decoder here takes already, and none opens a video decoder for it. It uses the player's own state (`player_*` in `mpx_app.h`) with `music_on` set, so a video and a song never play at once. A server lists a track a second at a time, however long it is: 3 MB for a day. So the player reads that list 4 KB at a time with `Range`, about once a minute. For a jump it works out where a second should be, reads there, and corrects itself by the number the part it finds is named by. A list that is not like that is read in order. A track of twenty minutes or more keeps its place and shows its chapters, for books and mixes.

`mpx_page_music.c` holds the queue, which is the list a song was chosen in, and its pages.

A console that draws with its CPU has about 128 ms of sound ahead of a frame that takes long. On a GameCube in Dolphin browsing never interrupts the music. On real hardware that has not been tried.

## Playing faster or slower

Films, episodes and long tracks play at 0.5x to 2x. `mpx_stretch.c` keeps the pitch (WSOLA: pieces of 20 ms, each placed where it fits the one before best) and always hands a console 48 frames for each real millisecond, so its sound queue never notices. A room's nudge of a few hundredths does not go through it.

At a higher speed there are more pictures to decode. When a quarter of them go by unseen, the decoder leaves out the ones no other needs, and after that every B picture. What is left comes evenly, and the sound never waits for it. In emulators, with film-like 24 fps video at the size each console asks for:

| Console               | Stretching sound | Pictures shown a second at 1x, 1.25x, 1.5x and 2x |
| --------------------- | ---------------- | ------------------------------------------------- |
| GameCube (Dolphin)    | 2% of the CPU    | 22, 25, 18, 15                                    |
| PlayStation 2 (PCSX2) | 3% of the CPU    | 22, 19, 13, 16                                    |
| Dreamcast (Flycast)   | 5% of the CPU    | 10, 8, 9, 10                                      |

These emulators do not model cache misses, so a console will be slower. The Dreamcast row is of a clip that is hard for it at 1x as well.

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
| Xbox          | 0.03       | 64                  | 38                       | 29    | 42                 |
| PS3           | 0.02       | 49                  | 42                       | 11    | 17                 |
| Xbox 360      | 0.02       | 51                  | 44                       | 13    | 19                 |
| Switch        | 0.02       | 38                  | 32                       | 9     | 13                 |
| PS4, Xbox One | 0.02       | 86                  | 49                       | 24    | 33                 |
| PS5           | 0.01       | 23                  | 13                       | 7     | 9                  |

On PS2 the processor only lists what the GS draws. With the same assumptions a page that changes costs it 3 ms on Home, 4 in a library, 2 in the player and 22 on a title page with its round faces.

The slowest focus frame is one that changes the whole page: a new backdrop on Home, or a library that scrolls. At 1080p a new backdrop fades in, so each frame of the fade costs that much. Xbox One has nearly the PS4's CPU, 9% faster, and was not estimated on its own.

### Video on the Switch

The Switch decodes on the CPU. FFmpeg uses three threads, one on each core an app may use, at the lowest priority, so the interface and its drawing always go first.

These are estimates too, made the same way as above: FFmpeg with the Switch's settings, decoding 11 seconds of an open film (Tears of Steel) as Plex would send it. Milliseconds a picture takes on one core:

| Quality          | Average | One picture in 20 takes over | Slowest |
| ---------------- | ------- | ---------------------------- | ------- |
| 720p at 4 Mbps   | 30      | 40                           | 58      |
| 720p at 2 Mbps   | 25      | 30                           | 43      |
| 480p at 1.5 Mbps | 12      | 17                           | 34      |

Drawing adds about 9 ms, or 13 with the controls showing. Three cores have 125 ms for each picture of a 24 fps film, so 720p at 4 Mbps needs about a third of them. Were everything twice as slow as estimated, it would still fit at 24 and 30 fps. That is why 720p at 4 Mbps stays the default.

At 60 fps there are only 50 ms, and 720p needs most of them. 480p is the choice there, such as for some live channels. Nothing makes that choice on its own yet.

**The hardware decoder** (NVDEC) would leave the CPU nearly idle and make 1080p possible in the dock. It is reachable from homebrew: averne's [`nvtegra` branch of FFmpeg](https://github.com/averne/FFmpeg/tree/nvtegra) decodes H.264 with it on the Switch. Its files are under the GPL, though, and this app is built without GPL code. What it would take:

1. Decide on the licence: accept the GPL for the Switch app, or write our own from NVIDIA's [published class headers](https://github.com/NVIDIA/open-gpu-doc/tree/master/classes/video) (MIT).
2. Decode one stream into the decoder's memory: the channel, its buffers, and the picture setup for H.264. The `nvtegra` files for this are about 65 KB of source.
3. Show it. Its pictures are in tiles, so the graphics chip has to scale them and lay the controls over them, which the format `MPX_FB_PIX_ABGR8888_OVER_VIDEO` is made for. This also needs a small GPU output in `switch_hal.c`, where there is none today.
4. Fall back to the CPU for what the chip refuses.

### Video on the PS3

The PS3 decodes and draws on one thread of the PPU. Estimated the same way, with its own FFmpeg settings and 5 seconds of the same film, in milliseconds a picture:

| Quality          | Average | One picture in 20 takes over | Slowest |
| ---------------- | ------- | ---------------------------- | ------- |
| 720p at 4 Mbps   | 35      | 57                           | 70      |
| 720p at 2 Mbps   | 28      | 44                           | 60      |
| 480p at 1.5 Mbps | 14      | 25                           | 36      |

Drawing adds about 11 ms, or 17 with the controls showing, and a picture of a 24 fps film lasts 41.7 ms. 720p at 4 Mbps does not fit, 720p at 2 Mbps only just, and 480p does with time to spare. That is why films start at 480p. RPCS3 is no guide here: on a desktop computer it decodes 720p at 4 Mbps in 12 ms a picture.

## Shared Console Runner (`console_app.h`)

`mpx_console_app_run(hal, player, net_ctx, cfg, server_url_opt)` is a header-only, zero-malloc loop used by every console. GameCube and Wii drive `mpx_console_app_start`/`_frame` from `gx_app.c`, Dreamcast from its own `main.c`, with `MpxConsoleHooks` for their decoders. Tests drive several clients the same way.

1. `mpx_app_init`. With `MPX_ENABLE_TLS`, `mpx_tls_mbedtls_init` attaches Mbed TLS to `net_ctx->tls_ops` before any request (system CA bundle by default; on POSIX hosts `MPX_CONSOLE_CA_PEM` or `MPX_CONSOLE_CA_FILE` replaces it for local testing). Then `mpx_plex_init` with endpoints from `server_url_opt` or the compile-time `MPX_PLEX_SERVER_URL`, `MPX_PLEX_AUTH_URL` (default `https://plex.tv`), `MPX_PLEX_TOGETHER_URL` (default `https://together.plex.tv`), and `MPX_PLEX_SYNCPLAY_URL` (default `https://syncplay.plex.tv`). Defining a custom `MPX_PLEX_AUTH_URL` selects local emulator mode: Together and SyncPlay then default to that same origin. On POSIX targets environment variables of the same names override the last three at runtime.
2. `mpx_plex_check_identity` (no token sent), then `mpx_plex_load_token` for that server, then the libraries. A missing token or `MPX_ERR_UNAUTHORIZED` shows the PIN page (`mpx_plex_pin_request`, polled every second). Without a server URL it authenticates by PIN and calls `mpx_plex_discover_server`. A failed poll or a server error keeps the PIN page and tries again.
   - The server in use is stored with its address, its machine identifier, its name and who is signed in (`last_server`), so the next boot takes up the sign-in before anything has answered. It shows a spinner that names both, and after a failed try or six seconds a card (`mpx_page_reach.c`) with the reason, Try Again, Choose Server and Sign Out. The runner tries by itself after 3 s, then twice as long each time up to a minute: the stored address first, asked who it is without a token, then plex.tv for another address of the same machine. Only a `401` or Sign Out gives the sign-in up. A console that brings its network up beside the interface says when it is there through `MpxConsoleHooks.network_up`.
3. Falls back to `mpx_app_seed_demo` only when nobody is signed in and the server is unreachable, and looks for it again every 10 seconds while the demo stays usable.
4. Each frame: input, `mpx_app_tick`, media (with `/:/timeline` every 10 s), Watch Together, one loader step, one picture, render, and `MPX_PERF` JSON every 60 frames. While a request waits, the idle hook in `mpx_sock_hal` keeps the interface running (`MpxConsoleWait`): it draws, takes presses at once, and plays on through the segment that is buffered. Leaving a page cancels what was loading for it, and Back calls off a tune or an opening title. Changes to the account or a room queue presses instead, in order, until the answer is in. Frame times come from `mpx_console_now_us()`: `clock_gettime(CLOCK_MONOTONIC)` on POSIX targets (host, Switch, PS4, PS5, Xbox 360), the timebase on PS3, `QueryPerformanceCounter` on Xbox One, the CPU's cycle counter on Xbox, and the system timer on PS2. Player steps are capped at 250 ms after a stall.
5. Playback asks the transcoder for `/decision` with the same session and query before every start, declares stereo AAC in H.264 MPEG-TS, and starts a new transcode for a seek the running one cannot reach quickly. A channel begins three segments from the server's newest, skips back as far as the server's playlist and forward to as near live as it has been playing, and says how far behind live it is after a skip or a pause. Held triggers scrub, faster the longer they are held. An episode that ends is followed by the next one, across seasons.
6. SyncPlay: local pause/play/seek become claims with the room's next `commandId`, so the room accepts them and the echo is ignored. A remote `State` is measured against the player position and applied to the media player (`HARD_SEEK`: `seek_ms` + rate 1000; `SOFT_NUDGE`: `set_rate_milli`; pause/play), and is never echoed back.
7. A `401` from playback start, an HLS fetch, `/:/timeline` (including the final `stopped` report), or `/rooms` closes the media, clears the token, and returns to PIN auth (`authenticated = false`, fresh PIN). When the server came from `/api/v2/resources`, discovery runs again after the PIN so a shared PMS's resource `accessToken` is refreshed. Leaving the player reports `stopped` and closes the transcode. Queued transcode stops are retried every 5 s while any slot is pending, and once more on exit.

Pass endpoints at build time, for example `make -C apps/consoles/ps4 PLEX_SERVER_URL=http://192.168.1.10:32400` (CMake: `-DPLEX_SERVER_URL=...`). Add TLS with `make -C apps/consoles/ps4 ENABLE_TLS=1 MBEDTLS_CFLAGS=-I<include> MBEDTLS_LIBS='-L<lib> -lmbedtls -lmbedx509 -lmbedcrypto'` (CMake: `-DMPX_ENABLE_TLS=ON` with the `MbedTLS` package). Define `MPX_CONSOLE_APP_MAX_FRAMES` to bound the loop for host smoke tests.

## 11-Console Target Matrix

| #   | Console                                          | Tier & Target Video                        | RAM Budget                | SDK / Toolchain                                                                           | Network bring-up / entropy / token storage                                                                   | Not yet implemented or proven                                                 | Build Command                                                                 | Emulator / Hardware Target                                              |
| --- | ------------------------------------------------ | ------------------------------------------ | ------------------------- | ----------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------ | ----------------------------------------------------------------------------- | ----------------------------------------------------------------------------- | ----------------------------------------------------------------------- |
| 1   | **Nintendo GameCube** (`apps/consoles/gamecube`) | Tier 4 (`640x480`, 480i/480p, 7.5% safe)   | 24 MiB MEM1               | `devkitPPC` + `libogc` + Mbed TLS 3.6.3 + FFmpeg 7.1.1 (LGPL)                             | libbba DHCP / CTR_DRBG over tick and VI-line jitter / Slot A memory card (RAM fallback)                      | Real-hardware validation (Dolphin only so far)                                | `make -C apps/consoles/gamecube podman-build`                                 | Dolphin 2609 Built-In BBA or `pasta` TAP + DOL-001/DOL-015 BBA          |
| 2   | **Nintendo Wii** (`apps/consoles/wii`)           | Tier 4 (`640x480`, 480i/480p, 7.5% safe)   | 88 MiB (MEM1+MEM2)        | `devkitPPC` + `libogc` + `wiiuse` + Mbed TLS 3.6.3 + FFmpeg 7.1.1 (LGPL)                  | IOS `net_init` / CTR_DRBG over tick and VI-line jitter / NAND                                                | Real-hardware validation (Dolphin only so far)                                | `make -C apps/consoles/wii podman-build`                                      | Dolphin 2609 Wii (`scripts/launch-dolphin-wii.sh`) + Homebrew Channel   |
| 3   | **PlayStation 2** (`apps/consoles/ps2`)          | Tier 4 (`640x480`, 480i/480p, 7.5% safe)   | 32 MiB EE + 4 MiB GS VRAM | `ps2dev` (`ee-gcc`) + `ps2sdk` + `ps2ip` + Mbed TLS 3.6.3 + FFmpeg 7.1.1 (LGPL)           | `NetManInit` + `ps2ipInit` + DHCP / scanline jitter / memory card in either slot (RAM fallback)              | IPU decode, real-hardware validation                                          | `make -C apps/consoles/ps2 podman-build`                                      | Headless PCSX2 (`scripts/smoke-pcsx2-headless.sh`) + FMCB/LAN           |
| 4   | **Original Xbox** (`apps/consoles/xbox`)         | Tier 4 (`640x480`, 480p/480i, 7.5% safe)   | 64 MiB unified            | `nxdk` + `pbkit` + lwIP + Mbed TLS 3.6.3 + FFmpeg 7.1.1 (LGPL)                            | `nxNetInit(NULL)` (dashboard settings or DHCP) / CTR_DRBG over ACPI timer jitter / `E:\UDATA` (RAM fallback) | Real-hardware validation (xemu only so far)                                   | `make -C apps/consoles/xbox podman-build`                                     | Headless xemu (`scripts/smoke-xemu-headless.sh`) + XBE                  |
| 5   | **PlayStation 3** (`apps/consoles/ps3`)          | Tier 3 (`1280x720`) / Tier 2 (`1920x1080`) | 256 MiB XDR + 256 MiB RSX | `PSL1GHT` (`powerpc64-ps3-elf-gcc`) + `sys_net` + Mbed TLS 3.6.3 + FFmpeg 7.1.1 (LGPL)    | `netInitialize` / syscall 865 / `/dev_hdd0/data/multiplex` (RAM fallback)                                    | RSX drawing, SPU decode, real-hardware validation                             | `make -C apps/consoles/ps3 podman-build`                                      | RPCS3 (`scripts/smoke-rpcs3.sh`) + CFW/HEN                              |
| 6   | **Xbox 360** (`apps/consoles/xbox360`)           | Tier 3 (`1280x720`, 5% safe)               | 512 MiB unified           | Free60 `libxenon` (GCC 16.2) + its raw lwIP 1.4.1 (+ Mbed TLS with `ENABLE_TLS=1`)        | `network_init` (DHCP), sockets and DNS in `x360_sockets.c` / PPU timebase splitmix64 / RAM                   | A run past video setup, HTTPS in the default build, video decode, GPU drawing | `make -C apps/consoles/xbox360 podman-build`                                  | XeLL on RGH/JTAG (see `xbox360/README.md`)                              |
| 7   | **Nintendo Switch** (`apps/consoles/switch`)     | Tier 3 (`1280x720`, scaled in the dock)    | 4 GiB (1 GiB app cap)     | `devkitA64` + `libnx` + switch-mbedtls 2.28.10 + FFmpeg 7.1.1 (LGPL)                      | `socketInitializeDefault` / `csrng` (TLS), `randomGet` (nonces) / `sdmc:/switch/multiplex` (RAM fallback)    | Real-hardware validation, NVDEC decode, 1080p in the dock                     | `make -C apps/consoles/switch podman-build`                                   | Ryubing 1.4.0, no keys (`scripts/smoke-ryujinx.sh`) + Atmosphere NRO    |
| 8   | **PlayStation 4** (`apps/consoles/ps4`)          | Tier 2 (`1920x1080@60`, 5% safe)           | 8 GiB (2 GiB app cap)     | OpenOrbis PS4 Toolchain (`clang` + `lld`) + Mbed TLS 3.6.3 + FFmpeg 7.1.1 (LGPL)          | `sceNetInit` + `sceNetResolver` / `sceRandom` / `/data/multiplex` (RAM fallback)                             | GPU drawing, `libSceVideodec`, real-hardware validation                       | `make -C apps/consoles/ps4 podman-build`                                      | shadPS4 (`scripts/smoke-shadps4.sh`) + fPKG                             |
| 9   | **PlayStation 5** (`apps/consoles/ps5`)          | Tier 2 (`1920x1080`)                       | 16 GiB (4 GiB app cap)    | `ps5-payload-dev/sdk` + FreeBSD POSIX + Mbed TLS 3.6.3 + FFmpeg 7.1.1 (LGPL)              | host process sockets (no bring-up) / `libSceRandom` / `/data/multiplex` (RAM fallback)                       | Any run on hardware or in an emulator, GPU submission, `libSceVideodec2`, HDR | `make -C apps/consoles/ps5 podman-build`                                      | PS5 `elfldr` LAN deploy                                                 |
| 10  | **Xbox One** (`apps/consoles/xbox-one`)          | Tier 2 (`1920x1080@60` SDR, 5% safe)       | 8 GiB (5 GiB Dev Mode)    | UWP: C++/WinRT, Direct3D 11, XAudio2 + FFmpeg 7.1.1, Mbed TLS 3.6.3 (`-DMPX_XBOX_UWP=ON`) | Winsock `WSAStartup` / `BCryptGenRandom` / `LocalState` (RAM fallback)                                       | Any run on a console, hardware video decode                                   | `cmake -S apps/consoles/xbox-one -B build -A x64 -DMPX_XBOX_UWP=ON` (Windows) | Retail Dev Mode via Xbox Device Portal (`deploy-xbox-device-portal.sh`) |
| 11  | **Xbox One X** (`apps/consoles/xbox-one`)        | Tier 2 (`1080p` UI / `4K60 HDR10` video)   | 12 GiB (9 GiB Dev Mode)   | The Xbox One package, which finds out which model it is on                                | As Xbox One                                                                                                  | As Xbox One, and 4K HDR10                                                     | As Xbox One                                                                   | Retail Dev Mode via Xbox Device Portal (`deploy-xbox-device-portal.sh`) |

The counter-seeded splitmix64 sources only feed WebSocket handshake nonces and frame masks. TLS draws from its own (PSA) entropy configuration. "SDK build" means the target toolchain build has not been compiled here; the host-contract builds of every HAL and `main.c` are compiled under strict C11.

## Controllers with one pair of shoulder buttons

GameCube, Dreamcast and the Wii Remote have one pair, so it does both jobs: a press skips at once, and holding it scrubs, faster the longer it is held.

| Wii            | Remote                | Remote sideways       | Classic Controller |
| -------------- | --------------------- | --------------------- | ------------------ |
| Accept / Back  | A / B                 | 2 / 1                 | a / b              |
| Skip and scrub | - / + (hold to scrub) | - / + (hold to scrub) | L / R, ZL / ZR     |
| Options        | HOME                  | HOME                  | HOME               |
| Play / Pause   | A in the player       | 2 in the player       | +                  |

Pressing 1 or 2 turns the Remote on its side, and A or B turns it back. The Nunchuk's stick moves like the control pad. A GameCube controller works too, and the hints on screen follow the controller in use.

Pointing the Remote at the screen moves focus to what is under the pointer, and A presses what is lit up. Tabs, letters, the seek bar and a tile that is cut off do nothing until A is pressed on them. Holding the pointer past an edge of the page, or on a tile that is cut off, moves on one step every 0.65 seconds. The pointer never argues with the control pad: a direction hides it, focus only follows it while it moves, and it takes a deliberate swing to bring it back, a wider one during a film. It also hides when the Remote is put down or points away.

## Host Verification Oracle & 480i Degradation Gate

```sh
# 1. Core ASan+UBSan conformance, zero-malloc audits, net/player tests & all 11 HAL contract checks
bun run test:c

# 2. Host reference renderer (Tier 4 640x480, Tier 3 1280x720, Tier 2 1920x1080) + automated 480i gate
make -C apps/consoles/host-sim run

# 3. Two consoles (PS4 + Switch HALs via console_app.h) over HTTPS + WSS, ASan/UBSan
make -C apps/consoles/host-sim test

# 4. Live: real H.264 + AAC decode against the emulator (or a real PMS)
bun run emulate   # prints the listening URL
apps/consoles/host-sim/build/mpx-host-sim --out-dir /tmp/mpx-live \
  --live-server http://127.0.0.1:32401 --auto-approve-emulate
```

`host-sim` builds with `libavcodec`/`libavutil` (required) and links `mpx_tls_mbedtls.c` with `-DMPX_ENABLE_TLS` when `pkg-config` finds Mbed TLS. Output PNGs go to `--out-dir <dir>` or a positional `<out_dir>` (default `./out`, created if missing).

Without a server `host-sim` draws 109 fixed scenes at each tier, and at Tier 4 for a 16:9 TV too (`scenes.c`), among them long titles, accents, pages in Japanese, Chinese, Korean, Vietnamese, Russian, Greek, Georgian and Armenian, missing artwork, empty and loading pages, and a season of 214 episodes. With `--live-server` it runs the real `console_app.h` runner and drives it with button presses only (`live_tour.c`): sign-in, Home, a library to its last row, a title, a season, search, Live TV, playback, settings and Watch Together, checking each page and photographing it. Playback decodes H.264 and AAC with FFmpeg and fails without pictures and sound. Against a real server, `--token-file` and `--account-token-file` read tokens from private files, `--no-play` only browses, and Live TV is never tuned.

`make -C apps/consoles/host-sim test` builds `host-sim/test_console_sync.c` with the real PS4 and Switch HALs, `console_app.h`, `mpx_tls_mbedtls.c` (`-DMPX_ENABLE_TLS`) and ASan/UBSan. `test-console-sync.sh` starts `@multiplex/emulate` on an ephemeral port behind an OpenSSL TLS proxy with a throwaway CA and `127.0.0.1` certificate (passed to the clients as `MPX_CONSOLE_CA_FILE`). Four independent groups use only `https://`, `wss://` and button presses, and run side by side with `make -j`:

- `watch`: PIN auth, discovery and Home on both consoles. The PS4 creates a room for movie `102` past a decoy room for `101`, the Switch finds it, and they stay together through pause, skips (`HARD_SEEK`), 180 ms of drift (`SOFT_NUDGE`), a failed send, a failed connect and a lost claim. A dropped transcode stop is retried until `activeTranscodes` is `0`.
- `rooms`: a fresh room starts again at `commandId` 0, readiness follows the buffer, a room without an endpoint uses the configured SyncPlay origin, and a room replaced while it is being watched is found again.
- `recovery`: a token refused during playback, or on the final `stopped` report, leads to a new PIN, rediscovery and clean playback. A saved sign-in finds a server that has moved without a PIN.
- `library`: unpin and re-pin a library, resume from Continue Watching, skip intro and credits, Mark Unwatched and Remove from Continue Watching.

It also runs `test_journeys.c`: 27 journeys, with the controller, a finger or both, through the same runner, each against its own `journey-server.ts`, which wraps the emulator and can answer 700 ms late, hold 2,000 movies, go away and come back, or refuse a token. Presses land while requests are running, and every press must show something, and no frame may be late, within 500 ms: sooner than any answer. `make journey-live` runs one; `MEASURE=1` prints the times without failing on slow ones. They cover first start, browsing, title logos, filters, playlists and collections, playing, episodes, chapters and a video that breaks off, Back from everywhere, search, Live TV with two DVRs, a room, a Russian and a Korean title typed in their own letters, a server that goes away, and a revoked sign-in. The eight `reach-` ones start with a saved sign-in and a server that is off, slow, moved, failing or without a network, or that refuses it.

Requires `bun`, `openssl`, Mbed TLS and OpenSSL development files.

The automated Tier 4 480i Degradation Gate enforces:

1. **Zero overscan pixels** outside the `7.5%` title-safe rect (`x in [24, 616)`, `y in [18, 462)` -> `592x444`).
2. **Zero 1px isolated horizontal hairlines** across the entire `640x480` framebuffer (interlace flicker detector).
3. **WCAG 2.1 contrast ratio >= 4.5:1** for every rendered glyph run and focus border.

Every tier also fails a scene for a text or icon that loses ink at any edge, comes within 4 px of another, or has a thin line through it.

The atlas draws Latin letters with their accents, and outlines draw other scripts (above). Emoji are left out, and a script nobody has shows a box. Chinese, Japanese and Korean may differ by 112 of 255 from both neighbouring lines at 480i, where other letters may by 24: characters with a dozen strokes in twenty lines would otherwise turn grey.

## Salvaged Hardware Engineering

- `apps/consoles/gx-common/patches/`: All 19 proven `libogc2` DOL-015 BBA/lwIP, Dolphin 2606 TAP backpressure, and `passt` small-window TCP patches salvaged from `archive/v1-legacy`.
- `apps/consoles/gx-common/mbedtls_gx_config.h`: Hardened Mbed TLS 3.6 minimal client profile (TLS 1.2 + streaming X.509 CA callback, zero host FS/server bloat).
- `apps/consoles/ps2/PINS.env` & `apps/consoles/xbox/PINS.env`: Reproducible `ps2dev`, `PCSX2`, `nxdk`, and `xemu` pins salvaged from the `ps2` and `xbox` branches.

## Licensing and Third-Party Code

- `packages/mpx-core` and all console HALs are clean-room MIT C11. The zero-malloc guarantee (and the `nm -u` audit in `bun run test:c`) covers `packages/mpx-core` and the console HAL objects only.
- `host-sim` links the system FFmpeg (`libavcodec`/`libavutil`) and, when found, Mbed TLS. It is a host verification tool and is not distributed.
- **GameCube and Wii DOLs and the Dreamcast image statically link** minimal LGPL FFmpeg 7.1.1 (`libavcodec` + `libavutil`, H.264, MPEG-2 and AAC decoders only, built without GPL components) and Mbed TLS 3.6.3 (Apache-2.0, dual-licensed GPL-2.0-or-later). These libraries allocate from the C library's heap, so the zero-malloc guarantee does not extend to the linked program.
- FFmpeg's LGPL requires that users can relink a distributed program against a modified FFmpeg. The open source and the `Containerfile` builds satisfy that; ship or offer the FFmpeg and Mbed TLS sources with their build flags and the license texts.
- Every console build contains data made from Inter and Noto Sans CJK (SIL OFL 1.1). Ship the license texts in `packages/mpx-core/fonts` with it.
- **The Switch NRO statically links** a minimal LGPL FFmpeg 7.1.1 (H.264, MPEG-2 and AAC decoders only) and switch-mbedtls 2.28.10 (Apache-2.0). It carries no GPL terms: `switch/Containerfile` removes devkitPro's own FFmpeg, which is built with `--enable-gpl`. The LGPL requires that users can relink the NRO against a modified FFmpeg; this repository and the `Containerfile` allow that. `ENABLE_CODECS=0` builds it without FFmpeg.
- **The PS5 ELF statically links** a minimal LGPL FFmpeg 7.1.1 (H.264, MPEG-2 and AAC decoders only) and Mbed TLS 3.6.3 (Apache-2.0), on the same terms. `ENABLE_CODECS=0` builds it without FFmpeg.
- **The Xbox XBE statically links** a minimal LGPL FFmpeg 7.1.1 (H.264, MPEG-2 and AAC decoders only) and Mbed TLS 3.6.3 (Apache-2.0), on the same terms. `ENABLE_CODECS=0` builds it without FFmpeg.
- **The PS4 eboot.bin statically links** a minimal LGPL FFmpeg 7.1.1 (H.264, MPEG-2 and AAC decoders only) and Mbed TLS 3.6.3 (Apache-2.0), on the same terms. `ENABLE_CODECS=0` builds it without FFmpeg.
- **The PS3 ELF statically links** a minimal LGPL FFmpeg 7.1.1 (H.264, MPEG-2 and AAC decoders only) and Mbed TLS 3.6.3 (Apache-2.0), on the same terms. `ENABLE_CODECS=0` builds it without FFmpeg.
- **The PS2 ELF statically links** a minimal LGPL FFmpeg 7.1.1 (H.264, MPEG-2 and AAC decoders only) and Mbed TLS 3.6.3 (Apache-2.0), on the same terms. `ENABLE_CODECS=0` builds it without FFmpeg.
- The other 2 console targets do not link FFmpeg; their decoders stay behind function-pointer decode hooks. Mbed TLS is linked only with `ENABLE_TLS=1` (`-DMPX_ENABLE_TLS=ON`).
