use serde::{Deserialize, Serialize};

use crate::playback::{AudioCodec, HdrProfile, SubtitleFormat, VideoCodec};

/// First-class Multiplex v2 media kinds.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum MediaKind {
    Movie,
    Tv,
    LiveTv,
    Music,
    Photo,
}

/// Relative Plex artwork keys resolved against a verified server endpoint.
#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ArtworkRef {
    pub thumb: Option<String>,
    pub art: Option<String>,
    pub banner: Option<String>,
    pub clear_logo: Option<String>,
}

/// Individual elementary stream descriptor inside a media part.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "streamType", rename_all = "snake_case")]
pub enum MediaStreamKind {
    Video {
        codec: VideoCodec,
        width: u32,
        height: u32,
        frame_rate_milli: u32,
        bitrate_kbps: Option<u32>,
        hdr: HdrProfile,
    },
    Audio {
        codec: AudioCodec,
        channels: u8,
        sample_rate_hz: Option<u32>,
        bitrate_kbps: Option<u32>,
        language: Option<String>,
    },
    Subtitle {
        format: SubtitleFormat,
        language: Option<String>,
        forced: bool,
        embedded: bool,
    },
}

/// Track/stream entry attached to a playable item.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MediaStream {
    pub id: u64,
    pub title: Option<String>,
    pub is_default: bool,
    pub is_selected: bool,
    pub kind: MediaStreamKind,
}

/// Movie catalog item.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MovieItem {
    pub rating_key: String,
    pub server_machine_id: String,
    pub title: String,
    pub original_title: Option<String>,
    pub year: Option<u16>,
    pub duration_ms: u64,
    pub view_offset_ms: u64,
    pub summary: Option<String>,
    pub content_rating: Option<String>,
    pub genres: Vec<String>,
    pub part_key: String,
    pub streams: Vec<MediaStream>,
    pub artwork: ArtworkRef,
}

/// TV Show series container.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct TvSeries {
    pub rating_key: String,
    pub server_machine_id: String,
    pub title: String,
    pub year: Option<u16>,
    pub summary: Option<String>,
    pub season_count: u32,
    pub episode_count: u32,
    pub artwork: ArtworkRef,
}

/// TV Show season container.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct TvSeason {
    pub rating_key: String,
    pub series_rating_key: String,
    pub season_index: u32,
    pub title: String,
    pub episode_count: u32,
    pub artwork: ArtworkRef,
}

/// Playable TV episode.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct TvEpisode {
    pub rating_key: String,
    pub server_machine_id: String,
    pub series_rating_key: String,
    pub season_rating_key: String,
    pub series_title: String,
    pub season_index: u32,
    pub episode_index: u32,
    pub title: String,
    pub duration_ms: u64,
    pub view_offset_ms: u64,
    pub next_episode_rating_key: Option<String>,
    pub part_key: String,
    pub streams: Vec<MediaStream>,
    pub artwork: ArtworkRef,
}

/// Live TV channel metadata.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LiveTvChannel {
    pub channel_key: String,
    pub server_machine_id: String,
    pub number: String,
    pub call_sign: String,
    pub title: String,
    pub is_hd: bool,
    pub artwork: ArtworkRef,
}

/// Electronic Program Guide airing window for a Live TV channel.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct EpgAiring {
    pub airing_id: String,
    pub channel_key: String,
    pub title: String,
    pub subtitle: Option<String>,
    pub starts_at_ms: u64,
    pub ends_at_ms: u64,
    pub is_live: bool,
    pub season_number: Option<u32>,
    pub episode_number: Option<u32>,
}

/// Active Live TV tuner session.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct TunerStream {
    pub session_id: String,
    pub channel_key: String,
    pub tuner_device_id: String,
    pub stream_url: String,
    pub bitrate_kbps: Option<u32>,
}

/// Music artist entity.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MusicArtist {
    pub rating_key: String,
    pub server_machine_id: String,
    pub name: String,
    pub summary: Option<String>,
    pub genres: Vec<String>,
    pub artwork: ArtworkRef,
}

/// Music album entity.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MusicAlbum {
    pub rating_key: String,
    pub artist_rating_key: String,
    pub artist_name: String,
    pub title: String,
    pub year: Option<u16>,
    pub track_count: u32,
    pub artwork: ArtworkRef,
}

/// Playable music track.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MusicTrack {
    pub rating_key: String,
    pub server_machine_id: String,
    pub artist_rating_key: String,
    pub album_rating_key: String,
    pub artist_name: String,
    pub album_title: String,
    pub title: String,
    pub disc_number: u16,
    pub track_number: u16,
    pub duration_ms: u64,
    pub codec: AudioCodec,
    pub lossless: bool,
    pub sample_rate_hz: Option<u32>,
    pub bit_depth: Option<u8>,
    pub part_key: String,
    pub artwork: ArtworkRef,
}

/// Repeat behavior for audio queues.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum AudioRepeatMode {
    #[default]
    Off,
    One,
    All,
}

/// Ordered audio playback queue.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AudioQueue {
    pub queue_id: String,
    pub current_index: usize,
    pub repeat_mode: AudioRepeatMode,
    pub shuffled: bool,
    pub tracks: Vec<MusicTrack>,
}

/// Photo album collection.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PhotoAlbum {
    pub rating_key: String,
    pub server_machine_id: String,
    pub title: String,
    pub item_count: u32,
    pub artwork: ArtworkRef,
}

/// Individual photo catalog asset.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PhotoItem {
    pub rating_key: String,
    pub server_machine_id: String,
    pub album_rating_key: Option<String>,
    pub title: String,
    pub width: u32,
    pub height: u32,
    pub captured_at_ms: Option<u64>,
    pub camera_make: Option<String>,
    pub camera_model: Option<String>,
    pub mime_type: String,
    pub part_key: String,
    pub artwork: ArtworkRef,
}

/// Unified tagged media item across all five v2 product domains.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum MediaItem {
    Movie(MovieItem),
    Tv(TvEpisode),
    LiveTv(LiveTvChannel),
    Music(MusicTrack),
    Photo(PhotoItem),
}

impl MediaItem {
    #[must_use]
    pub const fn media_kind(&self) -> MediaKind {
        match self {
            Self::Movie(_) => MediaKind::Movie,
            Self::Tv(_) => MediaKind::Tv,
            Self::LiveTv(_) => MediaKind::LiveTv,
            Self::Music(_) => MediaKind::Music,
            Self::Photo(_) => MediaKind::Photo,
        }
    }

    #[must_use]
    pub fn key(&self) -> &str {
        match self {
            Self::Movie(m) => &m.rating_key,
            Self::Tv(e) => &e.rating_key,
            Self::LiveTv(c) => &c.channel_key,
            Self::Music(t) => &t.rating_key,
            Self::Photo(p) => &p.rating_key,
        }
    }
}

/// Library section header on a Plex Media Server.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct CatalogSection {
    pub section_key: String,
    pub server_machine_id: String,
    pub title: String,
    pub kind: MediaKind,
}

/// Curated horizontal shelf returned by hub/browse queries.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LibraryShelf {
    pub shelf_id: String,
    pub title: String,
    pub kind: MediaKind,
    pub items: Vec<MediaItem>,
}
