//! Keep show folders separate from playable leaves so loading a library never walks every season.
use std::collections::{HashMap, HashSet};

use crate::net::{Error, PinnedSource, Result, Session, now_ms};
use crate::servers::ServerLibrary;
use mpx_protocol::{
    ArtworkRef, AudioCodec, EpgAiring, LibraryShelf, LiveTvChannel, MediaItem, MediaKind,
    MovieItem, MusicTrack, PhotoItem, TvEpisode,
};
use serde::Deserialize;
use std::sync::Arc;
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
    hub: Vec<Hub>,
    metadata: Vec<Item>,
    #[serde(rename = "totalSize")]
    total_size: Option<usize>,
    #[serde(rename = "offset")]
    offset: Option<usize>,
    dvr: Vec<Dvr>,
    channel: Vec<Channel>,
}
#[derive(Deserialize)]
struct Hub {
    #[serde(rename = "hubIdentifier")]
    identifier: Option<String>,
    title: Option<String>,
    #[serde(rename = "type")]
    kind: Option<String>,
    #[serde(default, rename = "Metadata")]
    metadata: Vec<Item>,
}
#[derive(Deserialize)]
struct Section {
    key: String,
    title: Option<String>,
    #[serde(rename = "type")]
    kind: String,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Dvr {
    key: Option<String>,
    epg_identifier: Option<String>,
    lineup: String,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Channel {
    id: Option<String>,
    key: Option<String>,
    identifier: Option<String>,
    title: Option<String>,
    grid_key: Option<String>,
    vcn: Option<String>,
    channel_vcn: Option<String>,
    call_sign: Option<String>,
    thumb: Option<String>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Item {
    guid: Option<String>,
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
    view_count: Option<u64>,
    leaf_count: Option<u64>,
    viewed_leaf_count: Option<u64>,
    #[serde(default, rename = "Marker")]
    markers: Vec<Marker>,
    index: Option<u32>,
    parent_index: Option<u32>,
    parent_title: Option<String>,
    grandparent_title: Option<String>,
    parent_rating_key: Option<String>,
    grandparent_rating_key: Option<String>,
    next_episode_rating_key: Option<String>,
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
    id: Option<u64>,
    key: Option<String>,
    #[serde(default, rename = "Stream")]
    streams: Vec<Stream>,
}

#[derive(Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Stream {
    pub id: u64,
    pub stream_type: u8,
    #[serde(default, deserialize_with = "plex_flag")]
    pub selected: bool,
    #[serde(default, deserialize_with = "plex_flag")]
    pub default: bool,
    #[serde(default, deserialize_with = "plex_flag")]
    forced: bool,
    #[serde(default, deserialize_with = "plex_flag")]
    hearing_impaired: bool,
    #[serde(default, deserialize_with = "plex_flag")]
    sdh: bool,
    pub extended_display_title: Option<String>,
    pub display_title: Option<String>,
    pub language: Option<String>,
    pub codec: Option<String>,
    pub key: Option<String>,
}
fn plex_flag<'de, D: serde::Deserializer<'de>>(d: D) -> std::result::Result<bool, D::Error> {
    match serde_json::Value::deserialize(d)? {
        serde_json::Value::Bool(b) => Ok(b),
        v if v == 1 || v == "1" => Ok(true),
        v if v == 0 || v == "0" => Ok(false),
        _ => Err(serde::de::Error::custom("expected a Plex flag")),
    }
}

impl Stream {
    pub(crate) fn local(id: u64, stream_type: u8, label: String, selected: bool) -> Self {
        Self {
            id,
            stream_type,
            selected,
            default: false,
            display_title: Some(label),
            extended_display_title: None,
            language: None,
            codec: None,
            key: None,
            forced: false,
            hearing_impaired: false,
            sdh: false,
        }
    }

    pub fn label(&self) -> String {
        let mut label = [
            &self.extended_display_title,
            &self.display_title,
            &self.language,
            &self.codec,
        ]
        .into_iter()
        .flatten()
        .map(|v| {
            v.split_whitespace()
                .filter(|word| {
                    !word
                        .trim_matches(['(', ')', '[', ']'])
                        .eq_ignore_ascii_case("mov_text")
                })
                .collect::<Vec<_>>()
                .join(" ")
        })
        .find(|v| !v.is_empty())
        .unwrap_or_else(|| "Track".into());
        for (show, tag) in [
            (self.hearing_impaired || self.sdh, "SDH"),
            (self.forced, "Forced"),
            (self.key.is_some(), "External"),
        ] {
            if show
                && !label
                    .split(|c: char| !c.is_alphanumeric())
                    .any(|s| s.eq_ignore_ascii_case(tag))
            {
                label.push_str(" · ");
                label.push_str(tag);
            }
        }
        label
    }
    pub(crate) fn bitmap(&self) -> bool {
        self.stream_type == 3
            && self.codec.as_deref().is_some_and(|v| {
                matches!(
                    v.to_ascii_lowercase().as_str(),
                    "pgs"
                        | "hdmv_pgs_subtitle"
                        | "vobsub"
                        | "dvd_subtitle"
                        | "dvb_subtitle"
                        | "dvdsub"
                )
            })
    }
}

#[derive(Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Marker {
    #[serde(rename = "type")]
    pub kind: String,
    pub start_time_offset: u64,
    pub end_time_offset: u64,
}
#[derive(Clone, Default)]
pub struct PlaybackDetails {
    pub part_id: Option<u64>,
    pub streams: Vec<Stream>,
    pub markers: Vec<Marker>,
    pub next: Option<Box<TvEpisode>>,
}
impl PlaybackDetails {
    pub(crate) fn selected(&self, kind: u8) -> Option<&Stream> {
        self.streams
            .iter()
            .find(|s| s.stream_type == kind && s.selected)
    }
    pub(crate) fn effective_audio(&self) -> Option<&Stream> {
        self.selected(2)
            .or_else(|| self.embedded(2).find(|s| s.default))
            .or_else(|| self.embedded(2).next())
    }
    pub(crate) fn embedded(&self, kind: u8) -> impl Iterator<Item = &Stream> {
        self.streams
            .iter()
            .filter(move |s| s.stream_type == kind && (kind == 2 || s.key.is_none()))
    }
    pub(crate) fn selected_index(&self, kind: u8) -> Option<i32> {
        let selected = if kind == 2 {
            self.effective_audio()
        } else {
            self.selected(kind)
        }?;
        i32::try_from(self.embedded(kind).position(|s| s.id == selected.id)?).ok()
    }
    pub fn intro_end(&self, ms: u64) -> Option<u64> {
        self.marker_end("intro", ms)
    }
    pub fn marker_end(&self, kind: &str, ms: u64) -> Option<u64> {
        self.markers
            .iter()
            .find(|m| m.kind == kind && (m.start_time_offset..m.end_time_offset).contains(&ms))
            .map(|m| m.end_time_offset)
    }
}

#[derive(Clone)]
pub struct EpisodeInfo {
    pub watched: bool,
    pub thumb: Option<String>,
}

#[derive(Clone)]
pub enum Entry {
    Folder { key: String, title: String },
    Playable(Box<MediaItem>, EpisodeInfo),
}
impl Entry {
    pub fn key(&self) -> &str {
        match self {
            Self::Folder { key, .. } => key,
            Self::Playable(item, _) => item.key(),
        }
    }
    pub fn title(&self) -> String {
        match self {
            Self::Folder { title, .. } => title.clone(),
            Self::Playable(item, _) => match item.as_ref() {
                MediaItem::Tv(e) => format!(
                    "{} · {} · {}",
                    e.series_title,
                    crate::view::episode_code(e.season_index, e.episode_index),
                    e.title
                ),
                _ => crate::state::media_item_title(item),
            },
        }
    }
}

pub(crate) fn metadata_path(key: &str) -> Result<String> {
    validate_key(key)?;
    Ok(format!("/library/metadata/{key}"))
}

pub(crate) fn validate_key(key: &str) -> Result<()> {
    if key.is_empty()
        || !key
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"-_".contains(&b))
    {
        return Err(Error::Media);
    }
    Ok(())
}

pub fn resume_ms(item: &MediaItem) -> u64 {
    match item {
        MediaItem::Movie(m) => m.view_offset_ms,
        MediaItem::Tv(e) => e.view_offset_ms,
        _ => 0,
    }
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
pub struct Show {
    pub section_key: String,
    pub key: String,
    pub title: String,
    pub thumb: Option<String>,
    pub art: Option<String>,
    pub summary: Option<String>,
    pub leaf_count: u64,
    pub viewed_leaf_count: u64,
}

#[derive(Deserialize)]
pub(crate) struct MetadataList<T> {
    #[serde(rename = "MediaContainer")]
    data: Metadata<T>,
}

#[derive(Deserialize)]
struct Metadata<T> {
    #[serde(rename = "Metadata")]
    items: Option<Vec<T>>,
}

impl<T> MetadataList<T> {
    pub(crate) fn items(self) -> Vec<T> {
        self.data.items.unwrap_or_default()
    }
}

pub struct SectionHub {
    pub hub_identifier: Option<String>,
    pub title: String,
    pub kind: Option<String>,
    pub entries: Arc<Vec<Entry>>,
}

fn optional_count<'de, D: serde::Deserializer<'de>>(
    d: D,
) -> std::result::Result<Option<usize>, D::Error> {
    #[derive(Deserialize)]
    struct Count(#[serde(deserialize_with = "crate::net::plex_u64")] u64);

    Option::<Count>::deserialize(d)?
        .map(|count| usize::try_from(count.0).map_err(serde::de::Error::custom))
        .transpose()
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Collection {
    pub rating_key: String,
    pub title: String,
    #[serde(default, deserialize_with = "optional_count")]
    pub child_count: Option<usize>,
    pub thumb: Option<String>,
}

#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum PlaylistType {
    Video,
    Audio,
    Photo,
}

impl PlaylistType {
    pub fn for_item(item: &MediaItem) -> Option<Self> {
        Self::for_kind(item.media_kind())
    }

    /// Media kind whose tile shape a playlist of this type takes.
    pub(crate) const fn kind(self) -> MediaKind {
        match self {
            Self::Video => MediaKind::Movie,
            Self::Audio => MediaKind::Music,
            Self::Photo => MediaKind::Photo,
        }
    }

    pub(crate) fn for_kind(kind: MediaKind) -> Option<Self> {
        match kind {
            MediaKind::Movie | MediaKind::Tv => Some(Self::Video),
            MediaKind::Music => Some(Self::Audio),
            MediaKind::Photo => Some(Self::Photo),
            MediaKind::LiveTv => None,
        }
    }

    fn as_str(self) -> &'static str {
        match self {
            Self::Video => "video",
            Self::Audio => "audio",
            Self::Photo => "photo",
        }
    }
}

#[derive(Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Playlist {
    pub rating_key: String,
    pub title: String,
    pub playlist_type: PlaylistType,
    #[serde(default, deserialize_with = "plex_flag")]
    pub smart: bool,
    #[serde(default, deserialize_with = "optional_count")]
    pub leaf_count: Option<usize>,
    pub composite: Option<String>,
}

#[derive(Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct WatchlistItem {
    pub rating_key: String,
    pub title: String,
    #[serde(rename = "type")]
    pub kind: String,
    pub year: Option<u16>,
    pub thumb: Option<String>,
}

fn discover_id(guid: &str) -> Option<&str> {
    let key = guid
        .strip_prefix("plex://movie/")
        .or_else(|| guid.strip_prefix("plex://show/"))?;
    validate_key(key).ok()?;
    Some(key)
}

/// Episode synopses from Continue Watching, keyed by rating key. `TvEpisode` carries no
/// summary, so details read the episode's own copy here before falling back to the series.
pub type Synopses = HashMap<String, String>;

#[derive(Clone)]
pub struct Catalog {
    /// Identifies one loaded server/profile, shared by the UI and its worker.
    pub(crate) id: uuid::Uuid,
    pub(crate) machine_identifier: String,
    pub server_name: Option<String>,
    pub user_name: Option<String>,
    pub shelves: Vec<LibraryShelf>,
    pub shows: Vec<Show>,
    pub(crate) discover_ids: HashMap<String, String>,
    pub(crate) sections: HashMap<String, Arc<PinnedSource>>,
    /// The account's pins on every server; `None` when plex.tv could not be read.
    pub pinned_sources: Option<Vec<PinnedSource>>,
    pub synopses: Synopses,
    pub guide: Vec<EpgAiring>,
    pub watched: HashSet<String>,
    /// Server-reported item count per library shelf (PMS `totalSize`), which can exceed the
    /// items loaded into the shelf.
    pub totals: Vec<usize>,
    channels: HashMap<String, String>,
    tuners: HashMap<String, String>,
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

/// Index in [`TABS`] and Plex item type for a section `type` Multiplex can present.
fn section_slot(kind: &str) -> Option<(usize, u8)> {
    match kind {
        "movie" => Some((0, 1)),
        "show" => Some((1, 2)),
        "livetv" => Some((2, 0)),
        "artist" => Some((3, 10)),
        "photo" => Some((4, 13)),
        _ => None,
    }
}

#[cfg(test)]
impl Catalog {
    /// A loaded server with one empty movie library per `(section key, title)`.
    pub(crate) fn with_sections(machine: &str, server: &str, sections: &[(&str, &str)]) -> Self {
        let source = |key: &str, title: &str| {
            Arc::new(PinnedSource {
                machine_identifier: machine.into(),
                provider_identifier: "com.plexapp.plugins.library".into(),
                directory_id: key.into(),
                key: String::new(),
                source_type: "movies".into(),
                title: title.into(),
                server_friendly_name: server.into(),
                is_full_owned_server: false,
                extra: Default::default(),
            })
        };
        Self {
            id: uuid::Uuid::new_v4(),
            machine_identifier: machine.into(),
            server_name: Some(server.into()),
            user_name: None,
            shelves: sections
                .iter()
                .map(|(key, title)| LibraryShelf {
                    shelf_id: (*key).into(),
                    title: (*title).into(),
                    kind: MediaKind::Movie,
                    items: vec![],
                })
                .collect(),
            shows: vec![],
            discover_ids: HashMap::new(),
            sections: sections
                .iter()
                .map(|(key, title)| ((*key).to_owned(), source(key, title)))
                .collect(),
            pinned_sources: None,
            synopses: Synopses::default(),
            guide: vec![],
            watched: HashSet::new(),
            totals: vec![0; sections.len()],
            channels: HashMap::new(),
            tuners: HashMap::new(),
        }
    }
}

impl Session {
    /// This server's libraries from one light request, without any of their items.
    pub(crate) fn libraries(&self) -> Result<Vec<ServerLibrary>> {
        let mut libraries: Vec<ServerLibrary> = vec![];
        for section in self.pms::<Response>("/library/sections")?.data.directory {
            let Some((slot, _)) = section_slot(&section.kind) else {
                continue;
            };
            if libraries
                .iter()
                .any(|l| l.source.directory_id == section.key)
            {
                continue;
            }
            let (kind, fallback) = TABS[slot];
            let title = section
                .title
                .filter(|s| !s.is_empty())
                .unwrap_or_else(|| fallback.into());
            libraries.push(ServerLibrary {
                source: Arc::new(self.library_source(section.key, &section.kind, title)),
                kind,
            });
        }
        Ok(libraries)
    }

    pub fn catalog(&self) -> Result<Catalog> {
        std::thread::scope(|scope| {
            let pins = scope.spawn(|| self.fetch_pinned_sources());
            let mut catalog = self.server_catalog()?;
            // Account settings are optional. An unavailable sidebar must not block PMS browsing.
            catalog.pinned_sources = pins.join().ok().and_then(Result::ok);
            Ok(catalog)
        })
    }

    fn server_catalog(&self) -> Result<Catalog> {
        let mut shelves: Vec<_> = TABS
            .iter()
            .map(|&(kind, title)| LibraryShelf {
                shelf_id: title.into(),
                title: title.into(),
                kind,
                items: vec![],
            })
            .collect();
        let directories = self.pms::<Response>("/library/sections")?.data.directory;
        let mut sections = HashMap::new();
        let mut discover_ids = HashMap::new();
        let machine = &self.endpoint.machine_identifier;
        let mut shows = Vec::new();
        let mut channels = HashMap::new();
        let mut tuners = HashMap::new();
        let mut watched = HashSet::new();
        let mut totals = vec![0; TABS.len()];
        for section in directories {
            let Some((slot, filter)) = section_slot(&section.kind) else {
                continue;
            };
            let key = section
                .key
                .parse::<u64>()
                .map_err(|_| Error::Invalid("section key".into()))?;
            if sections.contains_key(&section.key) {
                continue;
            }
            // Preserve the standard first shelf per kind, then allocate one per additional section.
            let (kind, fallback) = TABS[slot];
            let title = section
                .title
                .filter(|s| !s.is_empty())
                .unwrap_or_else(|| fallback.into());
            let shelf = LibraryShelf {
                shelf_id: section.key.clone(),
                title: title.clone(),
                kind,
                items: vec![],
            };
            let slot = if sections.contains_key(&shelves[slot].shelf_id) {
                shelves.push(shelf);
                totals.push(0);
                shelves.len() - 1
            } else {
                shelves[slot] = shelf;
                slot
            };
            sections.insert(
                section.key.clone(),
                Arc::new(self.library_source(section.key.clone(), &section.kind, title)),
            );
            const SECTION_LIMIT: usize = 120;
            let mut start = 0;
            let mut seen = HashSet::new();
            loop {
                let path = format!(
                    "/library/sections/{key}/all?type={filter}&sort=addedAt:desc&X-Plex-Container-Start={start}&X-Plex-Container-Size={SECTION_LIMIT}"
                );
                let page = self.pms::<Response>(&path)?.data;
                let count = page.metadata.len();
                let Some(first) = page.metadata.first() else {
                    break;
                };
                // A PMS ignoring the offset must not cause an unbounded request loop.
                if page.offset.is_some_and(|offset| offset != start)
                    || !seen.insert(first.rating_key.clone())
                {
                    return Err(Error::Invalid(path));
                }
                if start == 0 {
                    totals[slot] += page.total_size.unwrap_or(count);
                }
                for item in page.metadata {
                    if let Some(id) = item.guid.as_deref().and_then(discover_id) {
                        discover_ids.insert(item.rating_key.clone(), id.to_owned());
                    }
                    if item.kind != "show" && item.fully_watched() {
                        watched.insert(item.rating_key.clone());
                    }
                    if item.kind == "show" && filter == 2 {
                        shows.push(Show {
                            section_key: section.key.clone(),
                            key: item.rating_key,
                            title: item.title,
                            thumb: item.thumb,
                            art: item.art,
                            summary: item.summary,
                            leaf_count: item.leaf_count.unwrap_or_default(),
                            viewed_leaf_count: item.viewed_leaf_count.unwrap_or_default(),
                        });
                    } else if item.kind == "channel" {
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
            let epg = dvr.epg_identifier.filter(|id| {
                !matches!(id.as_str(), "" | "." | "..")
                    && id
                        .bytes()
                        .all(|c| c.is_ascii_alphanumeric() || b".:_-".contains(&c))
            });
            let lineup =
                url::form_urlencoded::byte_serialize(dvr.lineup.as_bytes()).collect::<String>();
            let lineup_channels =
                match self.pms::<Response>(&format!("/livetv/epg/channels?lineup={lineup}")) {
                    Err(Error::Status(_, 403 | 404)) => {
                        let Some(epg) = &epg else { continue };
                        match self.pms(&format!("/{epg}/lineups/{lineup}/channels")) {
                            Err(Error::Status(_, 403 | 404)) => continue,
                            response => response?,
                        }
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
                if let Some(key) = &dvr.key {
                    tuners.insert(channel.clone(), key.clone());
                }
                let title = ch
                    .title
                    .or_else(|| ch.call_sign.clone())
                    .unwrap_or_else(|| channel.clone());
                shelves[2].items.push(MediaItem::LiveTv(LiveTvChannel {
                    number: ch.vcn.or(ch.channel_vcn).unwrap_or_else(|| channel.clone()),
                    channel_key: channel,
                    call_sign: ch.call_sign.unwrap_or_else(|| title.clone()),
                    title,
                    is_hd: false,
                    artwork: ArtworkRef {
                        thumb: ch.thumb,
                        ..Default::default()
                    },
                    server_machine_id: machine.clone(),
                }));
            }
            let Some(epg) = epg else { continue };
            if channel_ids.is_empty() {
                continue;
            }
            // One time-bounded grid per lineup, independent of the number of channels.
            let end = now + time::Duration::hours(2).whole_seconds().unsigned_abs();
            let path = format!("/{epg}/grid?type=1&beginsAt={now}&endsAt={end}");
            let mut listings = self.optional_items(&path)?;
            if !listings.iter().flat_map(|i| &i.media).any(|m| {
                m.channel_identifier
                    .as_ref()
                    .is_some_and(|id| channel_ids.contains_key(id))
                    && m.part().is_some()
                    && m.begins_at.is_some_and(|v| v <= now)
                    && m.ends_at.is_some_and(|v| v > now)
            }) {
                listings.extend(self.optional_items(&format!("/{epg}/hubs/onnow/all"))?);
            }
            for item in listings {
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
        let (recent, synopses) = self.continue_watching()?;
        shelves.extend(recent);
        Ok(Catalog {
            id: uuid::Uuid::new_v4(),
            machine_identifier: self.endpoint.machine_identifier.clone(),
            discover_ids,
            sections,
            pinned_sources: None,
            watched,
            totals,
            shows,
            synopses,
            server_name: Some(self.endpoint.server_name.clone()),
            user_name: Some(self.user.name().to_owned()),
            shelves,
            guide,
            channels,
            tuners,
        })
    }

    fn optional_items(&self, path: &str) -> Result<Vec<Item>> {
        match self.pms::<Response>(path) {
            Err(Error::Status(_, 403 | 404)) => Ok(vec![]),
            response => {
                let data = response?.data;
                Ok(data
                    .metadata
                    .into_iter()
                    .chain(data.hub.into_iter().flat_map(|h| h.metadata))
                    .collect())
            }
        }
    }

    fn entries(&self, path: &str) -> Result<Vec<Entry>> {
        let response = self.pms::<Response>(path)?.data;
        Ok(self.media_entries(
            response
                .metadata
                .into_iter()
                .chain(response.hub.into_iter().flat_map(|h| h.metadata)),
        ))
    }

    fn media_entries(&self, items: impl Iterator<Item = Item>) -> Vec<Entry> {
        items
            .filter_map(|i| {
                if matches!(
                    i.kind.as_str(),
                    "show" | "season" | "artist" | "album" | "photoalbum"
                ) {
                    return Some(Entry::Folder {
                        key: i.rating_key,
                        title: i.title,
                    });
                }
                let info = EpisodeInfo {
                    watched: i.fully_watched(),
                    thumb: i.thumb.clone(),
                };
                i.playable(&self.endpoint.machine_identifier)
                    .map(|item| Entry::Playable(Box::new(item), info))
            })
            .collect()
    }

    pub fn section_hubs(&self, section: &str, count: usize) -> Result<Vec<SectionHub>> {
        validate_key(section)?;
        let path = format!("/hubs/sections/{section}?count={count}");
        let hubs = self.pms::<Response>(&path)?.data.hub;
        Ok(hubs
            .into_iter()
            .filter_map(|hub| {
                let title = hub.title.filter(|s| !s.trim().is_empty())?;
                let entries = self.media_entries(hub.metadata.into_iter());
                (!entries.is_empty()).then(|| SectionHub {
                    hub_identifier: hub.identifier,
                    title,
                    kind: hub.kind,
                    entries: Arc::new(entries),
                })
            })
            .collect())
    }

    pub fn collections(&self, section: &str) -> Result<Vec<Collection>> {
        validate_key(section)?;
        let path = format!("/library/sections/{section}/collections");
        Ok(self.pms::<MetadataList<Collection>>(&path)?.items())
    }

    pub fn collection_children(&self, key: &str) -> Result<Vec<Entry>> {
        validate_key(key)?;
        self.entries(&format!("/library/collections/{key}/children"))
    }

    pub fn playlists(&self, kind: PlaylistType) -> Result<Vec<Playlist>> {
        // PMS can ignore sectionID. Check the type before decoding type-specific fields.
        self.pms::<MetadataList<serde_json::Value>>("/playlists")?
            .items()
            .into_iter()
            .filter(|item| item["playlistType"] == kind.as_str())
            .map(|item| {
                serde_json::from_value(item).map_err(|_| Error::Invalid("/playlists".into()))
            })
            .collect()
    }

    pub fn playlist_items(&self, key: &str) -> Result<Vec<Entry>> {
        validate_key(key)?;
        self.entries(&format!("/playlists/{key}/items"))
    }

    pub fn create_playlist(
        &self,
        kind: PlaylistType,
        title: &str,
        item_key: &str,
    ) -> Result<Playlist> {
        validate_key(item_key)?;
        let query = url::form_urlencoded::Serializer::new(String::new())
            .append_pair("type", kind.as_str())
            .append_pair("title", title.trim())
            .append_pair("smart", "0")
            .append_pair("uri", &self.source(item_key))
            .finish();
        self.pms_request("POST", &format!("/playlists?{query}"))?
            .read_json::<MetadataList<Playlist>>()
            .map_err(|_| Error::Invalid("playlist creation".into()))?
            .items()
            .into_iter()
            .next()
            .ok_or_else(|| Error::Invalid("playlist creation".into()))
    }

    pub fn add_to_playlist(&self, key: &str, item_key: &str) -> Result<()> {
        validate_key(key)?;
        validate_key(item_key)?;
        let query = url::form_urlencoded::Serializer::new(String::new())
            .append_pair("uri", &self.source(item_key))
            .finish();
        self.pms_request("PUT", &format!("/playlists/{key}/items?{query}"))?;
        Ok(())
    }

    pub fn delete_playlist(&self, key: &str) -> Result<()> {
        validate_key(key)?;
        self.pms_request("DELETE", &format!("/playlists/{key}"))?;
        Ok(())
    }

    pub fn search(&self, query: &str) -> Result<Vec<Entry>> {
        let query = url::form_urlencoded::Serializer::new(String::new())
            .append_pair("query", query.trim())
            .finish();
        self.entries(&format!("/hubs/search?{query}"))
    }
    fn child_items(&self, key: &str) -> Result<Vec<Item>> {
        Ok(self
            .pms::<Response>(&format!("{}/children", metadata_path(key)?))?
            .data
            .metadata)
    }

    /// Look up the next numbered season only at a boundary. Skip specials
    /// and tolerate missing seasons in a partially available library.
    fn next_season(&self, series: &str, season: u32) -> Result<Vec<Item>> {
        let next = self
            .child_items(series)?
            .into_iter()
            .filter(|i| i.kind == "season" && i.index.is_some_and(|n| n > season))
            .min_by_key(|i| i.index);
        match next {
            Some(season) => self.child_items(&season.rating_key),
            None => Ok(vec![]),
        }
    }
    pub fn children(&self, key: &str) -> Result<Vec<Entry>> {
        let mut entries = self.entries(&format!("{}/children", metadata_path(key)?))?;
        let mut next = None;
        for entry in entries.iter_mut().rev() {
            if let Entry::Playable(item, _) = entry
                && let MediaItem::Tv(ep) = item.as_mut()
            {
                if next.is_none() && !ep.series_rating_key.is_empty() {
                    next = self
                        .next_season(&ep.series_rating_key, ep.season_index)?
                        .into_iter()
                        .filter(|i| i.kind == "episode")
                        .min_by_key(|i| i.index)
                        .map(|i| i.rating_key);
                }
                ep.next_episode_rating_key = next.replace(ep.rating_key.clone());
            }
        }
        Ok(entries)
    }
    fn next_episode(&self, item: &Item) -> Result<Option<Box<TvEpisode>>> {
        let (Some(parent), Some(series), Some(season), Some(index)) = (
            &item.parent_rating_key,
            &item.grandparent_rating_key,
            item.parent_index,
            item.index,
        ) else {
            return Ok(None);
        };
        let mut next = self
            .child_items(parent)?
            .into_iter()
            .filter(|i| i.kind == "episode" && i.index.is_some_and(|n| n > index))
            .min_by_key(|i| i.index);
        if next.is_none() {
            next = self
                .next_season(series, season)?
                .into_iter()
                .filter(|i| i.kind == "episode")
                .min_by_key(|i| i.index);
        }
        Ok(
            match next.and_then(|i| i.playable(&self.endpoint.machine_identifier)) {
                Some(MediaItem::Tv(ep)) => Some(Box::new(ep)),
                _ => None,
            },
        )
    }
    pub fn continue_watching(&self) -> Result<(Option<LibraryShelf>, Synopses)> {
        let mut synopses = Synopses::new();
        let items: Vec<_> = self
            .optional_items("/hubs/continueWatching")?
            .into_iter()
            .filter_map(|item| {
                let summary = item.summary.clone();
                let media = item.recent(&self.endpoint.machine_identifier)?;
                if let (MediaItem::Tv(ep), Some(summary)) = (&media, summary)
                    && !summary.trim().is_empty()
                {
                    synopses.insert(ep.rating_key.clone(), summary);
                }
                Some(media)
            })
            .collect();
        let shelf = items
            .first()
            .map(MediaItem::media_kind)
            .map(|kind| LibraryShelf {
                shelf_id: "recent".into(),
                title: "Continue Watching".into(),
                kind,
                items,
            });
        Ok((shelf, synopses))
    }
    pub(crate) fn library_item(&self, key: &str) -> Result<MediaItem> {
        self.entries(&metadata_path(key)?)?
            .into_iter()
            .find_map(|e| match e {
                Entry::Playable(item, _) if item.key() == key => Some(*item),
                _ => None,
            })
            .ok_or(Error::Media)
    }
    pub fn playback_details(&self, key: &str) -> Result<PlaybackDetails> {
        let data = self
            .pms::<Response>(&format!("{}?includeMarkers=1", metadata_path(key)?))?
            .data;
        let item = data
            .metadata
            .into_iter()
            .find(|i| i.rating_key == key)
            .ok_or(Error::Media)?;
        let next = if item.kind == "episode" {
            match self.next_episode(&item) {
                Err(Error::Status(_, 403 | 404)) => None,
                result => result?,
            }
        } else {
            None
        };
        let (part_id, streams) = item
            .media
            .into_iter()
            .next()
            .and_then(|m| m.parts.into_iter().next())
            .map(|p| {
                (
                    p.id.or_else(|| {
                        p.key
                            .as_deref()?
                            .strip_prefix("/library/parts/")?
                            .split('/')
                            .next()?
                            .parse()
                            .ok()
                    }),
                    p.streams,
                )
            })
            .unwrap_or_default();
        Ok(PlaybackDetails {
            part_id,
            markers: item.markers,
            next,
            streams,
        })
    }

    pub fn playback_url(&self, catalog: &Catalog, item: &MediaItem) -> Result<Url> {
        let machine = match item {
            MediaItem::Movie(m) => &m.server_machine_id,
            MediaItem::Tv(m) => &m.server_machine_id,
            MediaItem::Music(m) => &m.server_machine_id,
            MediaItem::LiveTv(m) => &m.server_machine_id,
            MediaItem::Photo(m) => &m.server_machine_id,
        };
        if machine != &self.endpoint.machine_identifier {
            return Err(Error::Media);
        }
        let key = match item {
            MediaItem::Movie(m) => &m.part_key,
            MediaItem::Tv(t) => &t.part_key,
            MediaItem::Music(m) => &m.part_key,
            MediaItem::Photo(p) => &p.part_key,
            MediaItem::LiveTv(c) => {
                let part = catalog.channels.get(&c.channel_key);
                if let Some(dvr) = catalog.tuners.get(&c.channel_key)
                    && (self.emulator_origin().is_none() || part.is_none())
                {
                    return self.tune(dvr, &c.channel_key);
                }
                part.ok_or(Error::Media)?
            }
        };
        self.stream(key)
    }
}

impl Item {
    /// A played leaf with no resume point. A rewatch in progress is not fully watched.
    fn fully_watched(&self) -> bool {
        self.view_count.unwrap_or_default() > 0 && self.view_offset.unwrap_or_default() == 0
    }

    /// Continue Watching rows can carry empty artwork paths, which would hide a usable fallback.
    fn recent(mut self, machine: &str) -> Option<MediaItem> {
        self.grandparent_thumb = self.grandparent_thumb.filter(|path| !path.is_empty());
        self.thumb = self.thumb.filter(|path| !path.is_empty());
        self.art = self
            .art
            .filter(|path| !path.is_empty())
            .or(self.grandparent_art.take());
        self.playable(machine)
    }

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
                next_episode_rating_key: self.next_episode_rating_key,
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

impl PlaybackDetails {
    /// Drive the countdown from the media clock so pausing and seeking also
    /// pause and reposition Up Next. Without credits use the last ten seconds.
    pub(crate) fn countdown(&self, t: &crate::playback::PlaybackTelemetry) -> Option<u64> {
        self.next.as_ref()?;
        if t.duration_ms == 0 {
            return None;
        }
        let start = self
            .markers
            .iter()
            .filter(|m| {
                m.kind == "credits"
                    && m.start_time_offset < m.end_time_offset
                    && m.start_time_offset < t.duration_ms
            })
            .map(|m| m.start_time_offset)
            .max()
            .unwrap_or_else(|| t.duration_ms.saturating_sub(10_000));
        if t.position_ms < start {
            return None;
        }
        Some(
            start
                .saturating_add(10_000)
                .min(t.duration_ms)
                .saturating_sub(t.position_ms)
                .div_ceil(1000),
        )
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn section_metadata_preserves_folders_and_empty_lists() -> serde_json::Result<()> {
        let response: Response = serde_json::from_value(json!({"MediaContainer":{"Hub":[
            {"hubIdentifier":"show.recentlyadded.2","title":"Recent","type":"show",
             "Metadata":[{"ratingKey":"201","type":"show","title":"Orbit"}]}
        ]}}))?;
        let hub = &response.data.hub[0];
        assert_eq!(hub.identifier.as_deref(), Some("show.recentlyadded.2"));
        assert_eq!(hub.metadata[0].rating_key, "201");
        let empty: MetadataList<Collection> =
            serde_json::from_value(json!({"MediaContainer":{"size":0}}))?;
        assert!(empty.items().is_empty());
        let collections: MetadataList<Collection> =
            serde_json::from_value(json!({"MediaContainer":{"Metadata":[
                {"ratingKey":"42","title":"Films","childCount":2},
                {"ratingKey":"43","title":"Series","childCount":"3"},
                {"ratingKey":"44","title":"Unknown","childCount":null}
            ]}}))?;
        let counts: Vec<_> = collections
            .items()
            .into_iter()
            .map(|c| c.child_count)
            .collect();
        assert_eq!(counts, [Some(2), Some(3), None]);
        Ok(())
    }

    #[test]
    fn playlists_decode_plex_flags_and_reject_unknown_types() -> serde_json::Result<()> {
        let mut value =
            json!({"ratingKey":"27","title":"Mix","playlistType":"audio","leafCount":"5"});
        for (flag, expected) in [
            (json!(true), true),
            (json!(1), true),
            (json!("1"), true),
            (json!(false), false),
            (json!(0), false),
            (json!("0"), false),
        ] {
            value["smart"] = flag;
            let playlist: Playlist = serde_json::from_value(value.clone())?;
            assert_eq!(playlist.playlist_type, PlaylistType::Audio);
            assert_eq!(playlist.smart, expected);
            assert_eq!(playlist.leaf_count, Some(5));
        }
        value["leafCount"] = json!("-1");
        assert!(serde_json::from_value::<Playlist>(value.clone()).is_err());
        value["leafCount"] = json!(5);
        assert_eq!(
            serde_json::from_value::<Playlist>(value.clone())?.leaf_count,
            Some(5)
        );
        value["playlistType"] = json!("unknown");
        assert!(serde_json::from_value::<Playlist>(value).is_err());
        Ok(())
    }

    #[test]
    fn discover_keys_use_plex_movie_and_series_guids() {
        assert_eq!(discover_id("plex://movie/a123"), Some("a123"));
        assert_eq!(discover_id("plex://show/b234"), Some("b234"));
        for guid in [
            "plex://episode/c",
            "plex://movie/../a",
            "plex://show/",
            "imdb://tt123",
        ] {
            assert_eq!(discover_id(guid), None);
        }
    }
}
