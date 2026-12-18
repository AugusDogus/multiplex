# Multiplex Console Suite (All 11 Consoles)

All 11 console targets share one pure C11 zero-malloc core (`packages/mpx-core`) and one compiled DTCG token header (`packages/tokens/generated/mpx_tokens.h`), submitting native hardware GPU quads directly without CPU framebuffer rasterization.

## 11-Console Build, SDK, Cross-Compile & Hardware-Proof Matrix

| #   | Console                                          | Tier & Target Video                                | RAM Budget                | SDK / Toolchain                                          | GPU Quad & Video HAL                                                                | Podman / Build Command                                         | Emulator / Hardware Proof                                                    |
| --- | ------------------------------------------------ | -------------------------------------------------- | ------------------------- | -------------------------------------------------------- | ----------------------------------------------------------------------------------- | -------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| 1   | **Nintendo GameCube** (`apps/consoles/gamecube`) | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 24 MiB MEM1               | `devkitPPC` + `libogc2` + Mbed TLS 3.6.7                 | `gx-common` native Flipper GX quads + 4-stage MIT TEV BT.601 YUV420p combiner       | `make -C apps/consoles/gamecube podman-build`                  | Dolphin TAP (`scripts/launch-dolphin-tap.sh`) + DOL-001/DOL-015 BBA          |
| 2   | **Nintendo Wii** (`apps/consoles/wii`)           | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 88 MiB (MEM1+MEM2)        | `devkitPPC` + `libogc2` + `wiiuse` + Mbed TLS 3.6.7      | `gx-common` native Hollywood GX quads + 4-stage MIT TEV YUV420p combiner            | `make -C apps/consoles/wii podman-build`                       | Dolphin Wii IOS (`scripts/launch-dolphin-wii.sh`) + RVL-001 Homebrew Channel |
| 3   | **PlayStation 2** (`apps/consoles/ps2`)          | Tier 4 (`640x480`, 480i/480p, 7.5% safe)           | 32 MiB EE + 4 MiB GS VRAM | `ps2dev` (`ee-gcc`) + `ps2sdk` + `ps2ip` + Mbed TLS      | Direct GS DMA/GIF A+D sprite/quad ring + hardware IPU MPEG-2 CSC hook               | `make -C apps/consoles/ps2 podman-build`                       | Headless PCSX2 (`scripts/smoke-pcsx2-headless.sh`) + PS2 FMCB/LAN            |
| 4   | **Original Xbox** (`apps/consoles/xbox`)         | Tier 4 (`640x480`, 480p/480i, 7.5% safe)           | 64 MiB unified            | `nxdk` + `pbkit` + lwIP + Mbed TLS 3.6.7 SSE             | Direct NV2A Kelvin push-buffer quads + 2-stage register-combiner YUV                | `make -C apps/consoles/xbox podman-build`                      | Headless xemu (`scripts/smoke-xemu-headless.sh`) + Retail/Modded XBE         |
| 5   | **PlayStation 3** (`apps/consoles/ps3`)          | Tier 3 (`1280x720`) / Tier 2 (`1920x1080`)         | 256 MiB XDR + 256 MiB RSX | `PSL1GHT` (`powerpc64-ps3-elf-gcc`) + `sys_net`          | RSX `libgcm` vertex quad ring + BT.709 YUV420p fragment shader                      | `make -C apps/consoles/ps3 podman-build`                       | RPCS3 (`scripts/smoke-rpcs3.sh`) + PS3 CFW/HEN                               |
| 6   | **Xbox 360** (`apps/consoles/xbox360`)           | Tier 3 (`1280x720`, 5% safe)                       | 512 MiB unified           | Free60 `libxenon` (`xenon-gcc`) + lwIP                   | Xenos `xe` GPU quad vertex ring + YUV420p pixel shader                              | `make -C apps/consoles/xbox360 podman-build`                   | Bare-metal XeLL on RGH/JTAG (see `xbox360/README.md` on Xenia XEX vs ELF)    |
| 7   | **Nintendo Switch** (`apps/consoles/switch`)     | Tier 3 (`720p` handheld) / Tier 2 (`1080p` docked) | 4 GiB (1 GiB app cap)     | `devkitA64` + `libnx` + `deko3d`                         | `deko3d` Maxwell GPU quad pipeline + optional `ffmpeg-nvtegra`/NVDEC hook           | `make -C apps/consoles/switch podman-build`                    | Ryujinx (`scripts/smoke-ryujinx.sh`) + Atmosphere NRO                        |
| 8   | **PlayStation 4** (`apps/consoles/ps4`)          | Tier 2 (`1920x1080@60`, 5% safe)                   | 8 GiB (2 GiB app cap)     | OpenOrbis PS4 Toolchain (`clang` + `lld`)                | `piglet` GLES 2.0/3.0 quad pipeline + `libSceVideodec` H.264/HEVC hook              | `make -C apps/consoles/ps4 podman-build`                       | shadPS4 (`scripts/smoke-shadps4.sh`) + PS4 fPKG                              |
| 9   | **PlayStation 5** (`apps/consoles/ps5`)          | Tier 2 (`1080p` UI / `4K60 HDR10` video)           | 16 GiB (4 GiB app cap)    | `ps5-payload-dev/sdk` + FreeBSD POSIX                    | PS5 GPU quad pipeline + `libSceVideodec2` VCN 2.0 HEVC/VP9/AV1 hook                 | `make -C apps/consoles/ps5 podman-build`                       | PS5 `elfldr` LAN deploy (or PS4 backcompat fPKG)                             |
| 10  | **Xbox One** (`apps/consoles/xbox-one`)          | Tier 2 (`1920x1080@60` SDR, 5% safe)               | 8 GiB (5 GiB Dev Mode)    | Official Retail Dev Mode UWP/GDK (`CMakeLists.txt`)      | DX12 GPU quad pipeline + `MediaFoundation` D3D11VA decode                           | `cmake -S apps/consoles/xbox-one -B build`                     | Retail Dev Mode via Xbox Device Portal (`deploy-xbox-device-portal.sh`)      |
| 11  | **Xbox One X** (`apps/consoles/xbox-one`)        | Tier 2 (`1080p` UI / `4K60 HDR10` video)           | 12 GiB (9 GiB Dev Mode)   | Official Retail Dev Mode UWP/GDK (`-DMPX_XBOX_ONE_X=ON`) | DX12 GPU quad pipeline + `MediaFoundation` D3D11VA 4K60 HDR10 (or Rune `wgpu` DX12) | `cmake -S apps/consoles/xbox-one -B build -DMPX_XBOX_ONE_X=ON` | Retail Dev Mode via Xbox Device Portal (`deploy-xbox-device-portal.sh`)      |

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
