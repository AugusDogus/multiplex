use serde::{Deserialize, Serialize};

/// Multiplex hardware capability tier (Tier 1 high-spec modern down to Tier 4 480i/p retro consoles).
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum TierProfile {
    Tier1,
    Tier2,
    Tier3,
    Tier4,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum VideoCodec {
    H264,
    Hevc,
    Av1,
    Vp9,
    Mpeg2,
    Mpeg4,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum AudioCodec {
    Aac,
    Ac3,
    Eac3,
    Opus,
    Flac,
    Mp3,
    Pcm,
    Dts,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ContainerFormat {
    Mp4,
    Mkv,
    Hls,
    MpegTs,
    Webm,
    Flac,
    Ogg,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum SubtitleFormat {
    Ass,
    Srt,
    Vtt,
    Pgs,
    DvbSub,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum HdrProfile {
    #[default]
    Sdr,
    Hdr10,
    Hdr10Plus,
    DolbyVision,
    Hlg,
}

/// Client decoder and rendering capability profile used to plan direct play vs transcode.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ClientPlaybackProfile {
    pub tier: TierProfile,
    pub video_codecs: Vec<VideoCodec>,
    pub audio_codecs: Vec<AudioCodec>,
    pub containers: Vec<ContainerFormat>,
    pub hdr_profiles: Vec<HdrProfile>,
    pub supports_ass_subtitles: bool,
    pub supports_direct_play: bool,
    pub supports_hls_fmp4: bool,
    pub max_width: u32,
    pub max_height: u32,
    pub max_fps: u16,
    pub max_bitrate_kbps: u32,
}

/// Concrete transport strategy chosen for a playback session.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "mode", rename_all = "snake_case")]
pub enum PlaybackDecision {
    DirectPlay {
        stream_url: String,
        container: ContainerFormat,
    },
    DirectStream {
        stream_url: String,
        container: ContainerFormat,
        audio_codec: AudioCodec,
    },
    HlsTranscode {
        playlist_url: String,
        session_id: String,
        wait_for_segments: bool,
        max_video_bitrate_kbps: u32,
        burn_in_subtitles: bool,
    },
}

impl PlaybackDecision {
    /// Builds an HLS transcode decision enforcing `waitForSegments=1` by default so Plex
    /// does not return an empty playlist before the first segment is ready.
    #[must_use]
    pub fn hls_transcode(
        base_playlist_url: &str,
        session_id: impl Into<String>,
        max_video_bitrate_kbps: u32,
        burn_in_subtitles: bool,
    ) -> Self {
        let playlist_url = if base_playlist_url.contains("waitForSegments=") {
            base_playlist_url.to_owned()
        } else if base_playlist_url.contains('?') {
            format!("{base_playlist_url}&waitForSegments=1")
        } else {
            format!("{base_playlist_url}?waitForSegments=1")
        };

        Self::HlsTranscode {
            playlist_url,
            session_id: session_id.into(),
            wait_for_segments: true,
            max_video_bitrate_kbps,
            burn_in_subtitles,
        }
    }
}

/// Client request describing what to play, from where, and under which capability profile.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PlaybackIntent {
    pub media_rating_key: String,
    pub server_machine_id: String,
    pub offset_ms: u64,
    pub auto_play: bool,
    pub audio_stream_id: Option<u64>,
    pub subtitle_stream_id: Option<u64>,
    pub max_bitrate_kbps: Option<u32>,
    pub profile: ClientPlaybackProfile,
    pub decision: PlaybackDecision,
}
