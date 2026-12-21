//! Video surface and playback backend abstraction for Multiplex v2 desktop.
//!
//! Provides:
//! - [`VideoSurface`]: presents decoded frames into Rune's [`NativeSurface`] without
//!   rebuilding the UI element tree.
//! - [`PlaybackBackend`]: typed control interface shared by deterministic test playback
//!   and native hardware-accelerated `libmpv` playback.
//! - [`MockVideoSurface`]: deterministic RGBA/BGRA cinema test-pattern generator for
//!   headless agent PNG verification and CI.
//! - [`MpvIpcBackend`]: external mpv player controlled over private JSON IPC.

use serde_json::{Value, json};
use std::{
    io::{BufRead, BufReader, Write},
    process::{Child, Command, Stdio},
    time::{Duration, Instant},
};
#[cfg(unix)]
type Pipe = std::os::unix::net::UnixStream;
#[cfg(windows)]
type Pipe = std::fs::File;
use mpx_protocol::MediaKind;
use mpx_tokens::DARK;
use rune::NativeSurface;
use rune::native_surface::{ByteFrame, ColorInfo, Format};
use thiserror::Error;

/// Typed errors returned by playback backends and video surfaces.
#[derive(Debug, Error, Clone, PartialEq, Eq)]
pub enum PlaybackError {
    #[error("The selected track is missing from this video. Try a different track.")]
    MissingTrack,
    #[error(
        "No readable timed captions were found. Choose another track or check that the file is valid SRT, WebVTT, ASS or SSA."
    )]
    SubtitleFormat,
    #[error("GStreamer could not {0}. Check the media and installed playback plugins.")]
    Pipeline(&'static str),
    #[error(
        "invalid video surface dimensions: {width}x{height} (must be non-zero even dimensions)"
    )]
    InvalidDimensions { width: u32, height: u32 },

    #[error("In-process rendering is unavailable. Use mpv JSON IPC for playback.")]
    MpvFeatureDisabled,
    #[error("Could not launch mpv. Install mpv on PATH and retry.")]
    Launch,
    #[error("mpv IPC failed. Restart playback and check the player installation.")]
    Ipc,
    #[error("mpv rejected {0}. Check that the media is playable.")]
    Rejected(&'static str),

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
    /// mpv renders to its own native window. No texture crosses IPC.
    ExternalWindow,
    /// Linux: `VK_EXT_external_memory_dma_buf` + `DRM_FORMAT_MOD_*` plane descriptors
    /// imported via `rune::native_surface::linux`.
    LinuxVulkanDmaBuf {
        drm_fourcc: u32,
        modifier: u64,
        plane_count: u8,
    },
    /// macOS: `CVPixelBufferRef` / `IOSurfaceID` imported zero-copy through
    /// `CVMetalTextureCache` via `rune::native_surface::macos`.
    MacOsMetalIoSurface {
        io_surface_id: u32,
        pixel_format: u32,
    },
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
    /// Playable time cached ahead of the current position.
    pub buffered_ms: u64,
    pub volume: u8,
    pub muted: bool,
    pub playback_rate: f64,
    pub presented_frames: u64,
    pub interop: ZeroCopyInteropHandle,
}

pub(crate) enum SeekTarget {
    Relative(i64),
    Absolute(u64),
}

impl SeekTarget {
    pub fn resolve(self, tel: &PlaybackTelemetry) -> u64 {
        match self {
            Self::Relative(delta) => tel.position_ms.saturating_add_signed(delta),
            Self::Absolute(position) => position,
        }
        .min(tel.duration_ms)
    }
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
pub trait PlaybackBackend {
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

    /// Adjusts playback speed. SyncPlay limits drift corrections before calling this backend.
    fn set_rate(&mut self, rate: f64) -> Result<(), PlaybackError>;

    /// Advances deterministic media time by `delta_ms` and pushes a fresh frame when needed.
    fn tick(&mut self, delta_ms: u64) -> Result<(), PlaybackError>;

    /// Returns current playback telemetry and interop metadata.
    fn telemetry(&self) -> PlaybackTelemetry;
}

/// Deterministic software frame generator for headless agent PNG verification and CI.
///
/// Generates repeatable BGRA frames from the loaded title's procedural artwork plus an
/// accent media-kind progress line, so PNG captures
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
    pub(crate) volume: u8,
    pub(crate) muted: bool,
    presented_frames: u64,
    base_frame: Vec<u8>,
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
            volume: 75,
            muted: false,
            playback_rate: 1.0,
            presented_frames: 0,
            base_frame: Vec::new(),
        };
        this.paint_base_frame();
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

    /// Paints the loaded title's procedural artwork as the BGRA base frame.
    fn paint_base_frame(&mut self) {
        let art = crate::artwork::Artwork::new(&self.media_key, self.media_kind);
        let mut bytes = art.paint_rgba(self.width, self.height);
        // Rune Format::Bgra expects memory order B, G, R, A.
        for px in bytes.as_chunks_mut::<4>().0 {
            px.swap(0, 2);
        }
        self.base_frame = bytes;
    }

    /// Generates and pushes one deterministic BGRA cinema frame to `self.surface`: the title's
    /// artwork with a thin key-colored progress line along the bottom edge.
    pub fn push_deterministic_frame(&mut self) -> Result<(), PlaybackError> {
        let w = self.width as usize;
        let h = self.height as usize;
        let stride = w * 4;
        let mut bytes = self.base_frame.clone();
        let [ar, ag, ab] = Self::accent_for_kind(self.media_kind);
        let progress_x = (self.position_ms.min(self.duration_ms) * (w as u64))
            .checked_div(self.duration_ms)
            .map_or(w / 2, |px| px as usize);
        let band = (h / 60).max(2);
        for y in h - band..h {
            for x in 0..progress_x.min(w) {
                let px = y * stride + x * 4;
                bytes[px] = ab;
                bytes[px + 1] = ag;
                bytes[px + 2] = ar;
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
        self.surface.push_bytes(frame, frame_id).map_err(|err| {
            PlaybackError::SurfacePushFailed {
                reason: format!("{err:?}"),
            }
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
        self.paint_base_frame();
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
            self.position_ms = self
                .position_ms
                .saturating_add(scaled)
                .min(self.duration_ms);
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
            buffered_ms: 0,
            volume: self.volume,
            muted: self.muted,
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

/// Layout descriptors for a future in-process texture importer. These do not
/// represent live textures, and never require linking libmpv.
pub struct MpvPlaybackBackend;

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

    pub fn new(config: MpvRenderContextConfig) -> Result<Self, PlaybackError> {
        if config.target_width == 0 || config.target_height == 0 {
            return Err(PlaybackError::InvalidDimensions {
                width: config.target_width,
                height: config.target_height,
            });
        }
        Err(PlaybackError::MpvFeatureDisabled)
    }
}

// Own the process from the instant spawn succeeds, including failed IPC setup.
struct PlayerProcess(Child);
impl Drop for PlayerProcess {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}

pub struct MpvIpcBackend {
    pipe: BufReader<Pipe>,
    _process: PlayerProcess,
    _dir: tempfile::TempDir,
    info: PlaybackTelemetry,
    serial: u64,
    has_playhead: bool,
    seeking: bool,
    paused_for_cache: bool,
    emulator: Option<String>,
}

fn command_data(operation: &'static str, reply: &Value) -> Result<Value, PlaybackError> {
    match reply["error"].as_str() {
        Some("success") => Ok(reply["data"].clone()),
        // mpv may temporarily lose its playhead while seeking or buffering.
        Some("property unavailable") if operation == "position" => Ok(Value::Null),
        _ => Err(PlaybackError::Rejected(operation)),
    }
}

impl MpvIpcBackend {
    pub fn launch() -> Result<Self, PlaybackError> {
        Self::spawn(Command::new("mpv"), None)
    }
    pub(crate) fn for_session(session: &crate::net::Session) -> Result<Self, PlaybackError> {
        Self::spawn(Command::new("mpv"), session.emulator_origin())
    }
    fn spawn(mut command: Command, emulator: Option<&str>) -> Result<Self, PlaybackError> {
        let dir = tempfile::tempdir().map_err(|_| PlaybackError::Ipc)?;
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            std::fs::set_permissions(dir.path(), std::fs::Permissions::from_mode(0o700))
                .map_err(|_| PlaybackError::Ipc)?;
        }
        #[cfg(unix)]
        let path = dir.path().join("mpv.sock");
        #[cfg(windows)]
        let path =
            std::path::PathBuf::from(format!(r"\\.\pipe\multiplex-{}", uuid::Uuid::new_v4()));
        let mut process = PlayerProcess(
            command
                .env_remove("MPX_PLEX_TOKEN")
                .args([
                    "--no-config",
                    "--idle=yes",
                    "--no-terminal",
                    "--hwdec=auto-safe",
                    "--image-display-duration=inf",
                    "--no-ytdl",
                    "--tls-verify=yes",
                    "--network-timeout=8",
                    "--no-load-scripts",
                    "--no-resume-playback",
                    "--title=Multiplex",
                ])
                .arg(format!("--input-ipc-server={}", path.display()))
                .stdin(Stdio::null())
                .stdout(Stdio::null())
                .stderr(Stdio::null())
                .spawn()
                .map_err(|_| PlaybackError::Launch)?,
        );
        let start = Instant::now();
        let pipe = loop {
            #[cfg(unix)]
            let connection = Pipe::connect(&path);
            #[cfg(windows)]
            let connection = std::fs::OpenOptions::new()
                .read(true)
                .write(true)
                .open(&path);
            if let Ok(stream) = connection {
                break stream;
            }
            if start.elapsed() > Duration::from_secs(4)
                || process
                    .0
                    .try_wait()
                    .map_err(|_| PlaybackError::Ipc)?
                    .is_some()
            {
                return Err(PlaybackError::Ipc);
            }
            std::thread::sleep(Duration::from_millis(15));
        };
        #[cfg(unix)]
        {
            pipe.set_read_timeout(Some(Duration::from_secs(10)))
                .map_err(|_| PlaybackError::Ipc)?;
            pipe.set_write_timeout(Some(Duration::from_secs(2)))
                .map_err(|_| PlaybackError::Ipc)?;
        }
        let mut player = Self {
            pipe: BufReader::new(pipe),
            _process: process,
            _dir: dir,
            serial: 0,
            has_playhead: false,
            seeking: false,
            paused_for_cache: false,
            emulator: emulator.map(str::to_owned),
            info: PlaybackTelemetry {
                backend_name: "mpv",
                state: TransportState::Idle,
                media_key: String::new(),
                media_kind: MediaKind::Movie,
                position_ms: 0,
                duration_ms: 0,
                buffered_ms: 0,
                volume: 100,
                muted: false,
                playback_rate: 1.0,
                presented_frames: 0,
                interop: ZeroCopyInteropHandle::ExternalWindow,
            },
        };
        // Read updates alongside existing IPC replies without extra round trips per frame.
        for (id, name) in [
            "volume",
            "mute",
            "demuxer-cache-duration",
            "seeking",
            "paused-for-cache",
        ]
        .iter()
        .enumerate()
        {
            player.command("observe playback", json!(["observe_property", id, name]))?;
        }
        Ok(player)
    }

    fn receive(&mut self) -> Result<Value, PlaybackError> {
        let mut line = String::new();
        self.pipe
            .read_line(&mut line)
            .map_err(|_| PlaybackError::Ipc)?;
        let value: Value = serde_json::from_str(&line).map_err(|_| PlaybackError::Ipc)?;
        if value["event"] == "property-change" {
            let data = &value["data"];
            match value["name"].as_str() {
                Some("volume") => {
                    if let Some(level) = data.as_f64() {
                        self.info.volume = level.round().clamp(0.0, 100.0) as u8;
                    }
                }
                Some("mute") => {
                    if let Some(muted) = data.as_bool() {
                        self.info.muted = muted;
                    }
                }
                Some("seeking") => self.seeking = data == true,
                Some("paused-for-cache") => self.paused_for_cache = data == true,
                Some("demuxer-cache-duration") => {
                    self.info.buffered_ms = (data.as_f64().unwrap_or_default() * 1000.0) as u64;
                }
                _ => {}
            }
        }
        if value["event"] == "end-file" {
            self.info.state = TransportState::Idle;
            if value["reason"] == "error" {
                return Err(PlaybackError::Rejected("loadfile"));
            }
        }
        Ok(value)
    }
    fn command(&mut self, operation: &'static str, command: Value) -> Result<Value, PlaybackError> {
        self.serial += 1;
        writeln!(
            self.pipe.get_mut(),
            "{}",
            json!({"command":command,"request_id":self.serial})
        )
        .map_err(|_| PlaybackError::Ipc)?;
        loop {
            let reply = self.receive()?;
            if reply["request_id"] == self.serial {
                return command_data(operation, &reply);
            }
        }
    }
    pub(crate) fn can_play(&self) -> bool {
        self.has_playhead && !self.seeking && !self.paused_for_cache
    }
    pub(crate) fn sample_position(&mut self) -> Result<Option<u64>, PlaybackError> {
        if self.info.state == TransportState::Idle {
            return Ok(None);
        }
        let reply = self.command("position", json!(["get_property", "time-pos"]))?;
        if self.info.state == TransportState::Idle || reply.is_null() {
            return Ok(None);
        }
        let seconds = reply.as_f64().ok_or(PlaybackError::Ipc)?;
        self.info.position_ms = (seconds * 1000.0).round() as u64;
        Ok(Some(self.info.position_ms))
    }
    pub(crate) fn set_audio(&mut self, volume: u8, muted: bool) -> Result<(), PlaybackError> {
        self.command("volume", json!(["set_property", "volume", volume]))?;
        self.command("mute", json!(["set_property", "mute", muted]))?;
        Ok(())
    }
    pub fn audio_track(&mut self, id: u32) -> Result<(), PlaybackError> {
        self.command("audio track", json!(["set_property", "aid", id]))?;
        Ok(())
    }
    pub(crate) fn add_subtitle(&mut self, url: &str) -> Result<(), PlaybackError> {
        self.command("external subtitles", json!(["sub-add", url, "select"]))?;
        Ok(())
    }
    pub fn subtitle_track(&mut self, id: Option<u32>) -> Result<(), PlaybackError> {
        self.command(
            "subtitle track",
            json!(["set_property", "sid", id.map_or(json!("no"), Value::from)]),
        )?;
        Ok(())
    }
    pub fn cycle_track(&mut self, audio: bool) -> Result<(), PlaybackError> {
        self.command(
            "track switch",
            json!(["cycle", if audio { "aid" } else { "sid" }]),
        )?;
        Ok(())
    }
}

impl PlaybackBackend for MpvIpcBackend {
    fn load(&mut self, key: &str, kind: MediaKind, duration_ms: u64) -> Result<(), PlaybackError> {
        let url = url::Url::parse(key).map_err(|_| PlaybackError::Rejected("media URL"))?;
        let allowed = match &self.emulator {
            Some(origin) => url.origin().ascii_serialization() == *origin,
            None => url.scheme() == "https",
        };
        if !allowed {
            return Err(PlaybackError::Rejected("media URL"));
        }
        self.has_playhead = false;
        self.command("loadfile", json!(["loadfile", key, "replace"]))?;
        let start = Instant::now();
        while self.receive()?["event"] != "file-loaded" {
            if start.elapsed() > Duration::from_secs(15) {
                return Err(PlaybackError::Rejected("loadfile"));
            }
        }
        // Never store a signed URL or expose the account token in telemetry.
        self.info.media_key = url.path().to_owned();
        self.info.media_kind = kind;
        self.info.duration_ms = duration_ms;
        self.info.position_ms = 0;
        self.set_rate(1.0)?;
        self.play()
    }
    fn play(&mut self) -> Result<(), PlaybackError> {
        self.command("play", json!(["set_property", "pause", false]))?;
        self.info.state = TransportState::Playing;
        Ok(())
    }
    fn pause(&mut self) -> Result<(), PlaybackError> {
        self.command("pause", json!(["set_property", "pause", true]))?;
        self.info.state = TransportState::Paused;
        Ok(())
    }
    fn seek_ms(&mut self, ms: u64) -> Result<(), PlaybackError> {
        self.command(
            "seek",
            json!(["seek", ms as f64 / 1000.0, "absolute+exact"]),
        )?;
        self.info.position_ms = ms;
        Ok(())
    }
    fn set_rate(&mut self, rate: f64) -> Result<(), PlaybackError> {
        let rate = rate.clamp(0.5, 2.0);
        self.command("speed", json!(["set_property", "speed", rate]))?;
        self.info.playback_rate = rate;
        Ok(())
    }
    fn tick(&mut self, _delta_ms: u64) -> Result<(), PlaybackError> {
        self.has_playhead = self.sample_position()?.is_some();
        if !self.has_playhead {
            return Ok(());
        }
        let paused = self.command("pause", json!(["get_property", "pause"]))?;
        if self.info.state != TransportState::Idle {
            self.info.state = if paused == true {
                TransportState::Paused
            } else {
                TransportState::Playing
            };
        }
        Ok(())
    }
    fn telemetry(&self) -> PlaybackTelemetry {
        self.info.clone()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn unavailable_position_is_transient_but_other_errors_are_fatal() {
        let unavailable = json!({"error":"property unavailable"});
        assert_eq!(command_data("position", &unavailable), Ok(Value::Null));
        assert_eq!(
            command_data("position", &json!({"error":"success","data":null})),
            Ok(Value::Null)
        );
        assert_eq!(
            command_data("pause", &unavailable),
            Err(PlaybackError::Rejected("pause"))
        );
        assert_eq!(
            command_data("position", &json!({"error":"failure"})),
            Err(PlaybackError::Rejected("position"))
        );
    }
    #[test]
    #[ignore = "requires mpv on PATH and MPX_TEST_MPV_EMULATOR"]
    fn mpv_ipc_playback() -> Result<(), Box<dyn std::error::Error>> {
        let origin = std::env::var("MPX_TEST_MPV_EMULATOR")?;
        let client = crate::net::Client::new(Some(&origin))?;
        let pin = client.pin()?;
        client.approve_local(&pin)?;
        let session = client.poll(&pin)?.ok_or("missing emulator session")?;
        let catalog = session.catalog()?;
        let mut command = Command::new("mpv");
        command.args(["--vo=null", "--ao=null"]);
        let mut player = MpvIpcBackend::spawn(command, session.emulator_origin())?;
        assert!(
            player
                .load("http://example.invalid/stream", MediaKind::Movie, 1000)
                .is_err()
        );
        for index in [3, 0] {
            let item = &catalog.shelves[index].items[0];
            let url = session.playback_url(&catalog, item)?;
            player.load(
                url.as_str(),
                item.media_kind(),
                crate::state::media_item_duration_ms(item),
            )?;
            assert!(!player.telemetry().media_key.contains("Token"));
            player.pause()?;
            player.seek_ms(1_000)?;
            player.set_rate(1.2)?;
            player.tick(0)?;
            assert_eq!(player.telemetry().playback_rate, 1.2);
            assert_eq!(player.telemetry().state, TransportState::Paused);
            player.subtitle_track(None)?;
            player.audio_track(1)?;
            player.play()?;
        }
        Ok(())
    }
}
