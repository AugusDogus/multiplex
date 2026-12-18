//! Decode PMS metadata into the shared playable catalog. Ask PMS for leaf types
//! directly so a large TV/music library doesn't need a request per season or album.
use std::collections::HashMap;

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
    id: String,
    title: String,
    grid_key: Option<String>,
    vcn: Option<String>,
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
    (MediaKind::Tv, "TV"),
    (MediaKind::LiveTv, "Live TV"),
    (MediaKind::Music, "Music"),
    (MediaKind::Photo, "Photos"),
];

#[derive(Clone)]
pub struct Catalog {
    pub shelves: Vec<LibraryShelf>,
    pub guide: Vec<EpgAiring>,
    channels: HashMap<String, String>,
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
            let path = format!("/library/sections/{key}/all?type={filter}");
            for item in self.pms::<Response>(&path)?.data.metadata {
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
            let path = format!("/{epg}/lineups/{lineup}/channels");
            let now = now_ms() / 1000;
            let date = time::OffsetDateTime::now_utc().date();
            for ch in self.pms::<Response>(&path)?.data.channel {
                let channel = &ch.id;
                let query = url::form_urlencoded::Serializer::new(String::new())
                    .append_pair("channelGridKey", ch.grid_key.as_deref().unwrap_or(channel))
                    .append_pair("date", &date.to_string())
                    .finish();
                shelves[2].items.push(MediaItem::LiveTv(LiveTvChannel {
                    number: ch.vcn.unwrap_or_else(|| ch.id.clone()),
                    channel_key: channel.clone(),
                    call_sign: ch.call_sign.unwrap_or_else(|| ch.title.clone()),
                    title: ch.title,
                    is_hd: false,
                    artwork: ArtworkRef {
                        thumb: ch.thumb,
                        ..Default::default()
                    },
                    server_machine_id: machine.clone(),
                }));
                let path = format!("/{epg}/grid?{query}");
                for item in self.pms::<Response>(&path)?.data.metadata {
                    for media in item.media {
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
        }
        Ok(Catalog {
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
                artwork,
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
