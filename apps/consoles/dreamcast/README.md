# Sega Dreamcast Target (KallistiOS)

Console #12: Tier 4 (`640x480`, 480i or VGA 480p) on `packages/mpx-core`, with a 16 MiB main RAM budget and 8 MiB of VRAM.

## Layout

- `dreamcast_pvr.c`: portable `MpxDrawList` to PowerVR2 quad translator. No KallistiOS, so the host suite rasterizes its quads and compares them with `mpx_fb_render.c`.
- `dreamcast_hal.c`: KallistiOS HAL. Submits those quads as one presorted translucent list, polls Maple, streams PCM to the AICA, and uses BSD sockets.
- `main.c`: drives `console_app.h` with the SH-4 timer.
- `patches/`: KallistiOS fixes the image applies (see below).

There is no CPU framebuffer. The PVR has no pixel-accurate scissor, so clipping happens while building quads, and rounded corners are per-row runs with anti-aliased vertex alpha.

## Build and test

```sh
make -C apps/consoles/dreamcast podman-build   # build/multiplex.elf
make -C apps/consoles/dreamcast smoke          # needs the image and bun
bun run test:c                                 # host contract, no toolchain
```

The first `podman-build` downloads the pinned toolchain (about 470 MB). Pass endpoints as on the other consoles, for example `PLEX_SERVER_URL=http://192.168.1.10:32400`.

`smoke` boots the ELF in Flycast 2.6 on a private Xvfb inside the container, never on the host display. It signs in by PIN against `@multiplex/emulate` through the emulated Broadband Adapter, opens Home, Detail and Player with controller input, checks the transcode stops cleanly, and saves screenshots to `build/smoke/`. `MPX_DC_CABLE=0` tests VGA.

## Controls

| Dreamcast           | Action                      |
| ------------------- | --------------------------- |
| D-pad, analog stick | Navigate                    |
| A / B               | Accept / Back               |
| Start or X          | Play / Pause                |
| Y                   | Menu (Watch Together)       |
| L / R triggers      | Seek 10 s in Watch Together |

## Not implemented or not proven

- **Real hardware**: only Flycast has been tested. No disc image is built; load the ELF with `dc-load`.
- **Video decode**: `mpx_dreamcast_hal_open_video_decoder` returns `MPX_ERR_UNSUPPORTED`. HLS is fetched and demuxed, and the player shows the idle backdrop. The v1 MPEG-1 player needed a gateway that v2 does not have.
- **Audio decode**: there is no AAC decoder, so HLS titles are silent. The AICA stream runs, but its output has not been checked by ear.
- **HTTPS**: `ENABLE_TLS=1` accepts an SH-4 Mbed TLS build, but none has been built or tested. Without it `plex.tv` sign-in is unavailable.
- **Token storage**: RAM only. Nothing is written to the VMU.

## KallistiOS fixes

- `kos-tcp-receive-window.patch` (from v1): advertise the window after `recv()`, and use `LAST_ACK` on passive close.
- `kos-tcp-in-order-segments.patch`: drop out-of-order segments instead of appending them at the wrong offset.
- `kos-bba-nowrap-receive.patch`: read frames that cross the end of the 16 KB receive ring correctly. Without it one frame per lap is corrupted and waits for a retransmit.

`mpx_sock_hal.c` also works around two KallistiOS behaviors: `select()` reports ready descriptors on timeout (it uses `poll()`), and every connection gets local port 1024 (it binds a fresh port).
