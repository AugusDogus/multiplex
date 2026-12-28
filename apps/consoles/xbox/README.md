# Original Xbox

`make -C apps/consoles/xbox podman-build` builds the image and `Multiplex.iso` (and `bin/default.xbe`). The image holds nxdk, Mbed TLS 3.6.3 and a minimal LGPL FFmpeg 7.1.1, each pinned in `PINS.env`. `ENABLE_TLS=0` and `ENABLE_CODECS=0` leave one out.

## What it can play

The Xbox has a 733 MHz Pentium III with SSE but no SSE2, and 64 MB of memory for everything. Its GPU has no video decoder, so the CPU decodes and the GPU scales, converts colours and blends the interface over the picture.

These are instructions per frame for this FFmpeg in a 32-bit Pentium III build, counted with callgrind over 3 s of a moving picture with grain. The last column assumes 0.7 instructions per clock, about 513 million a second. That figure is an estimate, not a measurement on a console.

| H.264 High        | Millions a frame | CPU at 24 fps |
| ----------------- | ---------------- | ------------- |
| 320x240, 500 kbps | 6.9              | 32%           |
| 480x272, 1 Mbps   | 12.4             | 58%           |
| 640x360, 1 Mbps   | 17.4             | 81%           |
| 640x480, 1.5 Mbps | 23.0             | over          |
| 720x480, 2 Mbps   | 26.8             | over          |

Stereo AAC at 128 kbps takes another 10 million a second (2%). So the app asks the transcoder for at most 480x360 at 1 Mbps: 480x270 for a 16:9 title. When decoding falls behind it skips deblocking first and then pictures nothing else depends on.

In xemu, 20 minutes of a grainy 480x270 film at 24 pictures a second played without a decoding error. Free memory settled at 15.6 of 64 MB after five minutes.

Drawing the interface on the CPU cost 198 million instructions a frame, about 3 frames a second, which is why the NV2A does it.

The sound hardware is up to 0.3 s behind what was decoded, so the picture is chosen for the sound being heard.

On a console set to widescreen, pages are laid out over the whole 16:9 screen, as on the Wii and the PS2 (`mpx_layout_wide`). The console still draws 640 columns, which the TV stretches, so letters are scaled and a little softer.

## Leaving

Hold both triggers, Back and Start for half a second. The film ends on the server too, and the dashboard starts.

## Logs

Once a second during playback the app logs what was decoded, shown and heard (`MPX_PLAY`, see `../smoke/console_log.h`), and the free memory, how far the sound is behind, and how much of it was missing or dropped (`MPX_XBOX`).

nxdk discards `printf`. The app sends its log to the kernel's debug port, which a debug BIOS writes to the serial line. xemu needs `-device lpc47m157 -serial file:xbox.log` for that; `scripts/smoke-xemu-headless.sh` passes both.

## Running it

- xemu: set `XEMU_MCPX_PATH`, `XEMU_BIOS_PATH` and `XEMU_HDD_PATH` to your own dumps and run `scripts/smoke-xemu-headless.sh`. Its NAT network reaches this computer at `10.0.2.2`.
- A console that starts unsigned software: copy `bin/default.xbe` to a folder on the hard disk, or burn or mount `Multiplex.iso`. Not tried yet.

## At a glance

| What      | How                                                      |
| --------- | -------------------------------------------------------- |
| Picture   | 640x480, 480p or 480i, with 7.5% kept free at each edge  |
| Memory    | 64 MiB for everything                                    |
| Toolchain | nxdk, `pbkit` and lwIP, in the `multiplex-nxdk` image    |
| Network   | `nxNetInit(NULL)`: the dashboard's settings or DHCP      |
| Sign-in   | `E:\UDATA`. If it cannot be written, until power-off     |
| Emulator  | xemu without a window (`scripts/smoke-xemu-headless.sh`) |

- **Drawing**: the NV2A draws the interface from the Dreamcast's quad converter, over the decoded picture as a YUY2 texture.
- **HTTPS**: Mbed TLS 3.6.3, with CTR_DRBG fed by the jitter of the ACPI timer.
- **In xemu 0.8.141** it signs in over HTTPS, browses with the controller, draws Chinese, Japanese and Korean titles, plays films and Live TV at 60 frames a second with sound, seeks, switches audio language and subtitles, watches together with a second client, stays signed in after a restart, and asks again when the sign-in is revoked. It also gets a real code from plex.tv; nobody has approved one there.

[ENGINEERING.md](../ENGINEERING.md) has what all consoles share.
