# Multiplex v2 Desktop Spike (Rune + Multiplex Tokens + `libmpv` Zero-Copy Plan)

## Status

- **Framework pin**: `anomalyco/rune` at rev `4d2daae0d6980bb6e8554fdf6c902ae875ad85f6` (compiled cleanly as a workspace member with default features, zero `[patch.crates-io]` overrides, and zero system `-dev` header blockers).
- **Single-source-of-truth tokens**: `apps/desktop` consumes `crates/mpx-tokens`, which includes `packages/tokens/generated/multiplex_tokens.rs` directly via `include!`. Every palette color, focus Lift outline/glow/scale, tile/sheet radius, scrubber height, and spring timing derives from `mpx-tokens`.
- **State machine integration**: `DesktopState` drives Multiplex `Hero`, `Shelf`/`Tile` (Movies, TV, Live TV, Music, Photos), Watch Together `Room` (seats, host badges, bounded chat, ephemeral reactions), and `Transport` player overlay from `mpx-protocol` and `mpx-core-rs` (`SyncplayMachine`, `LobbyMachine`, `SocialLog`).
- **Binary and tests**:
  - `cargo build -p mpx-desktop` builds `target/debug/mpx-desktop` cleanly.
  - `cargo test -p mpx-desktop` passes all 3 headless verification tests (offscreen GPU PNG capture, semantic element/accessibility tree dump, scripted keyboard/D-pad focus navigation, and playback backend contract tests).
  - `cargo clippy --workspace --all-targets -- -D warnings` passes with zero warnings (`unsafe_code = "deny"` in default builds).

## Measured Headless Render Timing

Measured on Linux (`x86_64`, debug profile, real headless Vulkan GPU path via `rune-gpu`, zero display server required):

| Path                                                                                              | Viewport / Scale                     | Output Size                                    | Timing Breakdown                                                                                                                           | Tree / Audit                                                                 |
| ------------------------------------------------------------------------------------------------- | ------------------------------------ | ---------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------- |
| In-process `cargo test -p mpx-desktop` (`render_headless_png`)                                    | `1280x720` @ `1.0x`                  | `94,737` bytes PNG (`128+` sampled RGB colors) | Frame + 4 settle ticks: `317.03 ms`; GPU render + readback: `8.21 ms`; Total incl. GPU init + PNG encode: `874.98 ms`                      | Keyed elements + `accessibility_json()` verified; suite finishes in `1.10 s` |
| Standalone CLI (`target/debug/mpx-desktop --snap out.png --tree tree.json --scene room --settle`) | `1280x720` @ `2.0x` (`2560x1440` px) | `230,133` bytes PNG; `133,139` bytes tree JSON | GPU init: `542.1 ms`; First frame CPU: `305.68 ms` (`737` instances, `143` layout nodes, `675` glyphs); CLI wall-clock total: `2,560.1 ms` | `warnings: []`, scenes `home`, `room`, `player` via `--list-scenes`          |

## Zero-Copy `libmpv` Texture Handoff Plan

`apps/desktop/src/playback.rs` defines the `VideoSurface` and `PlaybackBackend` traits with two concrete implementations:

1. **`MockVideoSurface`** (default, zero native deps): generates deterministic BGRA cinema frames using compiled `mpx-tokens` colors and pushes them into `rune::NativeSurface` via `NativeSurface::push_bytes(ByteFrame { format: Format::Bgra, ... }, frame_id)`. Used in headless PNG verification and CI.
2. **`MpvPlaybackBackend`** (gated behind `--features mpv`): isolates C-ABI `libmpv` bindings in `mpv_ffi` so machines and CI without `libmpv-dev` compile cleanly while returning `PlaybackError::MpvFeatureDisabled` if constructed without the feature.

### Platform Compositing Pipelines (Zero CPU Readback)

All three desktop targets avoid copying decoded video frames through CPU memory by binding `libmpv` hardware-decoded GPU surfaces directly into Rune's `rune-media-surface` external texture importer (`El::native_surface`):

- **Linux (Vulkan DMA-BUF)**:
  - Configure `libmpv` with `vo=libmpv`, `hwdec=vaapi` / `vulkan` (or `auto-safe`), and a Vulkan render context (`MPV_RENDER_API_TYPE_VULKAN` or VA-API DRM prime export).
  - Export each decoded NV12 / P010 frame as a multi-plane DMA-BUF fd (`DRM_FORMAT_NV12` / `DRM_FORMAT_P010` + `DRM_FORMAT_MOD_*` modifier) alongside an explicit `vk_sync_fd` producer fence.
  - Import directly into Rune via `rune::native_surface::linux` (`VK_EXT_external_memory_dma_buf` + `dmabuf_barrier`), allowing Rune's `NativeSurface` shader to sample Y/UV planes and apply BT.709 / BT.2020 PQ/HLG tone mapping in the same render pass as Multiplex UI overlays (`Transport`, `Room` chat, reactions).
- **macOS (Metal `IOSurface`)**:
  - Configure `libmpv` with `hwdec=videotoolbox` so decoded frames reside in `IOSurface`-backed `CVPixelBufferRef`s (`kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange` / 10-bit `x420`).
  - Hand the retained `CVPixelBuffer` / `IOSurfaceID` directly to `rune::native_surface::macos` (`CVMetalTextureCache` zero-copy Metal texture views), matching Rune's own `examples/video-tiles` producer boundary.
  - Wake the Rune UI thread from `mpv_render_context_set_update_callback` using `rune::Waker` so video frames present at content cadence without rebuilding the `El` tree.
- **Windows (D3D11 / DXGI Shared Handle)**:
  - Configure `libmpv` with `hwdec=d3d11va` (`DXGI_FORMAT_NV12` / `DXGI_FORMAT_P010`) and open an NT shared texture handle (`IDXGIResource1::CreateSharedHandle`) synchronized with a keyed mutex or shared D3D11/D3D12 fence.
  - Import the shared handle via `rune::native_surface::windows` directly into Rune's D3D12/wgpu device so `NativeSurface` composites decoded video directly beneath Multiplex transport and Watch Together overlays with zero staging copies.

### SyncPlay Integration

- `SyncplayMachine` in `mpx-core-rs` emits `SyncplayAction::SoftNudge { playback_rate, .. }` and `SyncplayAction::HardSeek { target_position_ms, paused }`.
- `MpvPlaybackBackend::set_rate` maps soft-nudge rates (`0.97..=1.03`) to `libmpv` `speed` (with `audio-pitch-correction=yes`), and `seek_ms` maps hard seeks to `seek <secs> absolute`, keeping audio/video sync deterministic across desktop, mobile, web, and console tiers.
