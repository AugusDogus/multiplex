use serde::{Deserialize, Serialize};

use crate::media::MediaKind;
use crate::playback::TierProfile;

/// Unified single-frame performance telemetry record ingested by `motel` and benchmarks.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MpxPerfFrame {
    pub platform: String,
    pub tier: TierProfile,
    pub frame_index: u64,
    pub timestamp_ms: u64,
    pub fps_milli: u32,
    pub frame_time_us: u32,
    pub draw_cmd_count: u32,
    pub mem_used_bytes: u64,
    pub mem_budget_bytes: u64,
    pub drift_ms: i32,
    pub buffer_health_ms: u32,
    pub dropped_frames: u32,
    pub active_media_kind: Option<MediaKind>,
}

impl MpxPerfFrame {
    /// Serializes this telemetry frame into a single-line `MPX_PERF {...}` log record.
    pub fn to_log_line(&self) -> Result<String, serde_json::Error> {
        let json = serde_json::to_string(self)?;
        Ok(format!("MPX_PERF {json}"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::playback::PlaybackDecision;

    #[test]
    fn perf_frame_serializes_single_line() -> Result<(), serde_json::Error> {
        let frame = MpxPerfFrame {
            platform: "gamecube".to_owned(),
            tier: TierProfile::Tier4,
            frame_index: 120,
            timestamp_ms: 2_000,
            fps_milli: 60_000,
            frame_time_us: 16_667,
            draw_cmd_count: 42,
            mem_used_bytes: 1_048_576,
            mem_budget_bytes: 25_165_824,
            drift_ms: -12,
            buffer_health_ms: 4_500,
            dropped_frames: 0,
            active_media_kind: Some(MediaKind::Movie),
        };

        let line = frame.to_log_line()?;
        assert!(line.starts_with("MPX_PERF {"));
        assert!(!line.contains('\n'));
        Ok(())
    }

    #[test]
    fn hls_transcode_enforces_wait_for_segments() {
        let decision = PlaybackDecision::hls_transcode(
            "https://pms.plex.direct:32400/video/:/transcode/universal/start.m3u8?path=/library/metadata/1",
            "sess-1",
            8_000,
            false,
        );
        match decision {
            PlaybackDecision::HlsTranscode {
                playlist_url,
                wait_for_segments,
                ..
            } => {
                assert!(wait_for_segments);
                assert!(playlist_url.contains("waitForSegments=1"));
            }
            _ => panic!("expected HlsTranscode"),
        }
    }
}
