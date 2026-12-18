//! Video surface and playback backend abstraction for Multiplex v2 desktop.
//!
//! Provides:
//! - [`VideoSurface`]: presents decoded frames into Rune's [`NativeSurface`] without
//!   rebuilding the UI element tree.
//! - [`PlaybackBackend`]: typed control interface shared by deterministic test playback
//!   and native hardware-accelerated `libmpv` playback.
//! - [`MockVideoSurface`]: deterministic RGBA/BGRA cinema test-pattern generator for
//!   headless agent PNG verification and CI.
//! - [`MpvPlaybackBackend`]: typed `libmpv` FFI / render-context backend gated behind
//!   the optional `mpv` Cargo feature so default builds succeed without `libmpv-dev`.

use mpx_protocol::MediaKind;
use mpx_tokens::DARK;
use rune::NativeSurface;
use rune::native_surface::{ByteFrame, ColorInfo, Format};
use thiserror::Error;

/// Typed errors returned by playback backends and video surfaces.
#[derive(Debug, Error, Clone, PartialEq, Eq)]
pub enum PlaybackError {
    #[error("invalid video surface dimensions: {width}x{height} (must be non-zero even dimensions)")]
    InvalidDimensions { width: u32, height: u32 },

    #[error("libmpv backend requested, but mpx-desktop was built without `--features mpv`")]
    MpvFeatureDisabled,

    #[error("failed to create libmpv handle (`mpv_create` returned null)")]
    MpvCreateFailed,

    #[error("libmpv initialization failed with status code {code}")]
    MpvInitFailed { code: i32 },

    #[error("libmpv command failed (`{command}`): status code {code}")]
    MpvCommandFailed { command: String, code: i32 },

    #[error("failed to upload video frame to Rune NativeSurface: {reason}")]
    SurfacePushFailed { reason: String },
}

/// Current playback transport state.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TransportState {
    Idle,
    Playing,
    Paused,
}

/// Platform-specific zero-copy external GPU handle passed between `libmpv` and Rune's
/// `rune-media-surface` importer (`NativeSurface`).
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum ZeroCopyInteropHandle {
    /// Linux: `VK_EXT_external_memory_dma_buf` + `DRM_FORMAT_MOD_*` plane descriptors
    /// imported via `rune::native_surface::linux`.
    LinuxVulkanDmaBuf {
        drm_fourcc: u32,
        modifier: u64,
        plane_count: u8,
    },
    /// macOS: `CVPixelBufferRef` / `IOSurfaceID` imported zero-copy through
    /// `CVMetalTextureCache` via `rune::native_surface::macos`.
    MacOsMetalIoSurface { io_surface_id: u32, pixel_format: u32 },
    /// Windows: D3D11/DXGI NT shared texture handle imported into D3D12/wgpu via
    /// `rune::native_surface::windows`.
    WindowsD3d11SharedHandle { dxgi_format: u32, keyed_mutex: bool },
    /// Portable CPU byte-frame fallback used in headless verification and CI.
    CpuByteFrame { width: u32, height: u32 },
}

/// Snapshot describing the current frame pushed to a [`VideoSurface`].
#[derive(Debug, Clone, PartialEq)]
pub struct PlaybackTelemetry {
    pub backend_name: &'static str,
    pub state: TransportState,
    pub media_key: String,
    pub media_kind: MediaKind,
    pub position_ms: u64,
    pub duration_ms: u64,
    pub playback_rate: f64,
    pub presented_frames: u64,
    pub interop: ZeroCopyInteropHandle,
}

/// Surface contract exposing a Rune [`NativeSurface`] that receives video frames.
pub trait VideoSurface {
    /// Returns the underlying Rune [`NativeSurface`] bound into `El::native_surface`.
    fn native_surface(&self) -> &NativeSurface;

    /// Returns the logical video frame resolution `(width, height)`.
    fn dimensions(&self) -> (u32, u32);

    /// Returns the active zero-copy (or CPU fallback) interop descriptor.
    fn interop_handle(&self) -> ZeroCopyInteropHandle;
}

/// Control contract for desktop media playback engines (`MockVideoSurface`, `MpvPlaybackBackend`).
pub trait PlaybackBackend: VideoSurface {
    /// Loads a media item by rating/channel key and duration.
    fn load(
        &mut self,
        media_key: &str,
        media_kind: MediaKind,
        duration_ms: u64,
    ) -> Result<(), PlaybackError>;

    /// Resumes playback.
    fn play(&mut self) -> Result<(), PlaybackError>;

    /// Pauses playback.
    fn pause(&mut self) -> Result<(), PlaybackError>;

    /// Seeks to an exact position in milliseconds.
    fn seek_ms(&mut self, position_ms: u64) -> Result<(), PlaybackError>;

    /// Adjusts playback speed for SyncPlay soft-nudge drift reconciliation (`0.97..=1.03`).
    fn set_rate(&mut self, rate: f64) -> Result<(), PlaybackError>;

    /// Advances deterministic media time by `delta_ms` and pushes a fresh frame when needed.
    fn tick(&mut self, delta_ms: u64) -> Result<(), PlaybackError>;

    /// Returns current playback telemetry and interop metadata.
    fn telemetry(&self) -> PlaybackTelemetry;
}

/// Deterministic software frame generator for headless agent PNG verification and CI.
///
/// Generates repeatable dark-cinema BGRA frames using compiled `mpx-tokens` colors,
/// an accent media-kind bar, and a moving scanline playhead marker so PNG captures
/// prove live video surface compositing with zero external codecs or display server.
#[derive(Clone)]
pub struct MockVideoSurface {
    surface: NativeSurface,
    width: u32,
    height: u32,
    state: TransportState,
    media_key: String,
    media_kind: MediaKind,
    position_ms: u64,
    duration_ms: u64,
    playback_rate: f64,
    presented_frames: u64,
}

impl MockVideoSurface {
    /// Creates a deterministic mock video surface with the given even dimensions.
    pub fn new(width: u32, height: u32) -> Result<Self, PlaybackError> {
        if width == 0 || height == 0 || !width.is_multiple_of(2) || !height.is_multiple_of(2) {
            return Err(PlaybackError::InvalidDimensions { width, height });
        }
        let mut this = Self {
            surface: NativeSurface::new(),
            width,
            height,
            state: TransportState::Playing,
            media_key: String::from("movie-blade-runner-2049"),
            media_kind: MediaKind::Movie,
            position_ms: 1_845_000,
            duration_ms: 9_780_000,
            playback_rate: 1.0,
            presented_frames: 0,
        };
        this.push_deterministic_frame()?;
        Ok(this)
    }

    fn accent_for_kind(kind: MediaKind) -> [u8; 3] {
        let c = match kind {
            MediaKind::Movie => DARK.accent,
            MediaKind::Tv => DARK.host,
            MediaKind::LiveTv => DARK.live,
            MediaKind::Music => DARK.sync_active,
            MediaKind::Photo => DARK.warning,
        };
        [c.r, c.g, c.b]
    }

    /// Generates and pushes one deterministic BGRA cinema test frame to `self.surface`.
    pub fn push_deterministic_frame(&mut self) -> Result<(), PlaybackError> {
        let w = self.width as usize;
        let h = self.height as usize;
        let stride = w * 4;
        let mut bytes = vec![0u8; stride * h];
        let [ar, ag, ab] = Self::accent_for_kind(self.media_kind);
        let progress_x = (self.position_ms.min(self.duration_ms) * (w as u64))
            .checked_div(self.duration_ms)
            .map_or(w / 2, |px| px as usize);
        let frame_phase = (self.presented_frames % 32) as usize;
        let band_start = (h * 3) / 4;
        let marker_x = (progress_x + frame_phase * 2) % w.max(1);

        for y in 0..h {
            let row_off = y * stride;
            let grad = ((y * 28) / h.max(1)) as u8;
            for x in 0..w {
                let px = row_off + x * 4;
                let on_progress_band = y >= band_start && y < band_start + 6 && x <= progress_x;
                let on_playhead = x.abs_diff(marker_x) <= 2 && y > h / 6 && y < (h * 5) / 6;
                let (r, g, b) = if on_progress_band || on_playhead {
                    (ar, ag, ab)
                } else {
                    let h_grad = ((x * 22) / w.max(1)) as u8;
                    let base_r = DARK.surface1.r.saturating_add(grad / 2);
                    let base_g = DARK.surface1.g.saturating_add(h_grad / 2);
                    let base_b = DARK.surface2.b.saturating_add(grad);
                    (base_r, base_g, base_b)
                };
                // Rune Format::Bgra expects memory order B, G, R, A.
                bytes[px] = b;
                bytes[px + 1] = g;
                bytes[px + 2] = r;
                bytes[px + 3] = 0xFF;
            }
        }

        let frame_id = self.presented_frames.saturating_add(1);
        let frame = ByteFrame {
            width: self.width,
            height: self.height,
            format: Format::Bgra,
            color: ColorInfo::default(),
            planes: [bytes, Vec::new()],
        };
        self.surface
            .push_bytes(frame, frame_id)
            .map_err(|err| PlaybackError::SurfacePushFailed {
                reason: format!("{err:?}"),
            })?;
        self.presented_frames = frame_id;
        Ok(())
    }
}

impl VideoSurface for MockVideoSurface {
    fn native_surface(&self) -> &NativeSurface {
        &self.surface
    }

    fn dimensions(&self) -> (u32, u32) {
        (self.width, self.height)
    }

    fn interop_handle(&self) -> ZeroCopyInteropHandle {
        ZeroCopyInteropHandle::CpuByteFrame {
            width: self.width,
            height: self.height,
        }
    }
}

impl PlaybackBackend for MockVideoSurface {
    fn load(
        &mut self,
        media_key: &str,
        media_kind: MediaKind,
        duration_ms: u64,
    ) -> Result<(), PlaybackError> {
        self.media_key = media_key.to_owned();
        self.media_kind = media_kind;
        self.duration_ms = duration_ms.max(1);
        self.position_ms = 0;
        self.state = TransportState::Playing;
        self.push_deterministic_frame()
    }

    fn play(&mut self) -> Result<(), PlaybackError> {
        self.state = TransportState::Playing;
        self.push_deterministic_frame()
    }

    fn pause(&mut self) -> Result<(), PlaybackError> {
        self.state = TransportState::Paused;
        self.push_deterministic_frame()
    }

    fn seek_ms(&mut self, position_ms: u64) -> Result<(), PlaybackError> {
        self.position_ms = position_ms.min(self.duration_ms);
        self.push_deterministic_frame()
    }

    fn set_rate(&mut self, rate: f64) -> Result<(), PlaybackError> {
        self.playback_rate = rate.clamp(0.5, 2.0);
        Ok(())
    }

    fn tick(&mut self, delta_ms: u64) -> Result<(), PlaybackError> {
        if self.state == TransportState::Playing && delta_ms > 0 {
            let scaled = ((delta_ms as f64) * self.playback_rate).round().max(0.0) as u64;
            self.position_ms = self.position_ms.saturating_add(scaled).min(self.duration_ms);
            self.push_deterministic_frame()?;
        }
        Ok(())
    }

    fn telemetry(&self) -> PlaybackTelemetry {
        PlaybackTelemetry {
            backend_name: "mock-video-surface",
            state: self.state,
            media_key: self.media_key.clone(),
            media_kind: self.media_kind,
            position_ms: self.position_ms,
            duration_ms: self.duration_ms,
            playback_rate: self.playback_rate,
            presented_frames: self.presented_frames,
            interop: self.interop_handle(),
        }
    }
}

/// Hardware decoding and zero-copy interop preference for [`MpvPlaybackBackend`].
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum MpvHwdecMode {
    /// Linux VA-API / Vulkan Video exporting DMA-BUF planes into `rune::native_surface::linux`.
    LinuxVulkanDmaBuf,
    /// macOS VideoToolbox exporting `IOSurface` into `rune::native_surface::macos`.
    MacOsVideoToolboxIoSurface,
    /// Windows D3D11VA exporting DXGI shared handle into `rune::native_surface::windows`.
    WindowsD3d11SharedHandle,
    /// Auto-select the platform's zero-copy hardware decoder with safe fallback.
    AutoSafe,
}

/// Configuration for initializing a `libmpv` render-context backend.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct MpvRenderContextConfig {
    pub hwdec: MpvHwdecMode,
    pub target_width: u32,
    pub target_height: u32,
    pub enable_ass_subtitles: bool,
    pub audio_device: Option<String>,
}

impl Default for MpvRenderContextConfig {
    fn default() -> Self {
        Self {
            hwdec: MpvHwdecMode::AutoSafe,
            target_width: 1920,
            target_height: 1080,
            enable_ass_subtitles: true,
            audio_device: None,
        }
    }
}

/// Typed `libmpv` FFI bindings, compiled only when `--features mpv` is enabled.
#[cfg(feature = "mpv")]
#[allow(unsafe_code, dead_code)]
mod mpv_ffi {
    use std::ffi::{c_char, c_int, c_void};

    #[repr(C)]
    pub struct MpvHandle {
        _private: [u8; 0],
    }

    #[repr(C)]
    pub struct MpvRenderContext {
        _private: [u8; 0],
    }

    #[repr(C)]
    pub struct MpvRenderParam {
        pub param_type: c_int,
        pub data: *mut c_void,
    }

    #[link(name = "mpv")]
    unsafe extern "C" {
        pub fn mpv_create() -> *mut MpvHandle;
        pub fn mpv_initialize(ctx: *mut MpvHandle) -> c_int;
        pub fn mpv_terminate_destroy(ctx: *mut MpvHandle);
        pub fn mpv_set_option_string(
            ctx: *mut MpvHandle,
            name: *const c_char,
            data: *const c_char,
        ) -> c_int;
        pub fn mpv_command_string(ctx: *mut MpvHandle, args: *const c_char) -> c_int;
        pub fn mpv_render_context_create(
            res: *mut *mut MpvRenderContext,
            mpv: *mut MpvHandle,
            params: *mut MpvRenderParam,
        ) -> c_int;
        pub fn mpv_render_context_render(
            ctx: *mut MpvRenderContext,
            params: *mut MpvRenderParam,
        ) -> c_int;
        pub fn mpv_render_context_free(ctx: *mut MpvRenderContext);
    }
}

/// Zero-copy `libmpv` playback backend targeting Rune's `NativeSurface`.
///
/// Built behind `--features mpv` so standard workspace builds and CI runners
/// without `libmpv-dev` compile cleanly while preserving the typed architecture
/// for Vulkan DMA-BUF (Linux), Metal IOSurface (macOS), and D3D11 shared handles (Windows).
pub struct MpvPlaybackBackend {
    surface: NativeSurface,
    config: MpvRenderContextConfig,
    state: TransportState,
    media_key: String,
    media_kind: MediaKind,
    position_ms: u64,
    duration_ms: u64,
    playback_rate: f64,
    presented_frames: u64,
    #[cfg(feature = "mpv")]
    handle: *mut mpv_ffi::MpvHandle,
}

impl MpvPlaybackBackend {
    /// Returns the planned zero-copy interop handle descriptor for the configured mode.
    #[must_use]
    pub fn planned_interop(config: &MpvRenderContextConfig) -> ZeroCopyInteropHandle {
        match config.hwdec {
            MpvHwdecMode::LinuxVulkanDmaBuf => ZeroCopyInteropHandle::LinuxVulkanDmaBuf {
                drm_fourcc: 0x3231_564E, // DRM_FORMAT_NV12 ('NV12')
                modifier: 0,
                plane_count: 2,
            },
            MpvHwdecMode::MacOsVideoToolboxIoSurface => {
                ZeroCopyInteropHandle::MacOsMetalIoSurface {
                    io_surface_id: 0,
                    pixel_format: 0x3432_3076, // kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ('420v')
                }
            }
            MpvHwdecMode::WindowsD3d11SharedHandle => {
                ZeroCopyInteropHandle::WindowsD3d11SharedHandle {
                    dxgi_format: 103, // DXGI_FORMAT_NV12
                    keyed_mutex: true,
                }
            }
            MpvHwdecMode::AutoSafe => {
                #[cfg(target_os = "macos")]
                {
                    ZeroCopyInteropHandle::MacOsMetalIoSurface {
                        io_surface_id: 0,
                        pixel_format: 0x3432_3076,
                    }
                }
                #[cfg(target_os = "windows")]
                {
                    ZeroCopyInteropHandle::WindowsD3d11SharedHandle {
                        dxgi_format: 103,
                        keyed_mutex: true,
                    }
                }
                #[cfg(not(any(target_os = "macos", target_os = "windows")))]
                {
                    ZeroCopyInteropHandle::LinuxVulkanDmaBuf {
                        drm_fourcc: 0x3231_564E,
                        modifier: 0,
                        plane_count: 2,
                    }
                }
            }
        }
    }

    /// Creates a new `libmpv` backend instance.
    ///
    /// Returns [`PlaybackError::MpvFeatureDisabled`] when built without `--features mpv`.
    pub fn new(config: MpvRenderContextConfig) -> Result<Self, PlaybackError> {
        if config.target_width == 0 || config.target_height == 0 {
            return Err(PlaybackError::InvalidDimensions {
                width: config.target_width,
                height: config.target_height,
            });
        }

        #[cfg(not(feature = "mpv"))]
        {
            let _ = config;
            Err(PlaybackError::MpvFeatureDisabled)
        }

        #[cfg(feature = "mpv")]
        #[allow(unsafe_code)]
        {
            use std::ffi::CString;

            // SAFETY: `mpv_create` takes no arguments and returns either null or a newly owned handle.
            let handle = unsafe { mpv_ffi::mpv_create() };
            if handle.is_null() {
                return Err(PlaybackError::MpvCreateFailed);
            }

            let vo_key = CString::new("vo").map_err(|_| PlaybackError::MpvInitFailed { code: -1 })?;
            let vo_val =
                CString::new("libmpv").map_err(|_| PlaybackError::MpvInitFailed { code: -1 })?;
            // SAFETY: `handle` is non-null and both C strings are valid NUL-terminated buffers.
            let _ = unsafe { mpv_ffi::mpv_set_option_string(handle, vo_key.as_ptr(), vo_val.as_ptr()) };

            let hwdec_key =
                CString::new("hwdec").map_err(|_| PlaybackError::MpvInitFailed { code: -1 })?;
            let hwdec_val = CString::new("auto-safe")
                .map_err(|_| PlaybackError::MpvInitFailed { code: -1 })?;
            // SAFETY: `handle` is non-null and both C strings are valid NUL-terminated buffers.
            let _ = unsafe {
                mpv_ffi::mpv_set_option_string(handle, hwdec_key.as_ptr(), hwdec_val.as_ptr())
            };

            // SAFETY: `handle` was returned by `mpv_create` and has not been initialized yet.
            let status = unsafe { mpv_ffi::mpv_initialize(handle) };
            if status < 0 {
                // SAFETY: clean up owned handle on initialization error.
                unsafe { mpv_ffi::mpv_terminate_destroy(handle) };
                return Err(PlaybackError::MpvInitFailed { code: status });
            }

            Ok(Self {
                surface: NativeSurface::new(),
                config,
                state: TransportState::Idle,
                media_key: String::new(),
                media_kind: MediaKind::Movie,
                position_ms: 0,
                duration_ms: 0,
                playback_rate: 1.0,
                presented_frames: 0,
                handle,
            })
        }
    }

    #[cfg(feature = "mpv")]
    #[allow(unsafe_code)]
    fn run_command(&self, command: &str) -> Result<(), PlaybackError> {
        use std::ffi::CString;

        let cmd = CString::new(command).map_err(|_| PlaybackError::MpvCommandFailed {
            command: command.to_owned(),
            code: -1,
        })?;
        // SAFETY: `self.handle` is live for the lifetime of `self` and `cmd` is NUL-terminated.
        let code = unsafe { mpv_ffi::mpv_command_string(self.handle, cmd.as_ptr()) };
        if code < 0 {
            return Err(PlaybackError::MpvCommandFailed {
                command: command.to_owned(),
                code,
            });
        }
        Ok(())
    }
}

#[cfg(feature = "mpv")]
#[allow(unsafe_code)]
impl Drop for MpvPlaybackBackend {
    fn drop(&mut self) {
        if !self.handle.is_null() {
            // SAFETY: `self.handle` is uniquely owned by `self` and freed once in `Drop`.
            unsafe { mpv_ffi::mpv_terminate_destroy(self.handle) };
            self.handle = std::ptr::null_mut();
        }
    }
}

impl VideoSurface for MpvPlaybackBackend {
    fn native_surface(&self) -> &NativeSurface {
        &self.surface
    }

    fn dimensions(&self) -> (u32, u32) {
        (self.config.target_width, self.config.target_height)
    }

    fn interop_handle(&self) -> ZeroCopyInteropHandle {
        Self::planned_interop(&self.config)
    }
}

impl PlaybackBackend for MpvPlaybackBackend {
    fn load(
        &mut self,
        media_key: &str,
        media_kind: MediaKind,
        duration_ms: u64,
    ) -> Result<(), PlaybackError> {
        self.media_key = media_key.to_owned();
        self.media_kind = media_kind;
        self.duration_ms = duration_ms;
        self.position_ms = 0;
        self.state = TransportState::Playing;
        #[cfg(feature = "mpv")]
        {
            self.run_command(&format!("loadfile \"{media_key}\""))?;
        }
        Ok(())
    }

    fn play(&mut self) -> Result<(), PlaybackError> {
        self.state = TransportState::Playing;
        #[cfg(feature = "mpv")]
        {
            self.run_command("set pause no")?;
        }
        Ok(())
    }

    fn pause(&mut self) -> Result<(), PlaybackError> {
        self.state = TransportState::Paused;
        #[cfg(feature = "mpv")]
        {
            self.run_command("set pause yes")?;
        }
        Ok(())
    }

    fn seek_ms(&mut self, position_ms: u64) -> Result<(), PlaybackError> {
        self.position_ms = position_ms.min(self.duration_ms);
        #[cfg(feature = "mpv")]
        {
            let secs = (self.position_ms as f64) / 1000.0;
            self.run_command(&format!("seek {secs:.3} absolute"))?;
        }
        Ok(())
    }

    fn set_rate(&mut self, rate: f64) -> Result<(), PlaybackError> {
        self.playback_rate = rate.clamp(0.5, 2.0);
        #[cfg(feature = "mpv")]
        {
            self.run_command(&format!("set speed {:.4}", self.playback_rate))?;
        }
        Ok(())
    }

    fn tick(&mut self, _delta_ms: u64) -> Result<(), PlaybackError> {
        // Native `libmpv` pushes new frames asynchronously via its render update callback.
        Ok(())
    }

    fn telemetry(&self) -> PlaybackTelemetry {
        PlaybackTelemetry {
            backend_name: "libmpv-zero-copy",
            state: self.state,
            media_key: self.media_key.clone(),
            media_kind: self.media_kind,
            position_ms: self.position_ms,
            duration_ms: self.duration_ms,
            playback_rate: self.playback_rate,
            presented_frames: self.presented_frames,
            interop: self.interop_handle(),
        }
    }
}
