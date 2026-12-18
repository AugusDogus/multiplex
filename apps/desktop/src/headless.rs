//! Headless PNG capture, timing, and element-tree verification helpers for Rune.

use std::path::Path;
use std::time::{Duration, Instant};

use rune::render::{Gpu, Offscreen, Renderer, write_png};
use rune::{Runtime, a11y};
use thiserror::Error;

use crate::state::DesktopState;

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
