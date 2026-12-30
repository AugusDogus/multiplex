//! Headless PNG capture, timing, and element-tree verification helpers for Rune.

use std::path::Path;
use std::time::{Duration, Instant};

use rune::render::{Gpu, Offscreen, Renderer, write_png};
use rune::{Runtime, a11y};
use thiserror::Error;

use crate::{
    in_window::{InWindowPlayer, LivePlayer},
    playback::{PlaybackBackend, PlaybackTelemetry, TransportState},
    state::DesktopState,
};

/// Typed errors returned by headless capture and PNG verification helpers.
#[derive(Debug, Error)]
pub enum HeadlessError {
    #[error(
        "no headless GPU adapter available (Vulkan / Metal / DX12 / software adapter required)"
    )]
    NoGpuAdapter,

    #[error("failed to write PNG output to {path}: {source}")]
    PngWrite {
        path: String,
        #[source]
        source: std::io::Error,
    },

    #[error("failed to read back PNG bytes from {path}: {source}")]
    PngRead {
        path: String,
        #[source]
        source: std::io::Error,
    },

    #[error("invalid PNG output at {path}: {reason}")]
    InvalidPng { path: String, reason: String },
}

/// Metrics produced by a single headless PNG render.
#[derive(Debug, Clone)]
pub struct HeadlessCaptureReport {
    pub width: u32,
    pub height: u32,
    pub png_bytes: usize,
    pub frame_ms: f64,
    pub render_and_readback_ms: f64,
    pub total_ms: f64,
    pub distinct_rgb_samples: usize,
    pub renderer: &'static str,
}

/// Renders the current `Runtime<DesktopState>` headlessly to a PNG file via Rune's
/// real offscreen GPU renderer, returning exact timings and pixel-variance telemetry.
pub fn render_headless_png(
    rt: &mut Runtime<DesktopState>,
    width: u32,
    height: u32,
    path: &Path,
) -> Result<HeadlessCaptureReport, HeadlessError> {
    let total_start = Instant::now();
    let Some(gpu) = Gpu::test_headless() else {
        return Err(HeadlessError::NoGpuAdapter);
    };

    let target = Offscreen::new(&gpu.device, width, height);
    let mut renderer = Renderer::new(&gpu.device, target.format());
    rt.set_srgb_blend(renderer.srgb_blend());

    let frame_start = Instant::now();
    rt.frame(0.0);
    // Settle initial layout & spring tracks cleanly on virtual time.
    for _ in 0..4 {
        rt.frame(1.0 / 60.0);
    }
    let frame_elapsed = frame_start.elapsed();

    let render_start = Instant::now();
    renderer.render_runtime_to_offscreen(&gpu.device, &gpu.queue, &target, rt);
    let rgba = target.read(&gpu.device);
    let render_elapsed = render_start.elapsed();

    write_png(path, width, height, &rgba).map_err(|source| HeadlessError::PngWrite {
        path: path.display().to_string(),
        source,
    })?;

    let encoded = std::fs::read(path).map_err(|source| HeadlessError::PngRead {
        path: path.display().to_string(),
        source,
    })?;
    verify_png_header(&encoded, width, height, path)?;

    let distinct_rgb_samples = count_distinct_rgb_samples(&rgba);
    let total_elapsed = total_start.elapsed();

    Ok(HeadlessCaptureReport {
        width,
        height,
        png_bytes: encoded.len(),
        frame_ms: duration_ms(frame_elapsed),
        render_and_readback_ms: duration_ms(render_elapsed),
        total_ms: duration_ms(total_elapsed),
        distinct_rgb_samples,
        renderer: "rune-gpu-offscreen",
    })
}

/// Validates the PNG magic signature and IHDR width/height fields.
pub fn verify_png_header(
    bytes: &[u8],
    expected_w: u32,
    expected_h: u32,
    path: &Path,
) -> Result<(), HeadlessError> {
    const PNG_SIG: [u8; 8] = [0x89, b'P', b'N', b'G', 0x0D, 0x0A, 0x1A, 0x0A];
    if bytes.len() < 33 || bytes[..8] != PNG_SIG {
        return Err(HeadlessError::InvalidPng {
            path: path.display().to_string(),
            reason: String::from("missing PNG magic header"),
        });
    }
    if &bytes[12..16] != b"IHDR" {
        return Err(HeadlessError::InvalidPng {
            path: path.display().to_string(),
            reason: String::from("first chunk is not IHDR"),
        });
    }
    let w = u32::from_be_bytes([bytes[16], bytes[17], bytes[18], bytes[19]]);
    let h = u32::from_be_bytes([bytes[20], bytes[21], bytes[22], bytes[23]]);
    if w != expected_w || h != expected_h {
        return Err(HeadlessError::InvalidPng {
            path: path.display().to_string(),
            reason: format!("IHDR dimensions {w}x{h} != expected {expected_w}x{expected_h}"),
        });
    }
    Ok(())
}

/// Returns the accessibility/element tree dump from Rune's semantic tree.
#[must_use]
pub fn accessibility_dump(rt: &Runtime<DesktopState>) -> a11y::TreeUpdate {
    rt.accessibility_tree()
}

/// Returns Rune's structured accessibility JSON string for agent inspection.
#[must_use]
pub fn accessibility_json_string(rt: &Runtime<DesktopState>) -> String {
    rt.accessibility_json().to_string()
}

fn duration_ms(d: Duration) -> f64 {
    d.as_secs_f64() * 1000.0
}

fn count_distinct_rgb_samples(rgba: &[u8]) -> usize {
    let mut seen = std::collections::HashSet::new();
    // Sample every 17th pixel across the frame to detect non-uniform cinema rendering quickly.
    for chunk in rgba.as_chunks::<4>().0.iter().step_by(17) {
        let packed = (u32::from(chunk[0]) << 16) | (u32::from(chunk[1]) << 8) | u32::from(chunk[2]);
        seen.insert(packed);
        if seen.len() >= 128 {
            break;
        }
    }
    seen.len()
}

#[derive(Debug, Error)]
pub enum PlayerCaptureError {
    #[error(transparent)]
    Plex(#[from] crate::net::Error),
    #[error(transparent)]
    Decode(#[from] crate::playback::PlaybackError),
    #[error(transparent)]
    Render(#[from] HeadlessError),
    #[error("Select a playable movie or episode using --rating-key")]
    Selection,
    #[error("No video frame arrived at the requested position. Check the media and seek time.")]
    Timeout,
    #[error(
        "No caption was decoded from embedded track {0} before capture ended. Try a different --seek-secs or --select-subtitle index."
    )]
    NoCaption(u32),
}

pub enum CaptureSubtitle {
    Text(String),
    Embedded(u32),
}

pub(crate) fn capture_frame(
    player: &mut InWindowPlayer,
    position: u64,
    track: Option<u32>,
) -> Result<(PlaybackTelemetry, Option<String>), PlayerCaptureError> {
    player.pause()?;
    let deadline = Instant::now() + Duration::from_secs(20);
    let mut sought = None;
    loop {
        player.tick(0)?;
        let tel = player.telemetry();
        if player.ready() && tel.presented_frames > 0 && sought.is_none() {
            if let Some(index) = track {
                player.subtitle(Some(
                    i32::try_from(index)
                        .map_err(|_| crate::playback::PlaybackError::MissingTrack)?,
                ))?;
            } else if position == 0 {
                return Ok((tel, None));
            }
            sought = Some(tel.presented_frames);
            player.seek_ms(position)?;
            if track.is_some() {
                // Run the clock through dialogue gaps. Only the text sink supplies this cue.
                player.play()?;
            }
        } else if sought.is_some_and(|before| tel.presented_frames > before) {
            if track.is_none() && tel.position_ms.abs_diff(position) < 1000 {
                return Ok((tel, None));
            }
            if track.is_some()
                && tel.position_ms >= position
                && let Some(cue) = player.caption()
            {
                player.pause()?;
                return Ok((player.telemetry(), Some(cue)));
            }
        }
        if Instant::now() >= deadline || tel.state == TransportState::Idle {
            if let Some(index) = track
                && sought.is_some_and(|before| tel.presented_frames > before)
            {
                return Err(PlayerCaptureError::NoCaption(index));
            }
            return Err(PlayerCaptureError::Timeout);
        }
        std::thread::sleep(Duration::from_millis(10));
    }
}

pub fn capture_player(
    session: &crate::net::Session,
    key: Option<&str>,
    position: u64,
    path: &Path,
    subtitle: Option<CaptureSubtitle>,
) -> Result<HeadlessCaptureReport, PlayerCaptureError> {
    use crate::{
        DEFAULT_WINDOW_SIZE, headless_runtime,
        state::{WatchTogetherState, media_item_duration_ms, media_item_title},
    };
    let catalog = session.catalog()?;
    let item = match key {
        Some(key) => session.library_item(key)?,
        None => catalog
            .shelves
            .iter()
            .flat_map(|s| &s.items)
            .find(|i| {
                matches!(
                    i,
                    mpx_protocol::MediaItem::Movie(_) | mpx_protocol::MediaItem::Tv(_)
                )
            })
            .cloned()
            .ok_or(PlayerCaptureError::Selection)?,
    };
    if !matches!(
        item,
        mpx_protocol::MediaItem::Movie(_) | mpx_protocol::MediaItem::Tv(_)
    ) {
        return Err(PlayerCaptureError::Selection);
    }
    let url = session.playback_url(&catalog, &item)?;
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state
        .hydrate(catalog, WatchTogetherState::empty(session.device(), &[]));
    rt.state.show_transport_overlay = true;
    rt.state.cinema = crate::state::Cinema::new(
        rune::NativeSurface::new(),
        session.playback_details(item.key())?,
    );
    let track = match subtitle {
        Some(CaptureSubtitle::Embedded(index)) => Some(index),
        _ => None,
    };
    let transcode =
        (url.path() == "/video/:/transcode/universal/start.m3u8").then(uuid::Uuid::new_v4);
    let url = if let Some(id) = transcode {
        let hls = session.hls(
            item.key(),
            crate::quality::Quality::Original,
            id,
            crate::quality::Subtitles::Off,
            0,
        )?;
        session.prime_transcode(&hls)?;
        hls
    } else {
        url
    };
    let result = (|| {
        let mut player = InWindowPlayer::new(rt.state.cinema.surface.clone())?;
        player.audio(0, true);
        player.load(
            url.as_str(),
            item.media_kind(),
            media_item_duration_ms(&item),
        )?;
        let (mut tel, caption) = capture_frame(&mut player, position, track)?;
        rt.state.cinema.caption = match subtitle {
            Some(CaptureSubtitle::Text(text)) => Some(text),
            _ => caption,
        };
        tel.media_key = item.key().into();
        rt.state.player = Some((media_item_title(&item), tel));
        Ok(render_headless_png(
            &mut rt,
            DEFAULT_WINDOW_SIZE.0 as u32,
            DEFAULT_WINDOW_SIZE.1 as u32,
            path,
        )?)
    })();
    if let Some(id) = transcode {
        session.stop_transcode(id)?;
    }
    result
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::playback::PlaybackBackend;
    use rune::native_surface::{ByteFrame, ColorInfo, Format};

    /// A light gray film, in the 8 and 10 bits a color that players hand over.
    #[test]
    fn films_of_8_and_10_bits_show_a_picture() -> Result<(), Box<dyn std::error::Error>> {
        const SIDE: u32 = 64;
        let samples = (SIDE * SIDE) as usize;
        for (format, light, neutral) in [
            (Format::Nv12Video, vec![200], vec![128]),
            (
                Format::P010Video,
                (800_u16 << 6).to_le_bytes().to_vec(),
                (512_u16 << 6).to_le_bytes().to_vec(),
            ),
        ] {
            let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.0);
            rt.state.cinema.surface.push_bytes(
                ByteFrame {
                    width: SIDE,
                    height: SIDE,
                    format,
                    color: ColorInfo::default(),
                    planes: [light.repeat(samples), neutral.repeat(samples / 2)],
                },
                1,
            )?;
            rt.state.player = Some(("Film".into(), rt.state.video.telemetry()));
            let dir = tempfile::tempdir()?;
            let path = dir.path().join("film.png");
            render_headless_png(&mut rt, 1280, 720, &path)?;
            let shown = image::open(&path)?.to_rgb8().get_pixel(640, 360).0;
            assert!(
                shown.iter().all(|c| *c > 150),
                "{format:?} is drawn as {shown:?}"
            );
        }
        Ok(())
    }
}
