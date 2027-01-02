//! Keep show folders separate from playable leaves so loading a library never walks every season.
use std::collections::{HashMap, HashSet};

use crate::{
    metadata::{Kind, Media, Metadata},
    net::{Error, PinnedSource, Result, Session, Tuned, now_ms},
    servers::ServerLibrary,
};
use mpx_core_rs::{EpisodeProgress, LibraryMeta, LibraryQuery, episode_to_play};
use mpx_protocol::{
    ArtworkRef, EpgAiring, LibraryShelf, LiveTvChannel, MediaItem, MediaKind, lenient,
};
use serde::{Deserialize, Serialize, de::DeserializeOwned};
use std::sync::{
    Arc,
    atomic::{AtomicUsize, Ordering},
};
use url::Url;

/// A page of titles, each in its place, with nothing for a row that is none. Long lists are read page
/// by page, and the next one starts after all of them.
type Places = Vec<Option<Metadata>>;

#[derive(Deserialize)]
struct Response {
    #[serde(rename = "MediaContainer")]
    data: Container,
}
#[derive(Default, Deserialize)]
#[serde(default, rename_all = "PascalCase")]
struct Container {
    #[serde(deserialize_with = "lenient::rows")]
    directory: Vec<Directory>,
    #[serde(deserialize_with = "lenient::rows")]
    hub: Vec<RawHub>,
    #[serde(deserialize_with = "lenient::places")]
    metadata: Places,
    #[serde(rename = "totalSize", deserialize_with = "lenient::number")]
    total_size: Option<usize>,
    #[serde(rename = "offset", deserialize_with = "lenient::number")]
    offset: Option<usize>,
    #[serde(deserialize_with = "lenient::rows")]
    dvr: Vec<Dvr>,
    #[serde(deserialize_with = "lenient::rows")]
    channel: Vec<Channel>,
    #[serde(deserialize_with = "lenient::object")]
    meta: Option<LibraryMeta>,
}
impl Container {
    /// Items listed directly, then those grouped in hubs.
    fn items(self) -> Vec<Metadata> {
        let grouped = self.hub.into_iter().flat_map(|hub| hub.metadata);
        (self.metadata.into_iter().flatten())
            .chain(grouped)
            .filter(|item| !item.rating_key.is_empty())
            .collect()
    }
}
#[derive(Default, Deserialize)]
#[serde(default)]
struct RawHub {
    #[serde(rename = "hubIdentifier", deserialize_with = "lenient::text")]
    identifier: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    title: Option<String>,
    #[serde(rename = "type", deserialize_with = "lenient::text")]
    kind: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    key: Option<String>,
    #[serde(deserialize_with = "lenient::flag")]
    more: bool,
    #[serde(deserialize_with = "lenient::number")]
    size: Option<usize>,
    #[serde(rename = "Metadata", deserialize_with = "lenient::list")]
    metadata: Vec<Metadata>,
    #[serde(rename = "Directory", deserialize_with = "lenient::list")]
    directory: Vec<Directory>,
}
/// A library section, a filter value, a category, or a person, depending on what was asked.
#[derive(Default, Deserialize)]
#[serde(default)]
struct Directory {
    #[serde(deserialize_with = "lenient::text_or_empty")]
    key: String,
    #[serde(deserialize_with = "lenient::text")]
    title: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    tag: Option<String>,
    #[serde(rename = "type", deserialize_with = "lenient::text_or_empty")]
    kind: String,
    #[serde(deserialize_with = "lenient::text")]
    thumb: Option<String>,
    #[serde(rename = "librarySectionTitle", deserialize_with = "lenient::text")]
    library: Option<String>,
}
impl Directory {
    /// The number of a library section, by which it is opened.
    fn number(&self) -> Option<u64> {
        self.key.parse().ok()
    }
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Dvr {
    #[serde(default, deserialize_with = "lenient::text")]
    key: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    epg_identifier: Option<String>,
    #[serde(deserialize_with = "lenient::name")]
    lineup: String,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Channel {
    #[serde(default, deserialize_with = "lenient::text")]
    id: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    key: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    identifier: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    title: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    grid_key: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    vcn: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    channel_vcn: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    call_sign: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    thumb: Option<String>,
}
#[derive(Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Stream {
    #[serde(deserialize_with = "lenient::whole_number")]
    pub id: u64,
    #[serde(deserialize_with = "lenient::whole_number")]
    pub stream_type: u8,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub selected: bool,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub default: bool,
    #[serde(default, deserialize_with = "lenient::flag")]
    forced: bool,
    #[serde(default, deserialize_with = "lenient::flag")]
    hearing_impaired: bool,
    #[serde(default, deserialize_with = "lenient::flag")]
    sdh: bool,
    #[serde(default, deserialize_with = "lenient::text")]
    pub extended_display_title: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub display_title: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub title: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub language: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub language_code: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub codec: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub key: Option<String>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub width: Option<u32>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub height: Option<u32>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub bit_depth: Option<u32>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub frame_rate: Option<f64>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub profile: Option<String>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub bitrate: Option<u64>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub channels: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub audio_channel_layout: Option<String>,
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
            title: None,
            language_code: None,
            language: None,
            codec: None,
            key: None,
            forced: false,
            hearing_impaired: false,
            sdh: false,
            width: None,
            height: None,
            bit_depth: None,
            frame_rate: None,
            profile: None,
            bitrate: None,
            channels: None,
            audio_channel_layout: None,
        }
    }

    pub(crate) fn is_forced(&self) -> bool {
        self.forced
    }

    pub(crate) fn is_sdh(&self) -> bool {
        self.hearing_impaired || self.sdh
    }

    /// The server's own name for this track, without the tags [`Self::label`] adds.
    pub(crate) fn title(&self) -> String {
        [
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
        .unwrap_or_else(|| "Track".into())
    }

    pub fn label(&self) -> String {
        let mut label = self.title();
        for (show, tag) in [
            (self.is_sdh(), "SDH"),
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
    #[serde(rename = "type", deserialize_with = "lenient::name")]
    pub kind: String,
    #[serde(deserialize_with = "lenient::whole_number")]
    pub start_time_offset: u64,
    #[serde(deserialize_with = "lenient::whole_number")]
    pub end_time_offset: u64,
}
#[derive(Clone, Default)]
pub struct PlaybackDetails {
    /// The title as its own page describes it, for the player's heading.
    pub item: Option<Box<Metadata>>,
    pub part_id: Option<u64>,
    pub streams: Vec<Stream>,
    pub markers: Vec<Marker>,
    /// The following episode. What the viewer queued plays before it.
    pub next: Option<Box<MediaItem>>,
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
        MediaItem::Music(t) if crate::metadata::keeps_place(MediaKind::Music, t.duration_ms) => {
            t.view_offset_ms
        }
        _ => 0,
    }
}
/// Tiles in one Home row. Its heading opens the rest.
const HUB_TILES: usize = 12;
/// Results of each kind that search asks a server for.
const SEARCH_LIMIT: &str = "20";
/// Titles asked for at once when a grid loads.
const PAGE_SIZE: usize = 120;
const GUIDE_HOUR: u64 = 3600;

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
    pub year: Option<u16>,
    pub leaf_count: u64,
    pub viewed_leaf_count: u64,
}

#[derive(Deserialize)]
#[serde(bound = "T: DeserializeOwned")]
struct MetadataList<T> {
    #[serde(rename = "MediaContainer")]
    data: ItemList<T>,
}

#[derive(Deserialize)]
#[serde(bound = "T: DeserializeOwned")]
struct ItemList<T> {
    #[serde(default, rename = "Metadata", deserialize_with = "lenient::rows")]
    items: Vec<T>,
}

impl<T> MetadataList<T> {
    fn items(self) -> Vec<T> {
        self.data.items
    }
}

/// One row of titles the server suggests, on Home or in a library's Recommended view.
#[derive(Clone)]
pub struct Hub {
    pub hub_identifier: Option<String>,
    pub title: String,
    pub kind: Option<String>,
    pub items: Vec<Metadata>,
    /// Where the whole hub is listed.
    pub path: Option<String>,
    /// Whether that list holds more than `items`.
    pub more: bool,
}

impl Hub {
    fn new(raw: RawHub) -> Option<Self> {
        let title = raw.title.filter(|s| !s.trim().is_empty())?;
        let items: Vec<_> = raw
            .metadata
            .into_iter()
            .filter(|item| !item.rating_key.is_empty())
            .collect();
        let more = raw.more || raw.size.is_some_and(|size| size > items.len());
        (!items.is_empty()).then_some(Self {
            hub_identifier: raw.identifier,
            title,
            kind: raw.kind,
            items,
            path: raw.key.filter(|key| key.starts_with('/')),
            more,
        })
    }

    /// What tells it from the other rows, whatever is in it.
    pub(crate) fn id(&self) -> String {
        let id = self.hub_identifier.as_deref().unwrap_or_default();
        format!("{id}/{}", self.title)
    }

    /// Playlists are in the library they are of.
    fn is_playlists(&self) -> bool {
        self.kind.as_deref() == Some("playlist")
            || self.items.iter().all(|item| item.kind() == Kind::Playlist)
    }

    /// Continue Watching has its own Home row, which also covers every library.
    fn is_continue_watching(&self) -> bool {
        self.hub_identifier.as_deref().is_some_and(|id| {
            [".continue", ".inprogress", "home.ondeck"]
                .iter()
                .any(|part| id.contains(part))
        })
    }
}

/// Every title in a hub, category or person, in pages the server caps.
pub struct Page {
    /// Where it starts. One from the beginning takes the place of whatever was listed.
    pub start: usize,
    pub items: Vec<Metadata>,
    /// How many the server sent, with those that cannot be shown. The next page starts after them.
    pub sent: usize,
    pub total: usize,
}

/// One value of a library filter, such as a genre.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FilterValue {
    pub key: String,
    pub title: String,
}

/// An art tile that opens a library filtered to one genre.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Category {
    /// `/library/sections/1/all?genre=3`.
    pub key: String,
    pub title: String,
    pub thumb: Option<String>,
}

impl Category {
    pub(crate) fn filters(&self) -> impl Iterator<Item = (String, String)> {
        let query = self.key.split_once('?').map_or("", |(_, query)| query);
        url::form_urlencoded::parse(query.as_bytes()).into_owned()
    }
}

/// Everything a title's own page shows.
#[derive(Clone)]
pub struct ItemPage {
    pub item: Metadata,
    /// Seasons of a show, episodes of a season, albums of an artist.
    pub children: Vec<Metadata>,
    /// What Play starts.
    pub target: Option<Box<MediaItem>>,
}

/// Search results from one server.
#[derive(Default)]
pub struct SearchPage {
    pub items: Vec<Metadata>,
    pub people: Vec<Person>,
}

/// Somebody search found on one server.
pub struct Person {
    pub name: String,
    pub thumb: Option<String>,
    /// The server's number for them, by which their page finds all they are in. Directors have none.
    pub number: Option<u64>,
    /// Lists the titles they are in, in the first of the libraries.
    pub key: String,
    pub libraries: Vec<String>,
}

/// The people in search hubs, each of them once. Plex lists somebody for every library that knows
/// them, and other hubs, such as genres, hold what is not a person.
fn people(hubs: &mut [RawHub]) -> Vec<Person> {
    let mut people: Vec<Person> = vec![];
    let hubs = hubs
        .iter_mut()
        .filter(|hub| matches!(hub.kind.as_deref(), Some("actor" | "director")));
    for entry in hubs.flat_map(|hub| hub.directory.drain(..)) {
        let Some(name) = entry.tag.filter(|_| entry.key.starts_with('/')) else {
            continue;
        };
        let number = crate::metadata::actor_number(&entry.key);
        let known = people.iter_mut().find(|known| match number {
            Some(number) => known.number == Some(number),
            None => known.key == entry.key,
        });
        match known {
            Some(known) => {
                known.thumb = known.thumb.take().or(entry.thumb);
                known
                    .libraries
                    .extend(entry.library.filter(|l| !known.libraries.contains(l)));
            }
            None => people.push(Person {
                name,
                thumb: entry.thumb,
                number,
                key: entry.key,
                libraries: entry.library.into_iter().collect(),
            }),
        }
    }
    people
}

/// How much longer than the rest of the library the answer may take to whether there is a tuner.
const TUNER_GRACE: std::time::Duration = std::time::Duration::from_millis(100);

/// The name Live TV is kept under.
const LIVE_TV: &str = "live-tv";

/// Channels and what they air, read together because each names the other.
#[derive(Default, Deserialize, Serialize)]
pub(crate) struct LiveTv {
    pub channels: Vec<MediaItem>,
    pub guide: Vec<EpgAiring>,
    pub parts: HashMap<String, String>,
    pub tuners: HashMap<String, String>,
}

#[derive(Default, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Collection {
    #[serde(deserialize_with = "lenient::name")]
    pub rating_key: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
    #[serde(default, deserialize_with = "lenient::number")]
    pub child_count: Option<usize>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub thumb: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub art: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub summary: Option<String>,
}

#[derive(Clone, Copy, Debug, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum PlaylistType {
    Video,
    Audio,
    Photo,
}

impl PlaylistType {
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
    #[serde(deserialize_with = "lenient::name")]
    pub rating_key: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
    #[serde(deserialize_with = "lenient::known_word")]
    pub playlist_type: PlaylistType,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub smart: bool,
    #[serde(default, deserialize_with = "lenient::number")]
    pub leaf_count: Option<usize>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub composite: Option<String>,
}

#[derive(Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct WatchlistItem {
    #[serde(deserialize_with = "lenient::name")]
    pub rating_key: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
    #[serde(rename = "type", deserialize_with = "lenient::name")]
    pub kind: String,
    #[serde(default, deserialize_with = "lenient::number")]
    pub year: Option<u16>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub thumb: Option<String>,
}

/// The account's Watchlist, and what the connected server has of it.
pub(crate) struct Watchlist {
    pub(crate) items: Vec<WatchlistItem>,
    /// The server's own copies, by Watchlist id.
    pub(crate) titles: HashMap<String, Metadata>,
    /// Why some of the server's libraries could not be searched.
    pub(crate) error: Option<Error>,
}

pub(crate) fn discover_id(guid: &str) -> Option<&str> {
    let key = guid
        .strip_prefix("plex://movie/")
        .or_else(|| guid.strip_prefix("plex://show/"))?;
    validate_key(key).ok()?;
    Some(key)
}

#[derive(Clone)]
pub struct Catalog {
    /// Identifies one loaded server/profile, shared by the UI and its worker.
    pub(crate) id: uuid::Uuid,
    pub(crate) machine_identifier: String,
    pub server_name: Option<String>,
    pub user_name: Option<String>,
    pub shelves: Vec<LibraryShelf>,
    pub shows: Vec<Show>,
    /// Home rows the server suggests, below Continue Watching.
    pub hubs: Vec<Hub>,
    pub(crate) sections: HashMap<String, Arc<PinnedSource>>,
    /// The account's pins on every server; `None` when plex.tv could not be read.
    pub pinned_sources: Option<Vec<PinnedSource>>,
    pub guide: Vec<EpgAiring>,
    pub watched: HashSet<String>,
    /// Server-reported item count per library shelf (PMS `totalSize`), which can exceed the
    /// items loaded into the shelf.
    pub totals: Vec<usize>,
    /// Why Live TV, Continue Watching or Home's rows could not be read. The libraries open without
    /// them.
    pub(crate) live_error: Option<String>,
    /// Whether Live TV is still to be read. Its channels are those of the last time.
    pub(crate) is_live_due: bool,
    /// Whether the server has a tuner, as far as it has said so.
    pub(crate) has_tuner: bool,
    pub(crate) recent_error: Option<String>,
    pub(crate) hubs_error: Option<String>,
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

/// Plex's numeric item type for the titles a library holds.
pub(crate) fn item_type(source: &PinnedSource) -> Option<u32> {
    match source.media_kind()? {
        MediaKind::Movie => Some(1),
        MediaKind::Tv => Some(2),
        // Its artists, as Plex lists a music library itself. Albums and songs are a choice away.
        MediaKind::Music => Some(8),
        MediaKind::Photo => Some(13),
        MediaKind::LiveTv => None,
    }
}

/// Which libraries a catalog lists the titles of.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Titles {
    All,
    /// Channels only. Every other title stays on the server until a page asks for it.
    LiveTv,
}

/// Watchlist titles looked up in one request.
const GUIDS_PER_REQUEST: usize = 50;

/// What a server has with one person in it.
#[derive(Clone, Default)]
pub struct Appearances {
    pub movies: Vec<Metadata>,
    pub shows: Vec<Metadata>,
    /// Only for somebody who is in no movie or show as a whole.
    pub episodes: Vec<Metadata>,
}

impl Appearances {
    /// What there is, under a heading each.
    pub(crate) fn rows(&self) -> Vec<(&'static str, &[Metadata])> {
        [
            ("Movies", &self.movies[..]),
            ("TV Shows", &self.shows[..]),
            ("Episodes", &self.episodes[..]),
        ]
        .into_iter()
        .filter(|(_, items)| !items.is_empty())
        .collect()
    }
}

/// Titles asked for at a time when reading a whole library.
const SECTION_LIMIT: usize = 120;

/// Requests a library load keeps in flight. More would crowd out a small server.
const IN_FLIGHT: usize = 4;

/// Runs `read` over `jobs`, a few at a time, and returns the answers in order. The first failure
/// ends it.
fn in_parallel<T: Sync, R: Send>(
    jobs: &[T],
    read: impl Fn(&T) -> Result<R> + Sync,
) -> Result<Vec<R>> {
    let next = AtomicUsize::new(0);
    let work = || {
        let mut answers = vec![];
        loop {
            let index = next.fetch_add(1, Ordering::Relaxed);
            let Some(job) = jobs.get(index) else {
                return Ok(answers);
            };
            match read(job) {
                Ok(answer) => answers.push((index, answer)),
                Err(error) => {
                    next.store(jobs.len(), Ordering::Relaxed);
                    return Err(error);
                }
            }
        }
    };
    let mut answers = std::thread::scope(|scope| {
        let workers: Vec<_> = (0..IN_FLIGHT.min(jobs.len()))
            .map(|_| scope.spawn(work))
            .collect();
        let mut answers = vec![];
        for worker in workers {
            answers.extend(
                worker
                    .join()
                    .unwrap_or_else(|_| Err(Error::Invalid("library".into())))?,
            );
        }
        Ok::<_, Error>(answers)
    })?;
    answers.sort_unstable_by_key(|(index, _)| *index);
    Ok(answers.into_iter().map(|(_, answer)| answer).collect())
}

/// A library section to read into the shelf at `slot`.
struct SectionRead {
    key: String,
    number: u64,
    filter: u8,
    slot: usize,
}

impl SectionRead {
    fn path(&self, start: usize) -> String {
        let Self { number, filter, .. } = self;
        format!(
            "/library/sections/{number}/all?type={filter}&sort=addedAt:desc&X-Plex-Container-Start={start}&X-Plex-Container-Size={SECTION_LIMIT}"
        )
    }
}

impl Catalog {
    pub(crate) fn set_tuners(
        &mut self,
        parts: HashMap<String, String>,
        tuners: HashMap<String, String>,
        guide: Vec<EpgAiring>,
    ) {
        self.guide = guide;
        self.channels.extend(parts);
        self.tuners.extend(tuners);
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
            hubs: vec![],
            sections: sections
                .iter()
                .map(|(key, title)| ((*key).to_owned(), source(key, title)))
                .collect(),
            pinned_sources: None,
            guide: vec![],
            watched: HashSet::new(),
            totals: vec![0; sections.len()],
            live_error: None,
            is_live_due: false,
            has_tuner: false,
            recent_error: None,
            hubs_error: None,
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
            let (Some((slot, _)), Some(_)) = (section_slot(&section.kind), section.number()) else {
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

    /// Everything on the server, with every title in its libraries.
    pub fn catalog(&self) -> Result<Catalog> {
        self.read_catalog(Titles::All)
    }

    /// What the app opens with: the libraries, but not the titles in them.
    pub(crate) fn launch_catalog(&self) -> Result<Catalog> {
        self.read_catalog(Titles::LiveTv)
    }

    fn read_catalog(&self, titles: Titles) -> Result<Catalog> {
        std::thread::scope(|scope| {
            let pins = scope.spawn(|| self.fetch_pinned_sources());
            let hubs = scope.spawn(|| self.home_hubs());
            let mut catalog = self.server_catalog(titles)?;
            (catalog.hubs, catalog.hubs_error) = optional(
                hubs.join()
                    .unwrap_or_else(|_| Err(Error::Invalid("hubs".into()))),
            );
            // Account settings are optional. An unavailable sidebar must not block PMS browsing.
            catalog.pinned_sources = pins.join().ok().and_then(Result::ok);
            Ok(catalog)
        })
    }

    fn server_catalog(&self, titles: Titles) -> Result<Catalog> {
        let mut shelves: Vec<_> = TABS
            .iter()
            .map(|&(kind, title)| LibraryShelf {
                shelf_id: title.into(),
                title: title.into(),
                kind,
                items: vec![],
            })
            .collect();
        let is_launch = titles == Titles::LiveTv;
        let (directories, recent, tuner) = std::thread::scope(|scope| {
            let recent = scope.spawn(|| self.continue_watching());
            let tuner = (is_launch && !self.is_on_disk()).then(|| {
                let (said, tuner) = std::sync::mpsc::channel();
                let session = self.clone();
                std::thread::spawn(move || said.send(session.has_tuner()));
                tuner
            });
            let directories = self.pms::<Response>("/library/sections")?.data.directory;
            let recent = recent.join();
            let recent = recent.unwrap_or_else(|_| Err(Error::Invalid("hubs".into())));
            Ok::<_, Error>((directories, recent, tuner))
        })?;
        let mut sections = HashMap::new();
        let machine = &self.endpoint.machine_identifier;
        let mut shows = Vec::new();
        let mut channels = HashMap::new();
        let mut tuners = HashMap::new();
        let mut watched = HashSet::new();
        let mut totals = vec![0; TABS.len()];
        let mut reads = vec![];
        for section in directories {
            let (Some((slot, filter)), Some(number)) =
                (section_slot(&section.kind), section.number())
            else {
                continue;
            };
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
            if titles == Titles::All || kind == MediaKind::LiveTv {
                reads.push(SectionRead {
                    key: section.key,
                    number,
                    filter,
                    slot,
                });
            }
        }
        let (loaded, live) = std::thread::scope(|scope| {
            // Home shows nothing of the guide, which can take long to read.
            let live = (!is_launch).then(|| scope.spawn(|| self.live_tv()));
            let loaded = self.section_pages(&reads)?;
            let live = live.map(|live| {
                let live = live.join();
                live.unwrap_or_else(|_| Err(Error::Invalid("live TV".into())))
            });
            Ok::<_, Error>((loaded, live))
        })?;
        let is_live_due = live.is_none();
        let live = live.unwrap_or_else(|| Ok(self.live_tv_before()));
        for (section, (total, pages)) in reads.iter().zip(loaded) {
            let SectionRead { filter, slot, .. } = *section;
            totals[slot] += total;
            for page in pages {
                for item in page.into_iter().flatten() {
                    let kind = item.kind();
                    if kind != Kind::Show && fully_watched(&item) {
                        watched.insert(item.rating_key.clone());
                    }
                    if kind == Kind::Show && filter == 2 {
                        shows.push(Show {
                            section_key: section.key.clone(),
                            key: item.rating_key,
                            title: item.title,
                            thumb: item.thumb,
                            art: item.art,
                            summary: item.summary,
                            year: item.year,
                            leaf_count: item.leaf_count.unwrap_or_default(),
                            viewed_leaf_count: item.viewed_leaf_count.unwrap_or_default(),
                        });
                    } else if kind == Kind::Channel {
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
        }
        // The libraries open without these two. A failure is kept, so neither looks empty.
        let (live, live_error) = optional(live);
        // It was asked beside the rest. Later than that Live TV comes with its channels.
        let has_tuner = tuner.and_then(|tuner| tuner.recv_timeout(TUNER_GRACE).ok());
        let has_tuner = has_tuner.unwrap_or(!live.channels.is_empty());
        shelves[2].items.extend(live.channels);
        channels.extend(live.parts);
        tuners.extend(live.tuners);
        let guide = live.guide;
        let (recent, recent_error) = optional(recent);
        shelves.extend(recent);
        Ok(Catalog {
            id: uuid::Uuid::new_v4(),
            machine_identifier: self.endpoint.machine_identifier.clone(),
            sections,
            pinned_sources: None,
            watched,
            totals,
            live_error,
            is_live_due,
            has_tuner,
            recent_error,
            hubs_error: None,
            shows,
            hubs: vec![],
            server_name: Some(self.endpoint.server_name.clone()),
            user_name: Some(self.user.name().to_owned()),
            shelves,
            guide,
            channels,
            tuners,
        })
    }

    /// How many titles each section has, and all of them, in pages. The first page of a section
    /// says how much the server sends at a time, and the rest are then read side by side.
    fn section_pages(&self, sections: &[SectionRead]) -> Result<Vec<(usize, Vec<Places>)>> {
        let mut loaded = in_parallel(sections, |section| {
            let page = self.section_page(section, 0)?;
            let count = page.metadata.len();
            Ok((page.total_size.unwrap_or(count), vec![page.metadata]))
        })?;
        let mut ranges = vec![];
        for (index, (total, pages)) in loaded.iter_mut().enumerate() {
            let step = pages.iter().map(Vec::len).sum();
            if step == 0 {
                // Nothing here that Multiplex can list, whatever the server counts.
                *total = 0;
                continue;
            }
            ranges.extend(
                (step..*total)
                    .step_by(step)
                    .map(|start| (index, start..(start + step).min(*total))),
            );
        }
        let rest = in_parallel(&ranges, |(index, range)| {
            let mut pages = vec![];
            let mut start = range.start;
            while start < range.end {
                let mut page = self.section_page(&sections[*index], start)?.metadata;
                if page.is_empty() {
                    break;
                }
                page.truncate(range.end - start);
                start += page.len();
                pages.push(page);
            }
            Ok(pages)
        })?;
        for ((index, _), pages) in ranges.iter().zip(rest) {
            loaded[*index].1.extend(pages);
        }
        for (section, (_, pages)) in sections.iter().zip(&loaded) {
            // A PMS that ignores the offset without saying so sends the same page again.
            let mut seen = HashSet::new();
            let mut first = pages.iter().filter_map(|page| page.iter().flatten().next());
            if !first.all(|item| seen.insert(&item.rating_key)) {
                return Err(Error::Invalid(section.path(0)));
            }
        }
        Ok(loaded)
    }

    /// The Watchlist, matched to the movies and shows in `libraries` by asking for just those titles.
    pub(crate) fn matched_watchlist(&self, libraries: &[Arc<PinnedSource>]) -> Result<Watchlist> {
        let items = self.watchlist()?;
        let mut jobs = vec![];
        for library in libraries {
            let kind = match library.media_kind() {
                Some(MediaKind::Movie) => "movie",
                Some(MediaKind::Tv) => "show",
                _ => continue,
            };
            let guids: Vec<_> = items
                .iter()
                .filter(|item| item.kind == kind)
                .map(|item| format!("plex://{kind}/{}", item.rating_key))
                .collect();
            let batches = guids.chunks(GUIDS_PER_REQUEST).map(<[String]>::to_vec);
            jobs.extend(batches.map(|guids| (library.directory_id.as_str(), guids)));
        }
        // One library that fails must not hide what the others have.
        let answers = in_parallel(&jobs, |(section, guids)| {
            // Plex reads a comma as "or".
            let filter: String =
                url::form_urlencoded::byte_serialize(guids.join(",").as_bytes()).collect();
            Ok(self.items(&format!("/library/sections/{section}/all?guid={filter}")))
        })?;
        let (mut titles, mut error) = (HashMap::new(), None);
        for ((section, guids), answer) in jobs.iter().zip(answers) {
            match answer {
                Ok(found) => {
                    for mut item in found {
                        // A server that ignores the filter answers with the whole library.
                        let Some(guid) = item.guid.as_ref().filter(|guid| guids.contains(guid))
                        else {
                            continue;
                        };
                        if let Some(id) = discover_id(guid).map(str::to_owned) {
                            item.library_section_id
                                .get_or_insert_with(|| (*section).to_owned());
                            titles.entry(id).or_insert(item);
                        }
                    }
                }
                Err(failure) => error = error.or(Some(failure)),
            }
        }
        Ok(Watchlist {
            items,
            titles,
            error,
        })
    }

    fn section_page(&self, section: &SectionRead, start: usize) -> Result<Container> {
        let path = section.path(start);
        let page = self.container(&path)?;
        if !page.metadata.is_empty() && page.offset.is_some_and(|offset| offset != start) {
            return Err(Error::Invalid(path));
        }
        Ok(page)
    }

    fn has_tuner(&self) -> bool {
        let dvrs = self.pms::<Response>("/livetv/dvrs");
        dvrs.is_ok_and(|dvrs| !dvrs.data.dvr.is_empty())
    }

    /// Live TV as it was read last, which needs nobody's answer.
    fn live_tv_before(&self) -> LiveTv {
        self.read_kept(LIVE_TV).unwrap_or_default()
    }

    /// [`Self::tuner_channels`], which are kept for the next start.
    pub(crate) fn live_tv(&self) -> Result<LiveTv> {
        if self.is_on_disk() {
            return Ok(self.live_tv_before());
        }
        let live = self.tuner_channels()?;
        self.keep_value(LIVE_TV, &live);
        Ok(live)
    }

    /// Tuner channels and their programs. A server without a DVR has neither.
    fn tuner_channels(&self) -> Result<LiveTv> {
        let machine = &self.endpoint.machine_identifier;
        let mut live = LiveTv {
            channels: vec![],
            guide: vec![],
            parts: HashMap::new(),
            tuners: HashMap::new(),
        };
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
                    live.tuners.insert(channel.clone(), key.clone());
                }
                let title = ch
                    .title
                    .or_else(|| ch.call_sign.clone())
                    .unwrap_or_else(|| channel.clone());
                live.channels.push(MediaItem::LiveTv(LiveTvChannel {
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
            // The guide opens on the current hour, so it needs what began within it too.
            let begin = now.saturating_sub(GUIDE_HOUR);
            let end = now + GUIDE_HOUR * (crate::state::GUIDE_HOURS + 1);
            // Movies and episodes that overlap the window: `beginsAt<=` its end, `endsAt>=` its start.
            let path = format!("/{epg}/grid?type=1,4&beginsAt%3C={end}&endsAt%3E={begin}");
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
                let heading = item
                    .grandparent_title
                    .clone()
                    .unwrap_or_else(|| item.title.clone());
                let subtitle = Some(item.title.clone()).filter(|title| *title != heading);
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
                        live.parts.insert(channel.clone(), part.to_owned());
                    }
                    live.guide.push(EpgAiring {
                        channel_key: channel.clone(),
                        title: heading.clone(),
                        airing_id: item.rating_key.clone(),
                        starts_at_ms: start.saturating_mul(1000),
                        ends_at_ms: end.saturating_mul(1000),
                        is_live: media.on_air.unwrap_or(start <= now && now < end),
                        subtitle: subtitle.clone(),
                        season_number: item.parent_index,
                        episode_number: item.index,
                    });
                }
            }
        }
        Ok(live)
    }

    fn optional_items(&self, path: &str) -> Result<Vec<Metadata>> {
        match self.items(path) {
            Err(Error::Status(_, 403 | 404)) => Ok(vec![]),
            items => items,
        }
    }

    fn items(&self, path: &str) -> Result<Vec<Metadata>> {
        Ok(self.container(path)?.items())
    }

    /// What is at `path`, with every title where the viewer left it: the server may still have to hear
    /// of that.
    fn container(&self, path: &str) -> Result<Container> {
        let mut data = self.pms::<Response>(path)?.data;
        let places = self.places();
        if !places.is_empty() {
            let grouped = data.hub.iter_mut().flat_map(|hub| &mut hub.metadata);
            let titles = data.metadata.iter_mut().flatten().chain(grouped);
            titles.for_each(|item| places.onto(item));
        }
        Ok(data)
    }

    /// A title as the server has it. What was kept of it says nothing about that.
    pub(crate) fn title_there(&self, key: &str) -> Result<Metadata> {
        if self.is_on_disk() {
            return Err(Error::Transport(metadata_path(key)?));
        }
        let data = self.pms::<Response>(&metadata_path(key)?)?.data;
        let mut items = data.items().into_iter();
        items
            .find(|item| item.rating_key == key)
            .ok_or(Error::Media)
    }

    fn hubs(&self, path: &str) -> Result<Vec<Hub>> {
        let hubs = self.container(path)?.hub;
        Ok(hubs.into_iter().filter_map(Hub::new).collect())
    }

    /// The rows Home shows, with the titles Plex gives them. Older servers have none.
    pub fn home_hubs(&self) -> Result<Vec<Hub>> {
        let mut hubs = match self.hubs(&format!("/hubs?count={HUB_TILES}")) {
            Err(Error::Status(_, 403 | 404)) => vec![],
            hubs => hubs?,
        };
        hubs.retain(|hub| !hub.is_continue_watching() && !hub.is_playlists());
        Ok(hubs)
    }

    pub fn section_hubs(&self, section: &str, count: usize) -> Result<Vec<Hub>> {
        validate_key(section)?;
        self.hubs(&format!("/hubs/sections/{section}?count={count}"))
    }

    /// Titles from `start` in a hub, category or person list.
    pub fn list(&self, key: &str, start: usize) -> Result<Page> {
        let join = if key.contains('?') { '&' } else { '?' };
        let path =
            format!("{key}{join}X-Plex-Container-Start={start}&X-Plex-Container-Size={PAGE_SIZE}");
        let data = self.container(&path)?;
        // A server that ignores paging sends everything at once.
        if start > 0 && data.offset != Some(start) {
            return Ok(Page {
                start,
                items: vec![],
                sent: 0,
                total: start,
            });
        }
        let grouped: usize = data.hub.iter().map(|hub| hub.metadata.len()).sum();
        let sent = data.metadata.len() + grouped;
        Ok(Page {
            start,
            total: data.total_size.unwrap_or(start + sent),
            sent,
            items: data.items(),
        })
    }

    /// The types, filters and sorts a library offers.
    pub fn library_meta(&self, section: &str) -> Result<LibraryMeta> {
        validate_key(section)?;
        let path = format!(
            "/library/sections/{section}/all?includeMeta=1&X-Plex-Container-Start=0&X-Plex-Container-Size=0"
        );
        Ok(self.pms::<Response>(&path)?.data.meta.unwrap_or_default())
    }

    pub fn library_page(&self, section: &str, query: &LibraryQuery, start: usize) -> Result<Page> {
        validate_key(section)?;
        let pairs = url::form_urlencoded::Serializer::new(String::new())
            .extend_pairs(query.pairs())
            .finish();
        self.list(&format!("/library/sections/{section}/all?{pairs}"), start)
    }

    /// Values of one filter, from the path the server gave for it.
    pub fn filter_values(&self, key: &str) -> Result<Vec<FilterValue>> {
        let values = self.pms::<Response>(key)?.data.directory;
        Ok(values
            .into_iter()
            .filter_map(|value| {
                Some(FilterValue {
                    title: value.title?,
                    key: value.key,
                })
            })
            .filter(|value: &FilterValue| !value.key.is_empty())
            .collect())
    }

    pub fn categories(&self, section: &str) -> Result<Vec<Category>> {
        validate_key(section)?;
        let path = format!("/library/sections/{section}/categories");
        let categories = self.pms::<Response>(&path)?.data.directory;
        Ok(categories
            .into_iter()
            .filter_map(|category| {
                Some(Category {
                    title: category.title?,
                    key: category.key,
                    thumb: category.thumb,
                })
            })
            .filter(|category: &Category| !category.key.is_empty())
            .collect())
    }

    /// An item with its credits, what is inside it, and what Play starts. List rows carry none of
    /// these, so an item's page always comes from here.
    pub fn item_page(&self, key: &str) -> Result<ItemPage> {
        let item = self
            .items(&metadata_path(key)?)?
            .into_iter()
            .find(|item| item.rating_key == key)
            .ok_or(Error::Media)?;
        let mut children = if item.kind().has_children() {
            self.children(key)?
        } else {
            vec![]
        };
        for child in &mut children {
            inherit(child, &item);
        }
        let machine = &self.endpoint.machine_identifier;
        let target = match item.kind() {
            Kind::Show => self.show_target(&children)?,
            Kind::Season | Kind::Album => play_first(&children),
            _ => Some(item.clone()),
        };
        Ok(ItemPage {
            target: target.and_then(|t| t.playable(machine)).map(Box::new),
            item,
            children,
        })
    }

    /// Everything with this person in it, in these libraries, newest first.
    pub(crate) fn appearances(
        &self,
        person: u64,
        libraries: &[(String, MediaKind)],
    ) -> Result<Appearances> {
        let list = |kind: MediaKind, number: u32| -> Result<Vec<Metadata>> {
            let mut found = vec![];
            for (section, _) in libraries.iter().filter(|(_, k)| *k == kind) {
                validate_key(section)?;
                found.extend(self.items(&format!(
                    "/library/sections/{section}/all?type={number}&actor={person}&sort=originallyAvailableAt:desc"
                ))?);
            }
            Ok(found)
        };
        let movies = list(MediaKind::Movie, 1)?;
        let shows = list(MediaKind::Tv, 2)?;
        // Somebody who is a guest in one episode is in no show as a whole.
        let episodes = if movies.is_empty() && shows.is_empty() {
            list(MediaKind::Tv, 4)?
        } else {
            vec![]
        };
        Ok(Appearances {
            movies,
            shows,
            episodes,
        })
    }

    /// Every song of an artist, album after album.
    pub fn songs(&self, artist: &str) -> Result<Vec<Metadata>> {
        let path = format!("{}/allLeaves", metadata_path(artist)?);
        let (mut songs, mut start) = (vec![], 0);
        loop {
            let page = self.list(&path, start)?;
            start += page.sent;
            songs.extend(page.items);
            if page.sent == 0 || start >= page.total {
                return Ok(songs);
            }
        }
    }

    /// The episode a show plays, reading no more seasons than it takes to find it. Specials are
    /// season zero, and wait until every numbered season is watched.
    fn show_target(&self, seasons: &[Metadata]) -> Result<Option<Metadata>> {
        let is_special = |season: &&Metadata| season.index == Some(0);
        let numbered = seasons.iter().filter(|s| !is_special(s));
        let mut fallback = None;
        for season in numbered.chain(seasons.iter().filter(is_special)) {
            if season.is_watched() && fallback.is_some() {
                continue;
            }
            let episodes = self.children(&season.rating_key)?;
            if let Some(episode) = play_first(&episodes) {
                if episode.episode_progress() != EpisodeProgress::Watched {
                    return Ok(Some(episode));
                }
                fallback.get_or_insert(episode);
            }
        }
        Ok(fallback)
    }

    pub fn collections(&self, section: &str) -> Result<Vec<Collection>> {
        validate_key(section)?;
        let path = format!("/library/sections/{section}/collections");
        Ok(self.pms::<MetadataList<Collection>>(&path)?.items())
    }

    pub fn collection_children(&self, key: &str) -> Result<Vec<Metadata>> {
        validate_key(key)?;
        self.items(&format!("/library/collections/{key}/children"))
    }

    pub fn playlists(&self, kind: PlaylistType) -> Result<Vec<Playlist>> {
        // PMS can ignore sectionID.
        let mut playlists = self.pms::<MetadataList<Playlist>>("/playlists")?.items();
        playlists.retain(|playlist| playlist.playlist_type == kind);
        Ok(playlists)
    }

    pub fn playlist_items(&self, key: &str) -> Result<Vec<Metadata>> {
        validate_key(key)?;
        self.items(&format!("/playlists/{key}/items"))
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

    pub fn rename_playlist(&self, key: &str, title: &str) -> Result<()> {
        validate_key(key)?;
        let query = url::form_urlencoded::Serializer::new(String::new())
            .append_pair("title", title.trim())
            .finish();
        self.pms_request("PUT", &format!("/playlists/{key}?{query}"))?;
        Ok(())
    }

    /// Moves a playlist item to follow `after`, or to the top without one.
    pub fn move_playlist_item(&self, key: &str, item: &str, after: Option<&str>) -> Result<()> {
        for id in [key, item].into_iter().chain(after) {
            validate_key(id)?;
        }
        let after = after.map_or(String::new(), |id| format!("?after={id}"));
        self.pms_request("PUT", &format!("/playlists/{key}/items/{item}/move{after}"))?;
        Ok(())
    }

    /// Takes an item out of a playlist. The title itself stays in the library.
    pub fn remove_playlist_item(&self, key: &str, item: &str) -> Result<()> {
        validate_key(key)?;
        validate_key(item)?;
        self.pms_request("DELETE", &format!("/playlists/{key}/items/{item}"))?;
        Ok(())
    }

    /// Plex answers with three of each kind unless asked for more, and leaves collections out unless
    /// asked for them.
    pub fn search(&self, query: &str) -> Result<SearchPage> {
        let query = url::form_urlencoded::Serializer::new(String::new())
            .append_pair("query", query.trim())
            .append_pair("limit", SEARCH_LIMIT)
            .append_pair("includeCollections", "1")
            .finish();
        let mut data = self.container(&format!("/hubs/search?{query}"))?;
        let people = people(&mut data.hub);
        Ok(SearchPage {
            items: data.items(),
            people,
        })
    }

    /// What is inside a show, season, artist or album.
    pub fn children(&self, key: &str) -> Result<Vec<Metadata>> {
        self.items(&format!("{}/children", metadata_path(key)?))
    }

    /// Look up the next numbered season only at a boundary. Skip specials
    /// and tolerate missing seasons in a partially available library.
    fn next_season(&self, series: &str, season: u32) -> Result<Vec<Metadata>> {
        let next = self
            .children(series)?
            .into_iter()
            .filter(|i| i.kind() == Kind::Season && i.index.is_some_and(|n| n > season))
            .min_by_key(|i| i.index);
        match next {
            Some(season) => self.children(&season.rating_key),
            None => Ok(vec![]),
        }
    }
    fn next_episode(&self, item: &Metadata) -> Result<Option<Box<MediaItem>>> {
        let (Some(parent), Some(series), Some(season), Some(index)) = (
            &item.parent_rating_key,
            &item.grandparent_rating_key,
            item.parent_index,
            item.index,
        ) else {
            return Ok(None);
        };
        let mut next = self
            .children(parent)?
            .into_iter()
            .filter(|i| i.kind() == Kind::Episode && i.index.is_some_and(|n| n > index))
            .min_by_key(|i| i.index);
        if next.is_none() {
            next = self
                .next_season(series, season)?
                .into_iter()
                .filter(|i| i.kind() == Kind::Episode)
                .min_by_key(|i| i.index);
        }
        Ok(next
            .and_then(|i| i.playable(&self.endpoint.machine_identifier))
            .map(Box::new))
    }
    pub fn continue_watching(&self) -> Result<Option<LibraryShelf>> {
        let machine = &self.endpoint.machine_identifier;
        let items: Vec<_> = self
            .optional_items("/hubs/continueWatching")?
            .into_iter()
            .filter_map(|item| recent(item).playable(machine))
            .collect();
        let kind = items.first().map(MediaItem::media_kind);
        Ok(kind.map(|kind| LibraryShelf {
            shelf_id: "recent".into(),
            title: "Continue Watching".into(),
            kind,
            items,
        }))
    }
    pub fn library_item(&self, key: &str) -> Result<MediaItem> {
        self.items(&metadata_path(key)?)?
            .into_iter()
            .find(|item| item.rating_key == key)
            .and_then(|item| item.playable(&self.endpoint.machine_identifier))
            .ok_or(Error::Media)
    }
    pub fn playback_details(&self, key: &str) -> Result<PlaybackDetails> {
        let data = self
            .pms::<Response>(&format!("{}?includeMarkers=1", metadata_path(key)?))?
            .data;
        let mut item = data
            .metadata
            .into_iter()
            .flatten()
            .find(|i| i.rating_key == key)
            .ok_or(Error::Media)?;
        let next = if item.kind() == Kind::Episode {
            match self.next_episode(&item) {
                Err(Error::Status(_, 403 | 404)) => None,
                result => result?,
            }
        } else {
            None
        };
        // The streams move out below, and with them the picture size a sparse item only names there.
        if let Some(media) = item.media.first_mut() {
            media.video_resolution = media.resolution();
        }
        let (part_id, streams) = item
            .media
            .first_mut()
            .and_then(|m| m.parts.first_mut())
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
                    std::mem::take(&mut p.streams),
                )
            })
            .unwrap_or_default();
        Ok(PlaybackDetails {
            part_id,
            markers: std::mem::take(&mut item.markers),
            next,
            streams,
            item: Some(Box::new(item)),
        })
    }

    /// Tunes `item` under the name `id` when it is a channel with a tuner.
    pub(crate) fn tune_channel(
        &self,
        catalog: &Catalog,
        item: &MediaItem,
        id: uuid::Uuid,
    ) -> Result<Option<Tuned>> {
        let MediaItem::LiveTv(channel) = item else {
            return Ok(None);
        };
        if channel.server_machine_id != self.endpoint.machine_identifier {
            return Err(Error::Media);
        }
        let dvr = catalog.tuners.get(&channel.channel_key);
        dvr.map(|dvr| self.tune(dvr, &channel.channel_key, id))
            .transpose()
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
            // A guide may list a channel's stream. Without one, only a tuner has it.
            MediaItem::LiveTv(c) => match catalog.channels.get(&c.channel_key) {
                Some(part) => part,
                None => {
                    let tuned = self.tune_channel(catalog, item, uuid::Uuid::new_v4())?;
                    return Ok(tuned.ok_or(Error::Media)?.url);
                }
            },
        };
        self.stream(key)
    }
}

/// What was read, or nothing and why.
fn optional<T: Default>(result: Result<T>) -> (T, Option<String>) {
    match result {
        Ok(value) => (value, None),
        Err(error) => (T::default(), Some(error.to_string())),
    }
}

/// A played leaf with no resume point. A rewatch in progress is not fully watched.
fn fully_watched(item: &Metadata) -> bool {
    item.view_count.unwrap_or_default() > 0 && item.resume_ms() == 0
}

/// Continue Watching rows can carry empty artwork paths, which would hide a usable fallback.
fn recent(mut item: Metadata) -> Metadata {
    item.art = item.art.or_else(|| item.grandparent_art.take());
    item
}

/// Fills in what a child leaves out because its parent already says it.
fn inherit(child: &mut Metadata, parent: &Metadata) {
    let or = |own: &mut Option<String>, theirs: &Option<String>| {
        if own.is_none() {
            own.clone_from(theirs);
        }
    };
    or(
        &mut child.library_section_title,
        &parent.library_section_title,
    );
    or(&mut child.library_section_id, &parent.library_section_id);
    match (parent.kind(), child.kind()) {
        (Kind::Show, Kind::Season) => {
            or(&mut child.parent_title, &Some(parent.title.clone()));
            or(&mut child.parent_thumb, &parent.thumb);
        }
        (Kind::Season, Kind::Episode) => {
            or(&mut child.grandparent_title, &parent.parent_title);
            or(&mut child.grandparent_rating_key, &parent.parent_rating_key);
            or(&mut child.grandparent_thumb, &parent.parent_thumb);
        }
        _ => {}
    }
}

/// The episode or track a season or album plays. An album starts at its first song, heard before or
/// not, and a spoken book at the chapter it is at.
fn play_first(children: &[Metadata]) -> Option<Metadata> {
    let playable: Vec<_> = children.iter().filter(|c| c.is_playable()).collect();
    if playable.first()?.kind() == Kind::Track {
        return crate::play_list::first(children).cloned();
    }
    let progress: Vec<_> = playable.iter().map(|c| c.episode_progress()).collect();
    playable
        .get(episode_to_play(&progress)?)
        .map(|item| (*item).clone())
}

impl PlaybackDetails {
    /// How long before the end the next title is offered, and counted down to. All apps have the
    /// same, so that everybody in a room sees it together.
    pub(crate) const COUNTDOWN_MS: u64 = 5_000;

    /// Whether the next title is offered by now: from the credits, or shortly before the end.
    pub(crate) fn is_ending(&self, t: &crate::playback::PlaybackTelemetry) -> bool {
        let credits = self.markers.iter().filter(|m| m.kind == "credits");
        let credits = credits.map(|m| m.start_time_offset).min();
        t.duration_ms > 0
            && (t.state == crate::playback::TransportState::Idle
                || t.position_ms + Self::COUNTDOWN_MS >= t.duration_ms
                || credits.is_some_and(|start| t.position_ms >= start))
    }

    /// Seconds until the next title plays by itself: only in the last ones, since a film can go on
    /// during and after its credits, and not while it is paused there.
    pub(crate) fn countdown(&self, t: &crate::playback::PlaybackTelemetry) -> Option<u64> {
        let left = t.duration_ms.saturating_sub(t.position_ms);
        let counts = t.state == crate::playback::TransportState::Playing
            && (1..=Self::COUNTDOWN_MS).contains(&left);
        counts.then(|| left.div_ceil(1000))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn the_next_title_is_offered_from_the_credits_and_counted_down_to_at_the_end()
    -> serde_json::Result<()> {
        use crate::playback::{
            PlaybackBackend,
            TransportState::{Idle, Paused, Playing},
        };
        let credits = serde_json::from_value(json!(
            {"type": "credits", "startTimeOffset": 90_000, "endTimeOffset": 140_000}
        ))?;
        let with_credits = PlaybackDetails {
            markers: vec![credits],
            ..Default::default()
        };
        let without = PlaybackDetails::default();
        let mut tel = crate::state::DesktopState::demo().video.telemetry();
        tel.duration_ms = 140_000;
        let mut at = |position_ms, state| {
            (tel.position_ms, tel.state) = (position_ms, state);
            let shown = [&with_credits, &without].map(|details| details.is_ending(&tel));
            (shown, without.countdown(&tel))
        };
        assert_eq!(at(89_000, Playing), ([false, false], None));
        // The credits play on: nothing counts yet.
        assert_eq!(at(95_000, Playing), ([true, false], None));
        assert_eq!(at(134_999, Playing), ([true, false], None));
        assert_eq!(at(135_000, Playing), ([true, true], Some(5)));
        assert_eq!(at(139_500, Playing), ([true, true], Some(1)));
        assert_eq!(at(137_000, Paused), ([true, true], None));
        assert_eq!(at(140_000, Idle), ([true, true], None));
        Ok(())
    }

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
    fn home_hubs_keep_their_titles_and_skip_continue_watching() -> serde_json::Result<()> {
        let response: Response = serde_json::from_value(json!({"MediaContainer":{"Hub":[
            {"hubIdentifier":"home.continue","title":"Continue","Metadata":[{"ratingKey":"1","title":"A"}]},
            {"hubIdentifier":"home.movies.recent","title":"Recently Added Movies","type":"movie",
             "key":"/library/sections/1/all","size":1,"more":true,
             "Metadata":[{"ratingKey":"101","type":"movie","title":"First Light"}]},
            {"hubIdentifier":"home.television.recent","title":"Recently Added TV","size":1,
             "key":"https://elsewhere.example/hub","Metadata":[{"ratingKey":"201","title":"B"}]},
            {"title":"Empty","Metadata":[]}, {"title":" ","Metadata":[{"ratingKey":"9","title":"C"}]}
        ]}}))?;
        let hubs: Vec<_> = response.data.hub.into_iter().filter_map(Hub::new).collect();
        assert_eq!(hubs.len(), 3);
        assert!(hubs[0].is_continue_watching());
        assert!(!hubs[1].is_continue_watching());
        assert_eq!(hubs[1].title, "Recently Added Movies");
        assert!(hubs[1].more && !hubs[2].more);
        assert_eq!(hubs[1].path.as_deref(), Some("/library/sections/1/all"));
        // Only the server's own paths are followed.
        assert_eq!(hubs[2].path, None);
        Ok(())
    }

    #[test]
    fn search_finds_each_person_once_with_the_libraries_they_are_in() -> serde_json::Result<()> {
        let listed = |name: &str, path: &str, library: &str| {
            json!({"tag": name, "key": format!("/library/sections/{path}"),
                "librarySectionTitle": library})
        };
        let mut response: Response = serde_json::from_value(json!({"MediaContainer":{"Hub":[
            {"type":"actor","Directory":[
                listed("Ana Reyes", "1/all?actor=5", "Movies"),
                {"tag":"Ana Reyes","key":"/library/sections/2/all?actor=5",
                 "librarySectionTitle":"TV Shows","thumb":"https://people.invalid/5.jpg"},
                listed("Ana Reyes", "2/all?actor=6", "TV Shows"),
                {"tag":"No Page"}]},
            {"type":"director","Directory":[listed("Ana Reyes", "1/all?director=5", "Movies")]},
            {"type":"genre","Directory":[listed("Anarchy", "1/all?genre=9", "Movies")]}
        ]}}))?;
        let found = people(&mut response.data.hub);
        let found: Vec<_> = found
            .iter()
            .map(|p| (p.name.as_str(), p.number, p.libraries.join(", ")))
            .collect();
        assert_eq!(
            found,
            [
                ("Ana Reyes", Some(5), "Movies, TV Shows".to_owned()),
                // Somebody else by the same name.
                ("Ana Reyes", Some(6), "TV Shows".to_owned()),
                ("Ana Reyes", None, "Movies".to_owned()),
            ]
        );
        Ok(())
    }

    #[test]
    fn a_category_opens_the_library_filtered_to_its_genre() {
        let category = Category {
            key: "/library/sections/1/all?genre=3&title=Sci%20Fi".into(),
            title: "Sci-Fi".into(),
            thumb: None,
        };
        let filters: Vec<_> = category.filters().collect();
        assert_eq!(
            filters,
            [("genre", "3"), ("title", "Sci Fi")].map(|(k, v)| (k.into(), v.into()))
        );
    }

    #[test]
    fn a_season_plays_its_next_episode_and_children_know_their_parents() -> serde_json::Result<()> {
        let season: Metadata = serde_json::from_value(json!({
            "ratingKey":"202","type":"season","title":"Season 1","parentTitle":"Orbital",
            "parentRatingKey":"201","librarySectionTitle":"TV Shows"
        }))?;
        let episode = |key: &str, watched: u8| -> serde_json::Result<Metadata> {
            serde_json::from_value(json!({
                "ratingKey":key,"type":"episode","title":key,"viewCount":watched,
                "Media":[{"Part":[{"key":"/part"}]}]
            }))
        };
        let missing: Metadata =
            serde_json::from_value(json!({"ratingKey":"0","type":"episode","title":"No file"}))?;
        let mut episodes = vec![missing, episode("203", 1)?, episode("204", 0)?];
        let first = play_first(&episodes).map(|episode| episode.rating_key);
        assert_eq!(first.as_deref(), Some("204"));
        assert!(play_first(&episodes[..1]).is_none());
        inherit(&mut episodes[1], &season);
        assert_eq!(episodes[1].series(), Some(("201", "Orbital")));
        assert_eq!(
            episodes[1].library_section_title.as_deref(),
            Some("TV Shows")
        );
        Ok(())
    }

    #[test]
    fn play_starts_an_album_at_its_first_song_and_a_book_at_the_chapter_it_is_at()
    -> serde_json::Result<()> {
        let album = |minutes: u64| -> serde_json::Result<Vec<Metadata>> {
            let track = |key: &str, count: u64, offset: u64| {
                json!({"ratingKey": key, "type": "track", "title": key, "viewCount": count,
                    "duration": minutes * 60_000, "viewOffset": offset,
                    "Media": [{"Part": [{"key": "/file.mp3"}]}]})
            };
            serde_json::from_value(json!([track("1", 1, 0), track("2", 0, 60_000)]))
        };
        let start = |tracks: &[Metadata]| play_first(tracks).map(|track| track.rating_key);
        assert_eq!(start(&album(4)?).as_deref(), Some("1"));
        assert_eq!(start(&album(90)?).as_deref(), Some("2"));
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
        // A count that is none is left out, and the playlist stays.
        value["leafCount"] = json!("-1");
        assert_eq!(
            serde_json::from_value::<Playlist>(value.clone())?.leaf_count,
            None
        );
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

    /// A server holding `total` movies that sends at most 50 at a time, and answers requests side
    /// by side. Returns the catalog it leads to and the most page requests it saw at once.
    fn read_library(
        total: usize,
        honest: bool,
    ) -> std::result::Result<(Result<Catalog>, usize), Box<dyn std::error::Error>> {
        use std::io::{BufRead, BufReader, Write};
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let (uri, port) = (origin.clone(), listener.local_addr()?.port());
        let (open, most) = (Arc::new(AtomicUsize::new(0)), Arc::new(AtomicUsize::new(0)));
        let seen = most.clone();
        std::thread::spawn(move || {
            for stream in listener.incoming().map_while(std::result::Result::ok) {
                let (uri, open, seen) = (uri.clone(), open.clone(), seen.clone());
                std::thread::spawn(move || -> std::io::Result<()> {
                    let mut stream = stream;
                    let mut lines = BufReader::new(stream.try_clone()?).lines();
                    let request = lines.next().transpose()?.unwrap_or_default();
                    while lines.next().transpose()?.is_some_and(|l| !l.is_empty()) {}
                    let target = request.split(' ').nth(1).unwrap_or_default();
                    let page = target.starts_with("/library/sections/1/all");
                    let body = if page {
                        seen.fetch_max(open.fetch_add(1, Ordering::SeqCst) + 1, Ordering::SeqCst);
                        std::thread::sleep(std::time::Duration::from_millis(40));
                        open.fetch_sub(1, Ordering::SeqCst);
                        let start = target
                            .split_once("Start=")
                            .and_then(|(_, rest)| rest.split('&').next()?.parse().ok())
                            .filter(|_| honest)
                            .unwrap_or(0);
                        let items: Vec<_> = (start..total)
                            .take(50)
                            .map(|i| json!({"ratingKey":i.to_string(),"type":"movie","title":"M",
                                "Media":[{"Part":[{"key":"/m.mp4"}]}]}))
                            .collect();
                        json!({"MediaContainer":{"totalSize":total,"Metadata":items}})
                    } else if target.starts_with("/api/v2/resources") {
                        json!([{"name":"PMS","provides":"server","clientIdentifier":"pms","connections":[
                            {"uri":uri,"protocol":"http","address":"127.0.0.1","port":port,"local":true,"relay":false}]}])
                    } else if target.starts_with("/api/v2/user") {
                        json!({"id":1})
                    } else {
                        json!({"MediaContainer":{"machineIdentifier":"pms",
                            "Directory":[{"key":"1","type":"movie"}]}})
                    }
                    .to_string();
                    let size = body.len();
                    write!(
                        stream,
                        "HTTP/1.1 200 OK\r\nContent-Length: {size}\r\nConnection: close\r\n\r\n{body}"
                    )
                });
            }
        });
        let session = crate::net::Client::new(Some(&origin))?.connect_with_token("account")?;
        Ok((session.catalog(), most.load(Ordering::SeqCst)))
    }

    #[test]
    fn a_large_library_is_read_side_by_side_and_stays_in_order()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let (catalog, at_once) = read_library(620, true)?;
        let catalog = catalog?;
        let keys: Vec<_> = catalog.shelves[0]
            .items
            .iter()
            .map(MediaItem::key)
            .collect();
        let expected: Vec<_> = (0..620).map(|i| i.to_string()).collect();
        assert_eq!(keys, expected);
        assert_eq!(catalog.totals[0], 620);
        assert!((2..=IN_FLIGHT).contains(&at_once), "{at_once} at once");
        // One that sends its first page whatever was asked for is an error, not a longer library.
        assert!(matches!(
            read_library(620, false)?.0,
            Err(Error::Invalid(_))
        ));
        assert_eq!(read_library(0, true)?.0?.totals[0], 0);
        Ok(())
    }

    #[test]
    fn a_watchlist_is_matched_by_asking_only_for_its_own_titles()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        use std::io::{BufRead, BufReader, Write};
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let (uri, port) = (origin.clone(), listener.local_addr()?.port());
        let (asked, requests) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            for stream in listener.incoming().map_while(std::result::Result::ok) {
                let (uri, asked) = (uri.clone(), asked.clone());
                std::thread::spawn(move || -> std::io::Result<()> {
                    let mut stream = stream;
                    let mut lines = BufReader::new(stream.try_clone()?).lines();
                    let request = lines.next().transpose()?.unwrap_or_default();
                    while lines.next().transpose()?.is_some_and(|l| !l.is_empty()) {}
                    let target = request.split(' ').nth(1).unwrap_or_default();
                    let path = target.split('?').next().unwrap_or_default();
                    let title = |key: &str, kind: &str, id: &str| json!({"ratingKey":key,"type":kind,"title":key,"guid":format!("plex://{kind}/{id}")});
                    let listed =
                        |id: &str, kind: &str| json!({"ratingKey":id,"type":kind,"title":id});
                    let (status, body) = match path {
                        "/library/sections/watchlist/all" => (
                            200,
                            json!({"MediaContainer":{"Metadata":[
                            listed("heat", "movie"), listed("dark", "show"), listed("gone", "movie")]}}),
                        ),
                        // Ignores the filter and answers with the whole library.
                        "/library/sections/1/all" => (
                            200,
                            json!({"MediaContainer":{"Metadata":[
                            title("10", "movie", "other"), title("11", "movie", "heat")]}}),
                        ),
                        "/library/sections/2/all" => (500, json!({})),
                        "/library/sections/3/all" => (
                            200,
                            json!({"MediaContainer":{"Metadata":[
                            title("30", "show", "dark")]}}),
                        ),
                        "/library/sections" => (
                            200,
                            json!({"MediaContainer":{"Directory":[
                            {"key":"1","type":"movie"},{"key":"2","type":"show"},
                            {"key":"3","type":"show"},{"key":"4","type":"artist"}]}}),
                        ),
                        "/api/v2/resources" => (
                            200,
                            json!([{"name":"PMS","provides":"server",
                            "clientIdentifier":"pms","connections":[{"uri":uri,"protocol":"http",
                            "address":"127.0.0.1","port":port,"local":true,"relay":false}]}]),
                        ),
                        "/api/v2/user" => (200, json!({"id":1})),
                        _ => (200, json!({"MediaContainer":{"machineIdentifier":"pms"}})),
                    };
                    if target.contains("guid=") {
                        let _ = asked.send(target.to_owned());
                    }
                    let (body, size) = (body.to_string(), body.to_string().len());
                    write!(
                        stream,
                        "HTTP/1.1 {status} X\r\nContent-Length: {size}\r\nConnection: close\r\n\r\n{body}"
                    )
                });
            }
        });
        let session = crate::net::Client::new(Some(&origin))?.connect_with_token("account")?;
        let catalog = session.launch_catalog()?;
        let libraries: Vec<_> = ["1", "2", "3", "4"]
            .map(|key| catalog.sections[key].clone())
            .into();
        let watchlist = session.matched_watchlist(&libraries)?;
        assert_eq!(watchlist.items.len(), 3);
        let found = |id: &str| {
            let title = watchlist.titles.get(id)?;
            Some((
                title.rating_key.as_str(),
                title.library_section_id.as_deref()?,
            ))
        };
        assert_eq!(found("heat"), Some(("11", "1")));
        assert_eq!(found("dark"), Some(("30", "3")));
        assert_eq!(watchlist.titles.len(), 2);
        // The library that failed hides nothing the others have, and is not passed over in silence.
        assert!(matches!(watchlist.error, Some(Error::Status(_, 500))));
        let mut requests: Vec<_> = requests.try_iter().collect();
        requests.sort();
        assert_eq!(
            requests,
            [
                "/library/sections/1/all?guid=plex%3A%2F%2Fmovie%2Fheat%2Cplex%3A%2F%2Fmovie%2Fgone",
                "/library/sections/2/all?guid=plex%3A%2F%2Fshow%2Fdark",
                "/library/sections/3/all?guid=plex%3A%2F%2Fshow%2Fdark",
            ]
        );
        Ok(())
    }
}
