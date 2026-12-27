# Sega Dreamcast Target (KallistiOS)

Console #12: Tier 4 (`640x480`, 480i or VGA 480p) on `packages/mpx-core`. It signs in to plex.tv over HTTPS, plays Plex transcodes with sound, joins Watch Together, and remembers the sign-in on a VMU.

**Everything here has only run in Flycast 2.6. No physical Dreamcast has been tested.**

## Layout

- `dreamcast_pvr.c`: portable `MpxDrawList` to PowerVR2 quad translator. The host suite rasterizes its quads and compares them with `mpx_fb_render.c`.
- `dreamcast_media.c`: portable FFmpeg decoding of the player's MPEG-TS output.
- `dreamcast_vmu.c`: credential storage in one VMU file, with a portable payload codec.
- `dreamcast_tls.c`, `dreamcast_jitter.h`: Mbed TLS setup and the entropy source with its health checks.
- `dreamcast_hal.c`: KallistiOS HAL for the PVR, Maple, AICA and BSD sockets.
- `main.c`: drives `console_app.h` with the SH-4 timer.
- `patches/`: fixes for KallistiOS and, in `patches/flycast/`, for the test emulator.

There is no CPU framebuffer. The PVR has no pixel-accurate scissor, so clipping happens while building quads, and rounded corners are per-row runs with anti-aliased vertex alpha.

## Build and test

```sh
make -C apps/consoles/dreamcast podman-build   # build/multiplex.elf and build/multiplex.cdi
make -C apps/consoles/dreamcast smoke          # needs the image, bun and openssl
sh apps/consoles/dreamcast/scripts/test-host.sh # decoder, VMU and layout tests
bun run test:c                                 # host contract, no toolchain
```

The first `podman-build` downloads about 470 MB and compiles Mbed TLS 3.6.3, FFmpeg 7.1.1, mkdcdisc and Flycast. All inputs are pinned in `PINS.env`. Pass endpoints as on the other consoles, for example `PLEX_SERVER_URL=http://192.168.1.10:32400`. Load the ELF with `dc-load`, or use the self-booting CDI.

`smoke` runs Flycast on private Xvfb displays inside the container, never on the host display, against `@multiplex/emulate` served over HTTPS and WSS with a throwaway CA. It checks:

1. ELF with an empty VMU: PIN sign-in, server discovery, catalog, JPEG artwork, playback, and a Watch Together room over WSS. Playback must show the test pattern's colors at known pixels, keep moving, and hand audible samples to the AICA.
2. CDI with the same VMU: Home without a PIN. Revoking the token must delete the VMU file and ask for a new PIN.
3. ELF without the test CA: the same server must be refused.

Screenshots and logs go to `build/smoke/`. `MPX_DC_CABLE=0` tests VGA.

## Controls

| Dreamcast           | Action                      |
| ------------------- | --------------------------- |
| D-pad, analog stick | Navigate                    |
| A / B               | Accept / Back               |
| Start or X          | Play / Pause                |
| Y                   | Menu (Watch Together)       |
| L / R triggers      | Seek 10 s in Watch Together |

## Video and audio

- The server is asked for at most `320x240` at 500 kbps. Larger pictures are refused rather than overrunning memory.
- H.264, MPEG-2 and AAC are decoded in software. Compressed segments wait in a 1 MiB queue and are decoded just ahead of the playback position, so no segment is ever expanded into raw frames.
- Pictures are uploaded as PVR `YUV422` textures, double buffered, and fitted at their own aspect ratio.
- When decoding falls behind, it drops deblocking and unreferenced pictures first, then skips to the next keyframe. Audio keeps time.
- Audio is resampled to 48 kHz stereo. Only AAC is decoded; other codecs play silently.

## Memory

Measured in Flycast with 320x240 H.264 (4 reference frames, B-frames) and MPEG-2 with 5.1 audio:

| Main RAM (16 MiB)                            | Bytes     |
| -------------------------------------------- | --------- |
| Program image: code, data and static buffers | 6,130,916 |
| Heap peak: decoders, TLS and KallistiOS      | 3,560,280 |
| Main stack peak, of 65,536 reserved          | 42,344    |
| Free at the worst point                      | 6,955,012 |

| VRAM (8 MiB)                                      | Bytes     |
| ------------------------------------------------- | --------- |
| Free after two 256 KiB video buffers and UI sheet | 4,554,888 |
| Free with every poster loaded                     | 3,636,968 |

These were taken before the Chinese, Japanese and Korean letters were added. The letters add 2,939,996 bytes to the program image and one 128 KiB texture to VRAM. A later run in Flycast, playing the 160x90 test video, had a 9,548,676 byte image, 4,014,084 bytes of RAM free and 3,899,272 bytes of VRAM free.

## Security

- TLS always verifies certificates against `mpx_ca_bundle.h`, and never falls back to cleartext. `MPX_DC_EXTRA_CA_HEADER` adds a CA for emulator tests only.
- Certificates have dates, so **the console clock must be set**. A dead clock battery makes every HTTPS connection fail.
- The Dreamcast has no hardware random generator, and KallistiOS `getentropy()` only mixes the clock with leftover RAM. The seed is hashed from the time 4096 scanlines take on the CPU clock plus sound bus delays, with SP 800-90B style health checks that refuse TLS if the source looks stuck. **How much real entropy a console yields has not been measured.**
- The VMU file is not encrypted: anyone holding the memory card can read the Plex token. Signing out deletes it.

## Known limits

- **Real hardware**: speed, video output, sound, the VMU, burned discs and the Broadband Adapter are all unproven on a console.
- **Decode speed**: by Flycast's cycle counts a noisy 320x240 H.264 frame takes about 31 ms, so 24 fps video shows roughly half its frames. MPEG-2 takes about 11 ms. Flycast does not model cache misses, so a console will be slower.
- **Pauses**: the shared player downloads each HLS segment when the last one ends, and the picture and sound stop until it arrives. Each request also needs a new TLS handshake, about 0.45 s in Flycast, so artwork fills in slowly and blocks input while it does.
- **Without a memory card** the sign-in lasts until power off.

## KallistiOS fixes

- `kos-poll-lock-order.patch`: `poll()` took its own lock and then the socket's, while incoming packets take them the other way round. When both happened at once, the network and the app froze for good.
- `kos-tcp-receive-window.patch` (from v1): advertise the window after `recv()`, and use `LAST_ACK` on passive close.
- `kos-tcp-in-order-segments.patch`: drop out-of-order segments instead of appending them at the wrong offset.
- `kos-bba-nowrap-receive.patch`: read frames that cross the end of the 16 KB receive ring correctly. Without it one frame per lap is corrupted and waits for a retransmit.

`mpx_sock_hal.c` also works around two KallistiOS behaviors: `select()` reports ready descriptors on timeout (it uses `poll()`), and every connection gets local port 1024 (it binds a fresh port).

## Flycast fix

Stock Flycast 2.6 lets its network thread change Broadband Adapter and interrupt state that the CPU thread is using. Under steady HTTPS traffic it crashed or stalled in about one boot in ten. `patches/flycast/bba-receive-on-cpu-thread.patch` hands frames over between the threads instead. It only affects the test image, so **the CDI can still crash in an unpatched Flycast** with the Broadband Adapter enabled.
