//! Decode PMS metadata into the shared playable catalog. Ask PMS for leaf types
//! directly so a large TV/music library doesn't need a request per season or album.
use std::collections::{HashMap, HashSet};

use crate::net::{Error, Result, Session, now_ms};
use mpx_protocol::{
    ArtworkRef, AudioCodec, EpgAiring, LibraryShelf, LiveTvChannel, MediaItem, MediaKind,
    MovieItem, MusicTrack, PhotoItem, TvEpisode,
};
use serde::Deserialize;
use url::Url;

#[derive(Deserialize)]
struct Response {
    #[serde(rename = "MediaContainer")]
    data: Container,
}
#[derive(Default, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
struct Container {
    directory: Vec<Section>,
    metadata: Vec<Item>,
    #[serde(rename = "totalSize")]
    total_size: Option<usize>,
    #[serde(rename = "offset")]
    offset: Option<usize>,
    dvr: Vec<Dvr>,
    channel: Vec<Channel>,
}
#[derive(Deserialize)]
struct Section {
    key: String,
    #[serde(rename = "type")]
    kind: String,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Dvr {
    epg_identifier: String,
    lineup: String,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Channel {
    id: Option<String>,
    key: Option<String>,
    identifier: Option<String>,
    title: String,
    grid_key: Option<String>,
    vcn: Option<String>,
    channel_vcn: Option<String>,
    call_sign: Option<String>,
    thumb: Option<String>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Item {
    rating_key: String,
    #[serde(rename = "type")]
    kind: String,
    title: String,
    thumb: Option<String>,
    art: Option<String>,
    grandparent_thumb: Option<String>,
    grandparent_art: Option<String>,
    year: Option<u16>,
    summary: Option<String>,
    content_rating: Option<String>,
    duration: Option<u64>,
    view_offset: Option<u64>,
    index: Option<u32>,
    parent_index: Option<u32>,
    parent_title: Option<String>,
    grandparent_title: Option<String>,
    parent_rating_key: Option<String>,
    grandparent_rating_key: Option<String>,
    #[serde(default, rename = "Media")]
    media: Vec<Media>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Media {
    container: Option<String>,
    audio_codec: Option<String>,
    width: Option<u32>,
    height: Option<u32>,
    channel_identifier: Option<String>,
    begins_at: Option<u64>,
    ends_at: Option<u64>,
    on_air: Option<bool>,
    #[serde(default, rename = "Part")]
    parts: Vec<Part>,
}
#[derive(Deserialize)]
struct Part {
    key: Option<String>,
}
impl Media {
    fn part(&self) -> Option<&str> {
        self.parts.first()?.key.as_deref()
    }
}

pub const TABS: [(MediaKind, &str); 5] = [
    (MediaKind::Movie, "Movies"),
    (MediaKind::Tv, "TV Shows"),
    (MediaKind::LiveTv, "Live TV"),
    (MediaKind::Music, "Music"),
    (MediaKind::Photo, "Photos"),
];

#[derive(Clone)]
pub struct Catalog {
    pub server_name: Option<String>,
    pub user_name: Option<String>,
    pub shelves: Vec<LibraryShelf>,
    pub guide: Vec<EpgAiring>,
    channels: HashMap<String, String>,
}

/// Items displayed on a shelf row, deduplicating TV episodes to one poster per series.
pub(crate) fn shelf_display_items(shelf: &LibraryShelf) -> Vec<(usize, &MediaItem)> {
    let mut seen_series = HashSet::new();
    shelf
        .items
        .iter()
        .enumerate()
        .filter(|(_, item)| match item {
            MediaItem::Tv(ep) => {
                let key = if ep.series_rating_key.is_empty() {
                    ep.series_title.as_str()
                } else {
                    ep.series_rating_key.as_str()
                };
                seen_series.insert(key)
            }
            _ => true,
        })
        .collect()
}

impl Session {
    pub fn catalog(&self) -> Result<Catalog> {
        let mut shelves: Vec<_> = TABS
            .iter()
            .map(|&(kind, title)| LibraryShelf {
                shelf_id: title.into(),
                title: title.into(),
                kind,
                items: vec![],
            })
            .collect();
        let sections = self.pms::<Response>("/library/sections")?.data.directory;
        let machine = &self.endpoint.machine_identifier;
        let mut channels = HashMap::new();
        for section in sections {
            let (slot, filter) = match section.kind.as_str() {
                "movie" => (0, 1),
                "show" => (1, 4),
                "livetv" => (2, 0),
                "artist" => (3, 10),
                "photo" => (4, 13),
                _ => continue,
            };
            let key = section
                .key
                .parse::<u64>()
                .map_err(|_| Error::Invalid("section key".into()))?;
            const SECTION_LIMIT: usize = 120;
            let mut start = 0;
            let mut previous_first = None;
            while start < SECTION_LIMIT {
                let remaining = SECTION_LIMIT - start;
                let path = format!(
                    "/library/sections/{key}/all?type={filter}&sort=addedAt:desc&X-Plex-Container-Start={start}&X-Plex-Container-Size={remaining}"
                );
                let page = self.pms::<Response>(&path)?.data;
                let count = page.metadata.len();
                let Some(first) = page.metadata.first() else {
                    break;
                };
                // A PMS ignoring the offset must not cause an unbounded request loop.
                if page.offset.is_some_and(|offset| offset != start)
                    || previous_first.as_ref() == Some(&first.rating_key)
                {
                    return Err(Error::Invalid(path));
                }
                previous_first = Some(first.rating_key.clone());
                for item in page.metadata.into_iter().take(remaining) {
                    if item.kind == "channel" {
                        if let Some(part) = item.media.first().and_then(Media::part) {
                            channels.insert(item.rating_key, part.to_owned());
                        }
                    } else if let Some(media) = item.playable(machine)
                        && media.media_kind() == shelves[slot].kind
                    {
                        shelves[slot].items.push(media);
                    }
                }
                start += count;
                if page.total_size.is_none_or(|total| start >= total) {
                    break;
                }
            }
        }
        let mut guide = vec![];
        let dvrs = match self.pms::<Response>("/livetv/dvrs") {
            Ok(response) => response.data.dvr,
            Err(Error::Status(_, 403 | 404)) => vec![],
            Err(error) => return Err(error),
        };
        for dvr in dvrs {
            let epg = dvr.epg_identifier;
            let lineup =
                url::form_urlencoded::byte_serialize(dvr.lineup.as_bytes()).collect::<String>();
            let lineup_channels =
                match self.pms::<Response>(&format!("/livetv/epg/channels?lineup={lineup}")) {
                    Err(Error::Status(_, 404)) => {
                        self.pms(&format!("/{epg}/lineups/{lineup}/channels"))?
                    }
                    response => response?,
                };
            let now = now_ms() / 1000;
            let mut channel_ids = HashMap::new();
            for ch in lineup_channels.data.channel {
                let Some(channel) = ch.id.or(ch.key).or_else(|| ch.identifier.clone()) else {
                    continue;
                };
                if let Some(identifier) = ch.identifier {
                    channel_ids.insert(identifier, channel.clone());
                }
                if let Some(grid_key) = ch.grid_key {
                    channel_ids.insert(grid_key, channel.clone());
                }
                channel_ids.insert(channel.clone(), channel.clone());
                shelves[2].items.push(MediaItem::LiveTv(LiveTvChannel {
                    number: ch.vcn.or(ch.channel_vcn).unwrap_or_else(|| channel.clone()),
                    channel_key: channel,
                    call_sign: ch.call_sign.unwrap_or_else(|| ch.title.clone()),
                    title: ch.title,
                    is_hd: false,
                    artwork: ArtworkRef {
                        thumb: ch.thumb,
                        ..Default::default()
                    },
                    server_machine_id: machine.clone(),
                }));
            }
            if channel_ids.is_empty() {
                continue;
            }
            // One time-bounded grid per lineup, independent of the number of channels.
            let end = now + time::Duration::hours(2).whole_seconds().unsigned_abs();
            let path = format!("/{epg}/grid?type=1&beginsAt={now}&endsAt={end}");
            for item in self.pms::<Response>(&path)?.data.metadata {
                for media in item.media {
                    let Some(channel) = media
                        .channel_identifier
                        .as_ref()
                        .and_then(|id| channel_ids.get(id))
                    else {
                        continue;
                    };
                    let (Some(start), Some(end)) = (media.begins_at, media.ends_at) else {
                        continue;
                    };
                    if start <= now
                        && now < end
                        && let Some(part) = media.part()
                    {
                        channels.insert(channel.clone(), part.to_owned());
                    }
                    guide.push(EpgAiring {
                        channel_key: channel.clone(),
                        title: item.title.clone(),
                        airing_id: item.rating_key.clone(),
                        starts_at_ms: start.saturating_mul(1000),
                        ends_at_ms: end.saturating_mul(1000),
                        is_live: media.on_air.unwrap_or(start <= now && now < end),
                        subtitle: None,
                        season_number: item.parent_index,
                        episode_number: item.index,
                    });
                }
            }
        }
        Ok(Catalog {
            server_name: Some(self.endpoint.server_name.clone()),
            user_name: Some(self.user.name().to_owned()),
            shelves,
            guide,
            channels,
        })
    }

    pub fn playback_url(&self, catalog: &Catalog, item: &MediaItem) -> Result<Url> {
        let key = match item {
            MediaItem::Movie(m) => &m.part_key,
            MediaItem::Tv(t) => &t.part_key,
            MediaItem::Music(m) => &m.part_key,
            MediaItem::Photo(p) => &p.part_key,
            MediaItem::LiveTv(c) => catalog.channels.get(&c.channel_key).ok_or(Error::Media)?,
        };
        self.stream(key)
    }
}

impl Item {
    fn playable(self, machine: &str) -> Option<MediaItem> {
        let media = self.media.first()?;
        let part_key = media.part()?.to_owned();
        let rating_key = self.rating_key;
        let server_machine_id = machine.to_owned();
        let title = self.title;
        let artwork = ArtworkRef {
            thumb: self.thumb,
            art: self.art,
            ..Default::default()
        };
        let duration_ms = self.duration.unwrap_or_default();
        let view_offset_ms = self.view_offset.unwrap_or_default();
        let container = media.container.as_deref().unwrap_or_default();
        Some(match self.kind.as_str() {
            "movie" => MediaItem::Movie(MovieItem {
                rating_key,
                server_machine_id,
                title,
                artwork,
                duration_ms,
                view_offset_ms,
                part_key,
                summary: self.summary,
                year: self.year,
                content_rating: self.content_rating,
                original_title: None,
                genres: vec![],
                streams: vec![],
            }),
            "episode" => MediaItem::Tv(TvEpisode {
                rating_key,
                server_machine_id,
                series_title: self.grandparent_title.unwrap_or_else(|| title.clone()),
                title,
                artwork: ArtworkRef {
                    thumb: self.grandparent_thumb.or(artwork.thumb),
                    art: self.grandparent_art.or(artwork.art),
                    ..Default::default()
                },
                duration_ms,
                view_offset_ms,
                part_key,
                series_rating_key: self.grandparent_rating_key.unwrap_or_default(),
                season_rating_key: self.parent_rating_key.unwrap_or_default(),
                season_index: self.parent_index.unwrap_or(1),
                episode_index: self.index.unwrap_or_default(),
                next_episode_rating_key: None,
                streams: vec![],
            }),
            "track" => {
                let codec = match media.audio_codec.as_deref().unwrap_or(container) {
                    "flac" => AudioCodec::Flac,
                    "mp3" => AudioCodec::Mp3,
                    "opus" => AudioCodec::Opus,
                    "pcm" | "wav" => AudioCodec::Pcm,
                    "ac3" => AudioCodec::Ac3,
                    "eac3" => AudioCodec::Eac3,
                    "dts" => AudioCodec::Dts,
                    "aac" | "m4a" => AudioCodec::Aac,
                    _ => return None,
                };
                MediaItem::Music(MusicTrack {
                    rating_key,
                    server_machine_id,
                    title,
                    artwork,
                    duration_ms,
                    part_key,
                    codec,
                    lossless: matches!(codec, AudioCodec::Flac | AudioCodec::Pcm),
                    artist_rating_key: self.grandparent_rating_key.unwrap_or_default(),
                    album_rating_key: self.parent_rating_key.unwrap_or_default(),
                    artist_name: self.grandparent_title.unwrap_or_default(),
                    album_title: self.parent_title.unwrap_or_default(),
                    disc_number: self.parent_index.unwrap_or(1).try_into().ok()?,
                    track_number: self.index.unwrap_or_default().try_into().ok()?,
                    sample_rate_hz: None,
                    bit_depth: None,
                })
            }
            "photo" => MediaItem::Photo(PhotoItem {
                rating_key,
                server_machine_id,
                title,
                artwork,
                part_key,
                width: media.width.unwrap_or_default(),
                height: media.height.unwrap_or_default(),
                album_rating_key: self.parent_rating_key,
                captured_at_ms: None,
                camera_make: None,
                camera_model: None,
                mime_type: format!("image/{container}"),
            }),
            _ => return None,
        })
    }
}
