# Multiplex Console Suite (All 11 Consoles)

All 11 console targets share one pure C11 zero-malloc core (`packages/mpx-core`) and one compiled DTCG token header (`packages/tokens/generated/mpx_tokens.h`), translating `MpxDrawList` commands into native GPU quad/packet/push-buffer structures without CPU framebuffer rasterization.

> **Current Implementation Status (Honest Contract)**
>
> - **Host-verified today**: Pure C11 `mpx-core` (SyncPlay v2.1.0 golden conformance, HTTP/1.1 + Plex JSON/XML, HLS master/VOD/live parser, `MpxApp`, `MpxDrawList`), compiled DTCG tokens, the 480i/720p/1080p host visual oracle + 480i degradation gate (`apps/consoles/host-sim`), and host contract tests across all 11 console HAL scaffolds.
> - **Draw-list & HAL scaffolds (not yet hardware-verified ports)**: Every console HAL currently implements `MpxGfxHal` draw-list translation (GX quads + 8-stage TEV YUV combiner, PS2 GS GIF A+D packet builder, Xbox NV097 push-buffer builder, and RSX/Xenos/deko3d/piglet/PS5/DX12 quad-ring scaffolds) plus target build files and emulator smoke scripts. All unimplemented `net`, `media`, `audio`, `storage`, and non-GX `input` HAL methods return explicit `MPX_ERR_UNSUPPORTED` until implemented and proven on target hardware or emulators.

## 11-Console Target Matrix (Draw-List / HAL Scaffolds)

| #   | Console                                          | Tier & Target Video                                | RAM Budget                | SDK / Toolchain                                          | Status & GPU Draw-List HAL                                                                                                            | Podman / Build Command                                         | Planned Emulator / Hardware Target                                           |
| --- | ------------------------------------------------ | -------------------------------------------------- | ------------------------- | -------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| 1   | **Nintendo GameCube** (`apps/consoles/gamecube`) | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 24 MiB MEM1               | `devkitPPC` + `libogc2` + Mbed TLS 3.6.7                 | HAL scaffold: `gx-common` GX quads + 8-stage MIT TEV BT.601 YUV420p + PAD input; net/media/audio/storage `MPX_ERR_UNSUPPORTED`        | `make -C apps/consoles/gamecube podman-build`                  | Dolphin TAP (`scripts/launch-dolphin-tap.sh`) + DOL-001/DOL-015 BBA          |
| 2   | **Nintendo Wii** (`apps/consoles/wii`)           | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 88 MiB (MEM1+MEM2)        | `devkitPPC` + `libogc2` + `wiiuse` + Mbed TLS 3.6.7      | HAL scaffold: `gx-common` GX quads + 8-stage MIT TEV YUV420p + PAD/WPAD input; net/media/audio/storage `MPX_ERR_UNSUPPORTED`          | `make -C apps/consoles/wii podman-build`                       | Dolphin Wii IOS (`scripts/launch-dolphin-wii.sh`) + RVL-001 Homebrew Channel |
| 3   | **PlayStation 2** (`apps/consoles/ps2`)          | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 32 MiB EE + 4 MiB GS VRAM | `ps2dev` (`ee-gcc`) + `ps2sdk` + `ps2ip` + Mbed TLS      | HAL scaffold: GS DMA/GIF A+D packet ring (final-tag EOP) + IPU hook; net/media/audio/input/storage `MPX_ERR_UNSUPPORTED`              | `make -C apps/consoles/ps2 podman-build`                       | Headless PCSX2 (`scripts/smoke-pcsx2-headless.sh`) + PS2 FMCB/LAN            |
| 4   | **Original Xbox** (`apps/consoles/xbox`)         | Tier 4 (`640x480`, 480p/480i, 7.5% safe)           | 64 MiB unified            | `nxdk` + `pbkit` + lwIP + Mbed TLS 3.6.7 SSE             | HAL scaffold: NV097 Kelvin push-buffer quads (`0x00041808`, etc.) + YUV combiner; net/media/audio/input/storage `MPX_ERR_UNSUPPORTED` | `make -C apps/consoles/xbox podman-build`                      | Headless xemu (`scripts/smoke-xemu-headless.sh`) + Retail/Modded XBE         |
| 5   | **PlayStation 3** (`apps/consoles/ps3`)          | Tier 3 (`1280x720`) / Tier 2 (`1920x1080`)         | 256 MiB XDR + 256 MiB RSX | `PSL1GHT` (`powerpc64-ps3-elf-gcc`) + `sys_net`          | HAL scaffold: RSX `libgcm` vertex quad ring; net/media/audio/input/storage `MPX_ERR_UNSUPPORTED`                                      | `make -C apps/consoles/ps3 podman-build`                       | RPCS3 (`scripts/smoke-rpcs3.sh`) + PS3 CFW/HEN                               |
| 6   | **Xbox 360** (`apps/consoles/xbox360`)           | Tier 3 (`1280x720`, 5% safe)                       | 512 MiB unified           | Free60 `libxenon` (`xenon-gcc`) + lwIP                   | HAL scaffold: Xenos `xe` GPU quad vertex ring; net/media/audio/input/storage `MPX_ERR_UNSUPPORTED`                                    | `make -C apps/consoles/xbox360 podman-build`                   | Bare-metal XeLL on RGH/JTAG (see `xbox360/README.md` on Xenia XEX vs ELF)    |
| 7   | **Nintendo Switch** (`apps/consoles/switch`)     | Tier 3 (`720p` handheld) / Tier 2 (`1080p` docked) | 4 GiB (1 GiB app cap)     | `devkitA64` + `libnx` + `deko3d`                         | HAL scaffold: `deko3d` quad vertex ring + NVDEC hook; net/media/audio/input/storage `MPX_ERR_UNSUPPORTED`                             | `make -C apps/consoles/switch podman-build`                    | Ryujinx (`scripts/smoke-ryujinx.sh`) + Atmosphere NRO                        |
| 8   | **PlayStation 4** (`apps/consoles/ps4`)          | Tier 2 (`1920x1080@60`, 5% safe)                   | 8 GiB (2 GiB app cap)     | OpenOrbis PS4 Toolchain (`clang` + `lld`)                | HAL scaffold: `piglet` GLES quad ring + `libSceVideodec` hook; net/media/audio/input/storage `MPX_ERR_UNSUPPORTED`                    | `make -C apps/consoles/ps4 podman-build`                       | shadPS4 (`scripts/smoke-shadps4.sh`) + PS4 fPKG                              |
| 9   | **PlayStation 5** (`apps/consoles/ps5`)          | Tier 2 (`1080p` UI / `4K60 HDR10` video)           | 16 GiB (4 GiB app cap)    | `ps5-payload-dev/sdk` + FreeBSD POSIX                    | HAL scaffold: PS5 quad ring + `libSceVideodec2` hook; net/media/audio/input/storage `MPX_ERR_UNSUPPORTED`                             | `make -C apps/consoles/ps5 podman-build`                       | PS5 `elfldr` LAN deploy (or PS4 backcompat fPKG)                             |
| 10  | **Xbox One** (`apps/consoles/xbox-one`)          | Tier 2 (`1920x1080@60` SDR, 5% safe)               | 8 GiB (5 GiB Dev Mode)    | Official Retail Dev Mode UWP/GDK (`CMakeLists.txt`)      | HAL scaffold: DX12 quad ring + MediaFoundation hook; unhooked net/media/audio/input/storage `MPX_ERR_UNSUPPORTED`                     | `cmake -S apps/consoles/xbox-one -B build`                     | Retail Dev Mode via Xbox Device Portal (`deploy-xbox-device-portal.sh`)      |
| 11  | **Xbox One X** (`apps/consoles/xbox-one`)        | Tier 2 (`1080p` UI / `4K60 HDR10` video)           | 12 GiB (9 GiB Dev Mode)   | Official Retail Dev Mode UWP/GDK (`-DMPX_XBOX_ONE_X=ON`) | HAL scaffold: DX12 quad ring + 4K60 HDR10 MediaFoundation hook; unhooked net/media/audio/input/storage `MPX_ERR_UNSUPPORTED`          | `cmake -S apps/consoles/xbox-one -B build -DMPX_XBOX_ONE_X=ON` | Retail Dev Mode via Xbox Device Portal (`deploy-xbox-device-portal.sh`)      |

## Host Verification Oracle & 480i Degradation Gate

Before deploying to real hardware or emulators, run the pure C11 host suite:

```sh
# 1. Core ASan+UBSan conformance, zero-malloc check, HTTP/HLS/App tests & all 11 HAL contract checks
sh packages/mpx-core/scripts/test-host.sh

# 2. Host reference renderer (Tier 4 640x480, Tier 3 1280x720, Tier 2 1920x1080) + automated 480i gate
make -C apps/consoles/host-sim run
```

The automated Tier 4 480i Degradation Gate enforces:

1. **Zero overscan pixels** outside the `7.5%` title-safe rect (`x in [24, 616)`, `y in [18, 462)` -> `592x444`).
2. **Zero 1px isolated horizontal hairlines** across the entire `640x480` framebuffer (interlace flicker detector).
3. **WCAG 2.1 contrast ratio >= 4.5:1** for every rendered glyph run and focus border.

## Salvaged Hardware Engineering

- `apps/consoles/gx-common/patches/`: All 19 proven `libogc2` DOL-015 BBA/lwIP, Dolphin 2606 TAP backpressure, and `passt` small-window TCP patches salvaged from `archive/v1-legacy`.
- `apps/consoles/gx-common/mbedtls_gx_config.h`: Hardened Mbed TLS 3.6.7 minimal client profile (TLS 1.2 + streaming X.509 CA callback, zero host FS/server bloat).
- `apps/consoles/ps2/PINS.env` & `apps/consoles/xbox/PINS.env`: Reproducible `ps2dev`, `PCSX2`, `nxdk`, and `xemu` pins salvaged from the `ps2` and `xbox` branches.
- Core licensing: `packages/mpx-core` and all console HALs are clean-room MIT C11. Optional GPL decoders (`ffmpeg`, `ffmpeg-nvtegra`) remain strictly isolated behind function-pointer decode hooks.
