# Multiplex Console Suite (All 11 Consoles)

All 11 console targets share one pure C11 zero-malloc core (`packages/mpx-core`) and one compiled DTCG token header (`packages/tokens/generated/mpx_tokens.h`). Each HAL translates `MpxDrawList` commands into native GPU quad/packet/push-buffer structures without CPU framebuffer rasterization, and every client talks to Plex directly (no mandatory backend).

> **Current Implementation Status (Honest Contract)**
>
> - **Host-verified today** (`bun run test:c`, `make -C apps/consoles/host-sim run`, live `host-sim --live-server` against `@multiplex/emulate`):
>   - Zero-malloc C11 networking: nonblocking sockets, HTTP/1.1 (chunked, streaming body sinks), RFC 6455 WebSocket, and optional Mbed TLS (3.6 LTS and 4.x via PSA) for `https://` / `wss://`.
>   - Streaming HLS (`start.m3u8` with `waitForSegments=1`, master/media/live playlists, discontinuities) feeding an MPEG-TS demuxer that delivers H.264/AAC PES slices to platform decoders.
>   - Plex auth and catalog: `GET /identity` first with no token, credentials stored per server `machineIdentifier`, `401` clears the stored token and recovers through PIN auth, plus `/:/timeline` reporting and explicit transcode teardown (`/video/:/transcode/universal/stop`) on close.
>   - Watch Together over SyncPlay WebSocket (Hello, State send/receive, drift correction in `MpxApp`).
>   - `host-sim` decodes real H.264 video and AAC audio with FFmpeg (`libavcodec`), paints the decoded picture into `MPX_DRAW_VIDEO_PLANE`, and drains decoded PCM through the same `MpxMediaPlayer` audio path consoles use.
>   - Host contract tests for all 11 console HALs (strict C11, ASan/UBSan, `nm -u` zero-malloc audit).
> - **GameCube / Wii** (`gx-common`): GX quads + TEV YUV combiner, PAD/WPAD input, libogc networking (DOL-015 BBA or Wii IOS), FAAD2 AAC decode to the AI DMA ring, memory card token storage. Runs in Dolphin with the Built-In BBA or a rootless `pasta` TAP (`gamecube/scripts/launch-dolphin-tap.sh --builtin|--tap`).
> - **Other 8 consoles**: every entry point runs the shared live runner (`console_app.h`), every HAL wires target SDK network bring-up and a target entropy source for WebSocket nonces, and POSIX-filesystem consoles persist tokens to disk. These target branches compile only with the console SDKs, which are **not** in CI; they are syntax-checked against stub headers but are not yet hardware- or emulator-proven. Video decode hooks (IPU, NVDEC, libSceVideodec, MediaFoundation) and controller input remain unimplemented: `input.poll` returns `MPX_ERR_UNSUPPORTED` and video planes draw the placeholder color.

## Shared Console Runner (`console_app.h`)

`mpx_console_app_run(hal, player, cfg, server_url_opt)` is a header-only, zero-malloc loop used by `ps2`, `xbox`, `ps3`, `xbox360`, `switch`, `ps4`, `ps5`, and `xbox-one`:

1. `mpx_app_init`, then `mpx_plex_init` with endpoints from `server_url_opt` or the compile-time `MPX_PLEX_SERVER_URL`, `MPX_PLEX_AUTH_URL` (default `https://plex.tv`), and `MPX_PLEX_SYNCPLAY_URL` (default `https://syncplay.plex.tv`).
2. `mpx_plex_check_identity` (no token sent), then `mpx_plex_load_token` for that server, then `mpx_plex_fetch_catalog`. A missing token or `MPX_ERR_UNAUTHORIZED` shows the PIN screen (`mpx_plex_pin_request`, polled every 60 frames). Without a server URL it authenticates by PIN and calls `mpx_plex_discover_server`.
3. Falls back to `mpx_app_seed_demo` only when the server is unreachable.
4. Each frame: `hal->input.poll`, `mpx_app_tick`, `mpx_player_step` for the active title with `/:/timeline` every 10 s, SyncPlay WS connect/poll/send while on `MPX_SCREEN_ROOM`, render, and `MPX_PERF` JSON every 60 frames. Leaving the player reports `stopped` and closes the transcode.

Pass endpoints at build time, for example `make -C apps/consoles/ps4 PLEX_SERVER_URL=http://192.168.1.10:32400` (CMake: `-DPLEX_SERVER_URL=...`). Define `MPX_CONSOLE_APP_MAX_FRAMES` to bound the loop for host smoke tests.

## 11-Console Target Matrix

| #   | Console                                          | Tier & Target Video                                | RAM Budget                | SDK / Toolchain                                       | Network bring-up / entropy / token storage                                                              | Not yet implemented or proven                                        | Build Command                                                  | Emulator / Hardware Target                                              |
| --- | ------------------------------------------------ | -------------------------------------------------- | ------------------------- | ----------------------------------------------------- | ------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------- | -------------------------------------------------------------- | ----------------------------------------------------------------------- |
| 1   | **Nintendo GameCube** (`apps/consoles/gamecube`) | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 24 MiB MEM1               | `devkitPPC` + `libogc2` + FAAD2 + Mbed TLS 3.6        | libbba DHCP / tick-seeded xorshift / memory card (RAM fallback)                                         | H.264 video decode (TEV path draws placeholder)                      | `make -C apps/consoles/gamecube podman-build`                  | Dolphin Built-In BBA or `pasta` TAP + DOL-001/DOL-015 BBA               |
| 2   | **Nintendo Wii** (`apps/consoles/wii`)           | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 88 MiB (MEM1+MEM2)        | `devkitPPC` + `libogc2` + `wiiuse` + FAAD2 + Mbed TLS | IOS `net_init` / tick-seeded xorshift / RAM                                                             | H.264 video decode, NAND/SD token storage                            | `make -C apps/consoles/wii podman-build`                       | Dolphin Wii (`scripts/launch-dolphin-wii.sh`) + Homebrew Channel        |
| 3   | **PlayStation 2** (`apps/consoles/ps2`)          | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 32 MiB EE + 4 MiB GS VRAM | `ps2dev` (`ee-gcc`) + `ps2sdk` + `ps2ip` + Mbed TLS   | `NetManInit` + `ps2ipInit` + DHCP / COP0 Count splitmix64 / RAM                                         | IOP DEV9/NETMAN/SMAP IRX loading, DHCP lease wait, IPU decode, pad   | `make -C apps/consoles/ps2 podman-build`                       | Headless PCSX2 (`scripts/smoke-pcsx2-headless.sh`) + FMCB/LAN           |
| 4   | **Original Xbox** (`apps/consoles/xbox`)         | Tier 4 (`640x480`, 480p/480i, 7.5% safe)           | 64 MiB unified            | `nxdk` + `pbkit` + lwIP + Mbed TLS 3.6 SSE            | `nxNetInit(NULL)` (DHCP) / TSC splitmix64 / RAM                                                         | NV2A YUV texture upload, gamepad, HDD token storage                  | `make -C apps/consoles/xbox podman-build`                      | Headless xemu (`scripts/smoke-xemu-headless.sh`) + XBE                  |
| 5   | **PlayStation 3** (`apps/consoles/ps3`)          | Tier 3 (`1280x720`) / Tier 2 (`1920x1080`)         | 256 MiB XDR + 256 MiB RSX | `PSL1GHT` (`powerpc64-ps3-elf-gcc`) + `sys_net`       | `netInitialize` / PPU timebase splitmix64 / RAM                                                         | RSX submission, video decode, pad, HDD token storage                 | `make -C apps/consoles/ps3 podman-build`                       | RPCS3 (`scripts/smoke-rpcs3.sh`) + CFW/HEN                              |
| 6   | **Xbox 360** (`apps/consoles/xbox360`)           | Tier 3 (`1280x720`, 5% safe)                       | 512 MiB unified           | Free60 `libxenon` (`xenon-gcc`) + lwIP                | `network_init` (no status reported) / PPU timebase splitmix64 / RAM                                     | Xenos submission, video decode, controller, lwIP `network_poll` pump | `make -C apps/consoles/xbox360 podman-build`                   | XeLL on RGH/JTAG (see `xbox360/README.md`)                              |
| 7   | **Nintendo Switch** (`apps/consoles/switch`)     | Tier 3 (`720p` handheld) / Tier 2 (`1080p` docked) | 4 GiB (1 GiB app cap)     | `devkitA64` + `libnx` + `deko3d`                      | `socketInitializeDefault` / libnx `randomGet` (kernel CSPRNG) / `sdmc:/switch/multiplex` (RAM fallback) | deko3d submission, NVDEC decode, HID input                           | `make -C apps/consoles/switch podman-build`                    | Ryujinx (`scripts/smoke-ryujinx.sh`) + Atmosphere NRO                   |
| 8   | **PlayStation 4** (`apps/consoles/ps4`)          | Tier 2 (`1920x1080@60`, 5% safe)                   | 8 GiB (2 GiB app cap)     | OpenOrbis PS4 Toolchain (`clang` + `lld`)             | `sceNetInit` + `sceNetPoolCreate` / TSC splitmix64 / `/data/multiplex` (RAM fallback)                   | piglet texture path, `libSceVideodec`, pad                           | `make -C apps/consoles/ps4 podman-build`                       | shadPS4 (`scripts/smoke-shadps4.sh`) + fPKG                             |
| 9   | **PlayStation 5** (`apps/consoles/ps5`)          | Tier 2 (`1080p` UI / `4K60 HDR10` video)           | 16 GiB (4 GiB app cap)    | `ps5-payload-dev/sdk` + FreeBSD POSIX                 | host process sockets (no bring-up) / TSC splitmix64 / `/data/multiplex` (RAM fallback)                  | GPU submission, `libSceVideodec2`, pad                               | `make -C apps/consoles/ps5`                                    | PS5 `elfldr` LAN deploy                                                 |
| 10  | **Xbox One** (`apps/consoles/xbox-one`)          | Tier 2 (`1920x1080@60` SDR, 5% safe)               | 8 GiB (5 GiB Dev Mode)    | Retail Dev Mode UWP/GDK (`CMakeLists.txt`)            | Winsock `WSAStartup` / `BCryptGenRandom` / RAM                                                          | DX12 submission, MediaFoundation decode, gamepad, app-data storage   | `cmake -S apps/consoles/xbox-one -B build`                     | Retail Dev Mode via Xbox Device Portal (`deploy-xbox-device-portal.sh`) |
| 11  | **Xbox One X** (`apps/consoles/xbox-one`)        | Tier 2 (`1080p` UI / `4K60 HDR10` video)           | 12 GiB (9 GiB Dev Mode)   | Retail Dev Mode UWP/GDK (`-DMPX_XBOX_ONE_X=ON`)       | Winsock `WSAStartup` / `BCryptGenRandom` / RAM                                                          | DX12 submission, 4K60 HDR10 MediaFoundation decode, gamepad, storage | `cmake -S apps/consoles/xbox-one -B build -DMPX_XBOX_ONE_X=ON` | Retail Dev Mode via Xbox Device Portal (`deploy-xbox-device-portal.sh`) |

The counter-seeded splitmix64 sources only feed WebSocket handshake nonces and frame masks. TLS draws from its own (PSA) entropy configuration.

## Host Verification Oracle & 480i Degradation Gate

```sh
# 1. Core ASan+UBSan conformance, zero-malloc audits, net/player tests & all 11 HAL contract checks
bun run test:c

# 2. Host reference renderer (Tier 4 640x480, Tier 3 1280x720, Tier 2 1920x1080) + automated 480i gate
make -C apps/consoles/host-sim run

# 3. Live: real H.264 + AAC decode against the emulator (or a real PMS)
bun run emulate   # prints the listening URL
apps/consoles/host-sim/build/mpx-host-sim --out-dir /tmp/mpx-live \
  --live-server http://127.0.0.1:32401 --auto-approve-emulate
```

`host-sim` builds with `libavcodec`/`libavutil` (required) and links `mpx_tls_mbedtls.c` with `-DMPX_ENABLE_TLS` when `pkg-config` finds Mbed TLS. Output PNGs go to `--out-dir <dir>` or a positional `<out_dir>` (default `./out`, created if missing).

In `--live-server` mode `host-sim` checks `/identity` first, uses the server-bound token (seed one with `--token`, which also exercises `401` to PIN recovery when it is rejected), opens the first movie over HLS, steps across at least 2 segments, and fails unless `video_frames > 0`, `audio_frames > 0`, and `nonzero_pcm > 0`. It reports `/:/timeline` `playing` then `stopped`, closes the transcode (the emulator's `GET /emulate/status` returns to `activeTranscodes: 0`), prints `video_frames`, `video_size`, `distinct_rgb`, `audio_frames`, `nonzero_pcm`, `segments`, and `ts_packets`, and paints the last decoded frame into `tier4-player.png` and `tier4-room.png`.

The automated Tier 4 480i Degradation Gate enforces:

1. **Zero overscan pixels** outside the `7.5%` title-safe rect (`x in [24, 616)`, `y in [18, 462)` -> `592x444`).
2. **Zero 1px isolated horizontal hairlines** across the entire `640x480` framebuffer (interlace flicker detector).
3. **WCAG 2.1 contrast ratio >= 4.5:1** for every rendered glyph run and focus border.

## Salvaged Hardware Engineering

- `apps/consoles/gx-common/patches/`: All 19 proven `libogc2` DOL-015 BBA/lwIP, Dolphin 2606 TAP backpressure, and `passt` small-window TCP patches salvaged from `archive/v1-legacy`.
- `apps/consoles/gx-common/mbedtls_gx_config.h`: Hardened Mbed TLS 3.6 minimal client profile (TLS 1.2 + streaming X.509 CA callback, zero host FS/server bloat).
- `apps/consoles/ps2/PINS.env` & `apps/consoles/xbox/PINS.env`: Reproducible `ps2dev`, `PCSX2`, `nxdk`, and `xemu` pins salvaged from the `ps2` and `xbox` branches.
- Core licensing: `packages/mpx-core` and all console HALs are clean-room MIT C11. FFmpeg is linked only into the host-only `host-sim` oracle; console decoders stay behind function-pointer decode hooks.
