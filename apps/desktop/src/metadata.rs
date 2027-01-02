//! One Plex library item as PMS describes it, and the text its page and tiles show.
//!
//! List rows and an item's own `/library/metadata/:id` share this shape, but only the latter
//! carries credits and streams.
use mpx_core_rs::EpisodeProgress;
use mpx_protocol::{
    ArtworkRef, AudioCodec, LiveTvChannel, MediaItem, MediaKind, MovieItem, MusicTrack, PhotoItem,
    TvEpisode, lenient,
};
use serde::Deserialize;

use crate::catalog::{Marker, Stream};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Movie,
    Show,
    Season,
    Episode,
    Artist,
    Album,
    Track,
    Photo,
    PhotoAlbum,
    /// A home video, which lies among the photos.
    Clip,
    Collection,
    Playlist,
    Channel,
    Other,
}

impl Kind {
    fn new(name: &str) -> Self {
        match name {
            "movie" => Self::Movie,
            "show" => Self::Show,
            "season" => Self::Season,
            "episode" => Self::Episode,
            "artist" => Self::Artist,
            "album" => Self::Album,
            "track" => Self::Track,
            "photo" => Self::Photo,
            "photoalbum" => Self::PhotoAlbum,
            "clip" => Self::Clip,
            "collection" => Self::Collection,
            "playlist" => Self::Playlist,
            "channel" => Self::Channel,
            _ => Self::Other,
        }
    }

    const fn name(self) -> &'static str {
        match self {
            Self::Movie => "movie",
            Self::Show => "show",
            Self::Season => "season",
            Self::Episode => "episode",
            Self::Artist => "artist",
            Self::Album => "album",
            Self::Track => "track",
            Self::Photo => "photo",
            Self::PhotoAlbum => "photoalbum",
            Self::Clip => "clip",
            Self::Collection => "collection",
            Self::Playlist => "playlist",
            Self::Channel => "channel",
            Self::Other => "",
        }
    }

    pub const fn label(self) -> &'static str {
        match self {
            Self::Movie => "Movie",
            Self::Show => "TV Show",
            Self::Season => "Season",
            Self::Episode => "Episode",
            Self::Artist => "Artist",
            Self::Album => "Album",
            Self::Track => "Track",
            Self::Photo => "Photo",
            Self::PhotoAlbum => "Photo Album",
            Self::Clip => "Video",
            Self::Collection => "Collection",
            Self::Playlist => "Playlist",
            Self::Channel => "Live TV",
            Self::Other => "Item",
        }
    }

    /// The media kind whose tile shape and icon this item takes.
    pub const fn media(self) -> MediaKind {
        match self {
            Self::Show | Self::Season | Self::Episode => MediaKind::Tv,
            Self::Artist | Self::Album | Self::Track => MediaKind::Music,
            Self::Photo | Self::PhotoAlbum | Self::Clip => MediaKind::Photo,
            Self::Channel => MediaKind::LiveTv,
            Self::Movie | Self::Collection | Self::Playlist | Self::Other => MediaKind::Movie,
        }
    }

    /// Whether this item is opened to reach what is inside it, rather than played itself.
    pub const fn has_children(self) -> bool {
        matches!(
            self,
            Self::Show | Self::Season | Self::Artist | Self::Album | Self::PhotoAlbum
        )
    }
}

#[derive(Clone, Debug, Default, Deserialize)]
pub struct Tag {
    #[serde(default, deserialize_with = "lenient::number")]
    pub id: Option<u64>,
    /// What lists everything else with this tag, such as `actor=5`.
    #[serde(default, deserialize_with = "lenient::text")]
    pub filter: Option<String>,
    #[serde(deserialize_with = "lenient::name")]
    pub tag: String,
    #[serde(default, deserialize_with = "lenient::text")]
    pub role: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub thumb: Option<String>,
}

/// A track this long is no song: music libraries hold spoken books, whose place is worth keeping.
const LONG_TRACK_MS: u64 = 20 * 60 * 1000;

/// Whether playing goes on where it stopped. A song starts over.
pub(crate) const fn keeps_place(kind: MediaKind, duration_ms: u64) -> bool {
    !matches!(kind, MediaKind::Music) || duration_ms >= LONG_TRACK_MS
}

/// The number in `actor=5`, at the end of a filter or a listing's address.
pub(crate) fn actor_number(filter: &str) -> Option<u64> {
    let query = filter.rsplit('?').next()?;
    query.strip_prefix("actor=")?.parse().ok()
}

impl Tag {
    /// The server's number for a member of a cast, by which it lists what else they are in.
    pub(crate) fn person(&self) -> Option<u64> {
        self.filter.as_deref().and_then(actor_number).or(self.id)
    }
}

#[derive(Clone, Debug, Default, Deserialize)]
#[serde(default)]
struct Rating {
    #[serde(deserialize_with = "lenient::number")]
    value: Option<f64>,
}

#[derive(Clone, Default, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct Media {
    #[serde(deserialize_with = "lenient::text")]
    pub container: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    pub video_resolution: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    pub video_codec: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    pub video_frame_rate: Option<String>,
    #[serde(deserialize_with = "lenient::number")]
    pub bitrate: Option<u64>,
    #[serde(deserialize_with = "lenient::text")]
    pub audio_codec: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    pub audio_channels: Option<String>,
    #[serde(deserialize_with = "lenient::number")]
    pub width: Option<u32>,
    #[serde(deserialize_with = "lenient::number")]
    pub height: Option<u32>,
    #[serde(deserialize_with = "lenient::text")]
    pub channel_identifier: Option<String>,
    #[serde(deserialize_with = "lenient::number")]
    pub begins_at: Option<u64>,
    #[serde(deserialize_with = "lenient::number")]
    pub ends_at: Option<u64>,
    #[serde(deserialize_with = "lenient::flag_if_any")]
    pub on_air: Option<bool>,
    #[serde(rename = "Part", deserialize_with = "lenient::list")]
    pub parts: Vec<Part>,
}

#[derive(Clone, Default, Deserialize)]
#[serde(default)]
pub struct Part {
    #[serde(deserialize_with = "lenient::number")]
    pub id: Option<u64>,
    #[serde(deserialize_with = "lenient::text")]
    pub key: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    pub file: Option<String>,
    #[serde(deserialize_with = "lenient::number")]
    pub size: Option<u64>,
    #[serde(deserialize_with = "lenient::number")]
    pub duration: Option<u64>,
    #[serde(rename = "Stream", deserialize_with = "lenient::list")]
    pub streams: Vec<Stream>,
}

impl Media {
    pub(crate) fn part(&self) -> Option<&str> {
        self.parts.first()?.key.as_deref()
    }

    fn stream(&self, kind: u8) -> Option<&Stream> {
        let streams = || {
            self.parts
                .iter()
                .take(1)
                .flat_map(|part| &part.streams)
                .filter(move |stream| stream.stream_type == kind)
        };
        streams()
            .find(|stream| stream.selected)
            .or_else(|| streams().find(|stream| stream.default))
            .or_else(|| streams().next())
    }

    /// `1080`, from the file's own description or its video stream.
    pub(crate) fn resolution(&self) -> Option<String> {
        self.video_resolution.clone().or_else(|| {
            let height = self.stream(1)?.height.or(self.height)?;
            Some(height.to_string())
        })
    }

    /// `Original (8.0 Mbps, 1080p HD)`.
    pub fn quality_label(&self) -> String {
        let resolution = self.resolution().map(|name| match name.as_str() {
            "4k" | "2160" => "4K".to_owned(),
            "1080" | "720" => format!("{name}p HD"),
            _ if name.bytes().all(|b| b.is_ascii_digit()) => format!("{name}p"),
            _ => name.to_uppercase(),
        });
        let facts: Vec<_> = [self.bitrate.and_then(bitrate), resolution]
            .into_iter()
            .flatten()
            .collect();
        if facts.is_empty() {
            "Original".into()
        } else {
            format!("Original ({})", facts.join(", "))
        }
    }
}

/// `1080p` or `4K`, from `1080` or `4k` as Plex writes them.
fn resolution_name(resolution: &str) -> String {
    if resolution.bytes().all(|b| b.is_ascii_digit()) {
        format!("{resolution}p")
    } else {
        resolution.to_uppercase()
    }
}

#[derive(Clone, Default, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Metadata {
    #[serde(deserialize_with = "lenient::name")]
    pub rating_key: String,
    #[serde(default, rename = "type", deserialize_with = "lenient::text_or_empty")]
    kind: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
    #[serde(default, deserialize_with = "lenient::text")]
    pub guid: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub parent_guid: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub grandparent_guid: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub summary: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub thumb: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub composite: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub art: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub parent_thumb: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub grandparent_thumb: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub grandparent_art: Option<String>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub year: Option<u16>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub content_rating: Option<String>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub duration: Option<u64>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub view_offset: Option<u64>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub view_count: Option<u64>,
    /// In seconds, by the server's clock.
    #[serde(default, deserialize_with = "lenient::number")]
    pub last_viewed_at: Option<u64>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub child_count: Option<u64>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub leaf_count: Option<u64>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub viewed_leaf_count: Option<u64>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub index: Option<u32>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub parent_index: Option<u32>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub parent_title: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub grandparent_title: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub parent_rating_key: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub grandparent_rating_key: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub next_episode_rating_key: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub library_section_title: Option<String>,
    #[serde(
        default,
        rename = "librarySectionID",
        deserialize_with = "lenient::text"
    )]
    pub library_section_id: Option<String>,
    #[serde(default, rename = "playlistItemID", deserialize_with = "lenient::text")]
    pub playlist_item_id: Option<String>,
    #[serde(default, deserialize_with = "lenient::number")]
    audience_rating: Option<f64>,
    #[serde(default, deserialize_with = "lenient::number")]
    rating: Option<f64>,
    #[serde(default, rename = "Rating", deserialize_with = "lenient::list")]
    ratings: Vec<Rating>,
    #[serde(default, rename = "Genre", deserialize_with = "lenient::list")]
    genres: Vec<Tag>,
    #[serde(default, rename = "Director", deserialize_with = "lenient::list")]
    directors: Vec<Tag>,
    #[serde(default, rename = "Role", deserialize_with = "lenient::list")]
    pub roles: Vec<Tag>,
    #[serde(default, rename = "Marker", deserialize_with = "lenient::list")]
    pub markers: Vec<Marker>,
    #[serde(default, rename = "Media", deserialize_with = "lenient::list")]
    pub media: Vec<Media>,
}

/// `2m`, `1h`, `2h 1m`: whole minutes, rounded up, as `parity.contract.json` has it for every app.
pub fn runtime(ms: u64) -> Option<String> {
    (ms > 0).then(|| hours_and_minutes(ms.div_ceil(60_000)))
}

pub(crate) fn hours_and_minutes(minutes: u64) -> String {
    match (minutes / 60, minutes % 60) {
        (0, m) => format!("{m}m"),
        (h, 0) => format!("{h}h"),
        (h, m) => format!("{h}h {m}m"),
    }
}

/// `2 seasons`, or nothing when the server did not count any.
pub fn count(n: Option<u64>, noun: &str) -> Option<String> {
    match n? {
        0 => None,
        1 => Some(format!("1 {noun}")),
        n => Some(format!("{n} {noun}s")),
    }
}

/// Share of `whole` that `part` is, rounded, with nothing for an empty whole.
pub(crate) fn percent(part: u64, whole: u64) -> u8 {
    if whole == 0 {
        return 0;
    }
    u8::try_from((part.min(whole) * 100 + whole / 2) / whole).unwrap_or(100)
}

impl Metadata {
    /// A title known only by name, such as the series a breadcrumb links to.
    pub(crate) fn named(kind: Kind, key: &str, title: &str) -> Self {
        Self {
            rating_key: key.into(),
            kind: kind.name().into(),
            title: title.into(),
            ..Default::default()
        }
    }

    #[must_use]
    pub fn kind(&self) -> Kind {
        Kind::new(&self.kind)
    }

    /// Series name for an episode, otherwise the item's own.
    pub fn heading(&self) -> &str {
        match (self.kind(), &self.grandparent_title) {
            (Kind::Episode, Some(series)) => series,
            _ => &self.title,
        }
    }

    /// One line that also tells an episode or season apart from its show.
    pub fn full_title(&self) -> String {
        let show = match self.kind() {
            Kind::Episode => &self.grandparent_title,
            Kind::Season => &self.parent_title,
            _ => &None,
        };
        match show {
            Some(show) => format!("{show}: {}", self.title),
            None => self.title.clone(),
        }
    }

    /// Lines under a tile's title.
    pub fn captions(&self) -> Vec<String> {
        let kind = self.kind();
        let year = self.year.map(|year| year.to_string());
        match kind {
            Kind::Episode => std::iter::once(self.title.clone())
                .chain(self.episode_code())
                .collect(),
            Kind::Movie | Kind::Show => vec![year.unwrap_or_else(|| kind.label().into())],
            Kind::Collection | Kind::Playlist => {
                let count = self.child_count.or(self.leaf_count).unwrap_or_default();
                vec![crate::view::item_count(
                    usize::try_from(count).unwrap_or(usize::MAX),
                )]
            }
            Kind::Track | Kind::Album => vec![
                self.grandparent_title
                    .clone()
                    .or_else(|| self.parent_title.clone())
                    .unwrap_or_else(|| kind.label().into()),
            ],
            Kind::Season => vec![
                self.parent_title
                    .clone()
                    .or_else(|| count(self.leaf_count, "episode"))
                    .unwrap_or_else(|| kind.label().into()),
            ],
            Kind::Artist
            | Kind::Photo
            | Kind::PhotoAlbum
            | Kind::Clip
            | Kind::Channel
            | Kind::Other => {
                vec![match year {
                    Some(year) => format!("{} · {year}", kind.label()),
                    None => kind.label().into(),
                }]
            }
        }
    }

    /// `S1 · E2`.
    pub fn episode_code(&self) -> Option<String> {
        (self.kind() == Kind::Episode)
            .then_some(self.parent_index.zip(self.index))
            .flatten()
            .map(|(season, episode)| crate::view::episode_code(season, episode))
    }

    /// Who a song is by, and the album it is on.
    pub fn song_line(&self) -> Option<String> {
        let parts = [&self.grandparent_title, &self.parent_title];
        let line: Vec<_> = parts.into_iter().flatten().map(String::as_str).collect();
        (self.kind() == Kind::Track && !line.is_empty()).then(|| line.join(" · "))
    }

    /// Year, runtime and rating, or how much a show or season holds.
    pub fn facts(&self) -> Vec<String> {
        let year = self.year.map(|year| year.to_string());
        let rating = self.content_rating.clone();
        let episodes = count(self.leaf_count, "episode");
        let facts = match self.kind() {
            Kind::Show => [year, count(self.child_count, "season"), episodes, rating],
            Kind::Season => [episodes, None, None, None],
            _ => [year, self.duration.and_then(runtime), rating, None],
        };
        facts.into_iter().flatten().collect()
    }

    /// `Episode 3 • 42min`, under an episode in its season.
    pub fn episode_line(&self) -> String {
        [
            self.index.map(|n| format!("Episode {n}")),
            self.duration.and_then(runtime),
        ]
        .into_iter()
        .flatten()
        .collect::<Vec<_>>()
        .join(" • ")
    }

    pub fn directors(&self) -> Option<String> {
        let names: Vec<_> = self.directors.iter().map(|d| d.tag.as_str()).collect();
        (!names.is_empty()).then(|| names.join(", "))
    }

    /// The first three genres.
    pub fn genres(&self) -> Option<String> {
        const SHOWN: usize = 3;
        let tags: Vec<_> = self.genres.iter().map(|g| g.tag.as_str()).collect();
        match tags.len() {
            0 => None,
            n if n > SHOWN => Some(format!("{}, and more", tags[..SHOWN].join(", "))),
            _ => Some(tags.join(", ")),
        }
    }

    /// `87%`. Plex scores out of ten; a few agents send a percentage already.
    pub fn score(&self) -> Option<String> {
        let score = self
            .ratings
            .first()
            .and_then(|rating| rating.value)
            .or(self.audience_rating)
            .or(self.rating)
            .filter(|score| *score > 0.0)?;
        let percent = if score <= 10.0 { score * 10.0 } else { score };
        Some(format!("{}%", percent.round()))
    }

    /// Resume position, while the item is neither unstarted nor finished. A song has none.
    pub fn resume_ms(&self) -> u64 {
        match (self.view_offset, self.duration) {
            (Some(offset), Some(duration))
                if offset < duration && keeps_place(self.kind().media(), duration) =>
            {
                offset
            }
            _ => 0,
        }
    }

    /// `2min left`.
    pub fn time_left(&self) -> Option<String> {
        let offset = self.resume_ms();
        let left = self.duration?.saturating_sub(offset);
        (offset > 0).then(|| format!("{} left", hours_and_minutes(left.div_ceil(60_000))))
    }

    /// How much of the item has been watched. A show or season counts its episodes.
    pub fn progress(&self) -> u8 {
        match (self.kind(), self.leaf_count) {
            (Kind::Show | Kind::Season, Some(total)) => {
                percent(self.viewed_leaf_count.unwrap_or_default(), total)
            }
            _ => percent(self.resume_ms(), self.duration.unwrap_or_default()),
        }
    }

    pub fn is_watched(&self) -> bool {
        match (self.kind(), self.leaf_count) {
            (Kind::Show | Kind::Season, Some(total)) => {
                total > 0 && self.viewed_leaf_count.unwrap_or_default() >= total
            }
            _ => self.view_count.unwrap_or_default() > 0,
        }
    }

    pub fn episode_progress(&self) -> EpisodeProgress {
        if self.resume_ms() > 0 {
            EpisodeProgress::InProgress
        } else if self.is_watched() {
            EpisodeProgress::Watched
        } else {
            EpisodeProgress::Unwatched
        }
    }

    /// Records a scrobble or unscrobble. Either one drops the resume point.
    pub(crate) fn set_watched(&mut self, watched: bool) {
        self.view_count = Some(u64::from(watched));
        self.view_offset = Some(0);
        if self.leaf_count.is_some() {
            self.viewed_leaf_count = if watched { self.leaf_count } else { Some(0) };
        }
    }

    /// Artwork for this item's tile, and the key it is cached under. Episodes stand behind their
    /// series poster, so a whole season shares one image.
    pub fn poster(&self) -> (&str, Option<&str>) {
        let own = self.thumb.as_deref();
        match (self.kind(), &self.grandparent_rating_key) {
            (Kind::Episode, Some(series)) if self.grandparent_thumb.is_some() => {
                (series, self.grandparent_thumb.as_deref())
            }
            (Kind::Episode, _) => (&self.rating_key, self.grandparent_thumb.as_deref().or(own)),
            (Kind::Season, _) => (&self.rating_key, own.or(self.parent_thumb.as_deref())),
            (Kind::Playlist, _) => (&self.rating_key, self.composite.as_deref().or(own)),
            // The mosaic PMS composes for an empty collection is a broken image.
            (Kind::Collection, _)
                if self.child_count == Some(0)
                    && own.is_some_and(|t| t.contains("/composite/")) =>
            {
                (&self.rating_key, None)
            }
            _ => (&self.rating_key, own),
        }
    }

    pub fn backdrop(&self) -> Option<&str> {
        self.art
            .as_deref()
            .or(self.grandparent_art.as_deref())
            .or(self.thumb.as_deref())
    }

    /// Section of the library this item is in, and the series an episode or season belongs to.
    pub fn series(&self) -> Option<(&str, &str)> {
        let (key, title) = match self.kind() {
            Kind::Episode => (&self.grandparent_rating_key, &self.grandparent_title),
            Kind::Season => (&self.parent_rating_key, &self.parent_title),
            _ => return None,
        };
        Some((key.as_deref()?, title.as_deref()?))
    }

    /// The season an episode is in.
    pub fn season(&self) -> Option<(&str, &str)> {
        let (key, title) = (&self.parent_rating_key, &self.parent_title);
        let is_episode = self.kind() == Kind::Episode;
        is_episode.then_some((key.as_deref()?, title.as_deref()?))
    }

    /// Whether the server sent this as a stream it can play.
    pub fn is_playable(&self) -> bool {
        self.media.first().is_some_and(|m| m.part().is_some())
    }

    /// The Video, Audio and Subtitles shown on an item's page.
    pub fn technical_rows(&self) -> Vec<(&'static str, String)> {
        let Some(media) = self.media.first() else {
            return vec![];
        };
        let codec = media
            .stream(1)
            .and_then(|stream| stream.codec.as_deref())
            .or(media.video_codec.as_deref())
            .map(codec_name);
        let video = match (media.resolution(), codec) {
            (Some(resolution), Some(codec)) => {
                Some(format!("{} ({codec})", resolution_name(&resolution)))
            }
            (Some(resolution), None) => Some(resolution_name(&resolution)),
            (None, codec) => codec,
        };
        let title = |kind| media.stream(kind).map(Stream::title);
        [
            ("Video", video),
            ("Audio", title(2)),
            ("Subtitles", title(3)),
        ]
        .into_iter()
        .filter_map(|(label, value)| Some((label, value?)))
        .collect()
    }

    /// Everything Get Info shows.
    pub fn media_info(&self) -> Vec<MediaVersion> {
        let many = self.media.len() > 1;
        self.media
            .iter()
            .enumerate()
            .map(|(i, media)| MediaVersion {
                label: if many {
                    format!("Version {}", i + 1)
                } else {
                    "Media".into()
                },
                rows: rows([
                    (
                        "Container",
                        media.container.as_deref().map(str::to_uppercase),
                    ),
                    ("Resolution", media.resolution_row()),
                    ("Video codec", media.video_codec.as_deref().map(codec_name)),
                    ("Frame rate", media.video_frame_rate.clone()),
                    ("Bitrate", media.bitrate.and_then(bitrate)),
                    ("Audio codec", media.audio_codec.as_deref().map(codec_name)),
                    ("Audio channels", media.audio_channels.clone()),
                ]),
                files: media.parts.iter().map(MediaFile::new).collect(),
            })
            .collect()
    }

    /// The typed item the player and Watch Together take.
    pub fn playable(self, machine: &str) -> Option<MediaItem> {
        let kind = self.kind();
        let media = self.media.first()?;
        let part_key = media.part()?.to_owned();
        let rating_key = self.rating_key;
        let server_machine_id = machine.to_owned();
        let title = self.title;
        // A song without a cover of its own has that of its album.
        let cover = self.thumb.or(match kind {
            Kind::Track => self.parent_thumb.or(self.grandparent_thumb.clone()),
            _ => None,
        });
        let artwork = ArtworkRef {
            thumb: cover,
            art: self.art,
            ..Default::default()
        };
        let duration_ms = self.duration.unwrap_or_default();
        let view_offset_ms = self.view_offset.unwrap_or_default();
        let container = media.container.as_deref().unwrap_or_default();
        Some(match kind {
            // A home video plays as any other video does.
            Kind::Movie | Kind::Clip => MediaItem::Movie(MovieItem {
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
            }),
            Kind::Episode => MediaItem::Tv(TvEpisode {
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
            }),
            Kind::Track => {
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
                    view_offset_ms,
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
            Kind::Photo => MediaItem::Photo(PhotoItem {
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

/// What a catalog row knows about a title, to show while the server sends the rest.
impl From<&MediaItem> for Metadata {
    fn from(item: &MediaItem) -> Self {
        let base = |kind: Kind, key: &str, title: &str, art: &ArtworkRef| Self {
            rating_key: key.into(),
            kind: kind.name().into(),
            title: title.into(),
            thumb: art.thumb.clone(),
            art: art.art.clone(),
            ..Default::default()
        };
        let filled = |s: &str| (!s.is_empty()).then(|| s.to_owned());
        match item {
            MediaItem::Movie(m) => Self {
                year: m.year,
                summary: m.summary.clone(),
                content_rating: m.content_rating.clone(),
                duration: Some(m.duration_ms),
                view_offset: Some(m.view_offset_ms),
                ..base(Kind::Movie, &m.rating_key, &m.title, &m.artwork)
            },
            MediaItem::Tv(e) => Self {
                duration: Some(e.duration_ms),
                view_offset: Some(e.view_offset_ms),
                index: Some(e.episode_index),
                parent_index: Some(e.season_index),
                grandparent_title: filled(&e.series_title),
                grandparent_rating_key: filled(&e.series_rating_key),
                parent_rating_key: filled(&e.season_rating_key),
                grandparent_thumb: e.artwork.thumb.clone(),
                ..base(Kind::Episode, &e.rating_key, &e.title, &e.artwork)
            },
            MediaItem::Music(t) => Self {
                duration: Some(t.duration_ms),
                view_offset: Some(t.view_offset_ms),
                parent_title: filled(&t.album_title),
                grandparent_title: filled(&t.artist_name),
                parent_rating_key: filled(&t.album_rating_key),
                grandparent_rating_key: filled(&t.artist_rating_key),
                ..base(Kind::Track, &t.rating_key, &t.title, &t.artwork)
            },
            MediaItem::Photo(photo) => {
                base(Kind::Photo, &photo.rating_key, &photo.title, &photo.artwork)
            }
            MediaItem::LiveTv(LiveTvChannel {
                channel_key,
                title,
                artwork,
                ..
            }) => base(Kind::Channel, channel_key, title, artwork),
        }
    }
}

impl From<&crate::catalog::Collection> for Metadata {
    fn from(list: &crate::catalog::Collection) -> Self {
        Self {
            thumb: list.thumb.clone(),
            art: list.art.clone(),
            summary: list.summary.clone(),
            child_count: list.child_count.map(|n| n as u64),
            ..Self::named(Kind::Collection, &list.rating_key, &list.title)
        }
    }
}

impl From<&crate::catalog::Playlist> for Metadata {
    fn from(list: &crate::catalog::Playlist) -> Self {
        Self {
            thumb: list.composite.clone(),
            ..Self::named(Kind::Playlist, &list.rating_key, &list.title)
        }
    }
}

impl From<&crate::catalog::WatchlistItem> for Metadata {
    fn from(item: &crate::catalog::WatchlistItem) -> Self {
        let kind = if item.kind == "show" {
            Kind::Show
        } else {
            Kind::Movie
        };
        Self {
            year: item.year,
            ..Self::named(kind, &item.rating_key, &item.title)
        }
    }
}

impl From<&crate::catalog::Show> for Metadata {
    fn from(show: &crate::catalog::Show) -> Self {
        Self {
            rating_key: show.key.clone(),
            kind: Kind::Show.name().into(),
            title: show.title.clone(),
            thumb: show.thumb.clone(),
            art: show.art.clone(),
            summary: show.summary.clone(),
            year: show.year,
            leaf_count: Some(show.leaf_count).filter(|n| *n > 0),
            viewed_leaf_count: Some(show.viewed_leaf_count),
            library_section_id: Some(show.section_key.clone()),
            ..Default::default()
        }
    }
}

/// One label and value in Get Info.
pub type InfoRow = (&'static str, String);

pub struct MediaVersion {
    pub label: String,
    pub rows: Vec<InfoRow>,
    pub files: Vec<MediaFile>,
}

pub struct MediaFile {
    pub file: Option<String>,
    pub rows: Vec<InfoRow>,
    pub streams: Vec<StreamInfo>,
}

pub struct StreamInfo {
    pub kind: &'static str,
    pub title: String,
    pub rows: Vec<InfoRow>,
}

/// How many tracks of one kind there are, in a few words: a film can have dozens of subtitles.
pub(crate) fn tracks_line(tracks: &[&StreamInfo]) -> String {
    let languages: std::collections::HashSet<_> = tracks
        .iter()
        .flat_map(|track| &track.rows)
        .filter(|(label, _)| *label == "Language")
        .map(|(_, language)| language)
        .collect();
    let (count, one) = match languages.len() {
        0 | 1 => (tracks.len(), "track"),
        many => (many, "language"),
    };
    format!("{count} {one}{}", if count == 1 { "" } else { "s" })
}

fn rows<const N: usize>(entries: [(&'static str, Option<String>); N]) -> Vec<InfoRow> {
    entries
        .into_iter()
        .filter_map(|(label, value)| Some((label, value?)))
        .collect()
}

impl Media {
    /// `1080 (1920×1080)`.
    fn resolution_row(&self) -> Option<String> {
        let video = self.stream(1);
        let width = self.width.or_else(|| video?.width);
        let height = self.height.or_else(|| video?.height);
        let name = self.resolution()?;
        Some(match width.zip(height) {
            Some((w, h)) => format!("{name} ({w}×{h})"),
            None => name,
        })
    }
}

impl MediaFile {
    fn new(part: &Part) -> Self {
        Self {
            file: part.file.clone(),
            rows: rows([
                ("Size", part.size.and_then(file_size)),
                ("Duration", part.duration.and_then(runtime)),
            ]),
            streams: part.streams.iter().filter_map(StreamInfo::new).collect(),
        }
    }
}

impl StreamInfo {
    fn new(stream: &Stream) -> Option<Self> {
        let yes = |on: bool| on.then(|| "Yes".to_owned());
        let codec = stream.codec.as_deref().map(codec_name);
        let rate = stream.bitrate.and_then(bitrate);
        let (kind, rows) = match stream.stream_type {
            1 => (
                "Video",
                rows([
                    ("Codec", codec),
                    (
                        "Resolution",
                        stream
                            .width
                            .zip(stream.height)
                            .map(|(w, h)| format!("{w}×{h}")),
                    ),
                    ("Bit depth", stream.bit_depth.map(|n| format!("{n}-bit"))),
                    (
                        "Frame rate",
                        stream.frame_rate.as_ref().map(|n| format!("{n} fps")),
                    ),
                    ("Profile", stream.profile.clone()),
                    ("Bitrate", rate),
                ]),
            ),
            2 => (
                "Audio",
                rows([
                    ("Codec", codec),
                    (
                        "Channels",
                        stream
                            .audio_channel_layout
                            .clone()
                            .or_else(|| stream.channels.clone()),
                    ),
                    ("Language", stream.language.clone()),
                    ("Bitrate", rate),
                    ("Selected", yes(stream.selected)),
                    ("Default", yes(stream.default)),
                ]),
            ),
            3 => (
                "Subtitle",
                rows([
                    ("Codec", codec),
                    ("Language", stream.language.clone()),
                    ("Forced", yes(stream.is_forced())),
                    ("SDH", yes(stream.is_sdh())),
                    ("Default", yes(stream.default)),
                ]),
            ),
            _ => return None,
        };
        Some(Self {
            kind,
            title: stream.title(),
            rows,
        })
    }
}

fn codec_name(codec: &str) -> String {
    if codec.eq_ignore_ascii_case("h264") {
        "H.264".into()
    } else {
        codec.to_uppercase()
    }
}

/// `8.0 Mbps`, from kilobits per second.
fn bitrate(kbps: u64) -> Option<String> {
    match kbps {
        0 => None,
        1..1000 => Some(format!("{kbps} kbps")),
        _ => Some(format!("{:.1} Mbps", kbps as f64 / 1000.0)),
    }
}

/// `3.9 GB`.
pub(crate) fn file_size(bytes: u64) -> Option<String> {
    const UNITS: [&str; 5] = ["B", "KB", "MB", "GB", "TB"];
    if bytes == 0 {
        return None;
    }
    let mut value = bytes as f64;
    let mut unit = 0;
    while value >= 1024.0 && unit + 1 < UNITS.len() {
        value /= 1024.0;
        unit += 1;
    }
    let digits = usize::from(value < 100.0 && unit > 0);
    Some(format!("{value:.digits$} {}", UNITS[unit]))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::{Value, json};

    fn item(value: Value) -> Metadata {
        serde_json::from_value(value).unwrap_or_default()
    }

    #[test]
    fn a_movies_own_page_carries_credits_and_facts() {
        let movie = item(json!({
            "ratingKey": "101", "type": "movie", "title": "First Light", "year": 2024,
            "duration": 120_000, "viewOffset": 14_000, "contentRating": "PG-13",
            "audienceRating": 8.7, "rating": 7.9,
            "Genre": [{"tag": "Science Fiction"}, {"tag": "Drama"}],
            "Director": [{"tag": "Mara Voss"}],
            "Role": [{"tag": "Ana Reyes", "role": "Captain"}]
        }));
        assert_eq!(movie.facts(), ["2024", "2m", "PG-13"]);
        assert_eq!(movie.directors().as_deref(), Some("Mara Voss"));
        assert_eq!(movie.genres().as_deref(), Some("Science Fiction, Drama"));
        assert_eq!(movie.score().as_deref(), Some("87%"));
        assert_eq!(movie.time_left().as_deref(), Some("2m left"));
        assert_eq!(movie.roles[0].role.as_deref(), Some("Captain"));
        assert_eq!(movie.progress(), 12);
        assert_eq!(movie.captions(), ["2024"]);
    }

    #[test]
    fn a_song_starts_over_and_a_spoken_book_goes_on_where_it_was_left()
    -> Result<(), Box<dyn std::error::Error>> {
        let track = |minutes: u64| {
            item(json!({
                "ratingKey": "403", "type": "track", "title": "One", "viewCount": 1,
                "duration": minutes * 60_000, "viewOffset": 60_000,
                "Media": [{"audioCodec": "mp3", "Part": [{"key": "/library/parts/403/file.mp3"}]}]
            }))
        };
        let song = track(4);
        assert_eq!((song.progress(), song.time_left()), (0, None));
        let book = track(90);
        assert_eq!(book.progress(), 1);
        assert_eq!(book.time_left().as_deref(), Some("1h 29m left"));

        // The player starts from the typed item, which says the same.
        for (listed, start) in [(song, 0), (book, 60_000)] {
            let typed = listed.playable("here").ok_or("it does not play")?;
            assert_eq!(crate::catalog::resume_ms(&typed), start);
            assert_eq!(Metadata::from(&typed).resume_ms(), start);
        }
        Ok(())
    }

    #[test]
    fn shows_count_seasons_and_episodes() {
        let show = item(json!({
            "ratingKey": "201", "type": "show", "title": "Orbital", "childCount": 2,
            "leafCount": 5, "viewedLeafCount": 2, "contentRating": "PG-13",
            "Rating": [{"value": 91}], "audienceRating": 8.7,
            "Genre": [{"tag": "A"}, {"tag": "B"}, {"tag": "C"}, {"tag": "D"}]
        }));
        assert_eq!(show.facts(), ["2 seasons", "5 episodes", "PG-13"]);
        assert_eq!(show.genres().as_deref(), Some("A, B, C, and more"));
        assert_eq!(show.score().as_deref(), Some("91%"));
        assert_eq!((show.progress(), show.is_watched()), (40, false));
        assert_eq!(show.captions(), ["TV Show"]);
        assert_eq!(count(Some(1), "season").as_deref(), Some("1 season"));
        assert_eq!(count(Some(0), "season"), None);
    }

    #[test]
    fn episodes_lead_with_their_series() {
        let episode = item(json!({
            "ratingKey": "203", "type": "episode", "title": "Orbit 1", "duration": 3_900_000,
            "grandparentTitle": "Orbital", "grandparentRatingKey": "201", "parentIndex": 1,
            "index": 1, "thumb": "/still", "grandparentThumb": "/poster", "viewCount": 1
        }));
        assert_eq!(episode.heading(), "Orbital");
        assert_eq!(episode.captions(), ["Orbit 1", "S1 · E1"]);
        assert_eq!(episode.episode_line(), "Episode 1 • 1h 5m");
        assert_eq!(episode.poster(), ("201", Some("/poster")));
        assert_eq!(episode.series(), Some(("201", "Orbital")));
        assert_eq!(episode.episode_progress(), EpisodeProgress::Watched);
    }

    #[test]
    fn numbers_sent_as_text_and_odd_fields_do_not_hide_an_item() {
        let movie = item(json!({
            "ratingKey": "1", "type": "movie", "title": "X", "year": "1999",
            "rating": "bad", "duration": null, "Media": [{"videoResolution": 1080}]
        }));
        assert_eq!(movie.year, Some(1999));
        assert_eq!(movie.score(), None);
        assert_eq!(movie.time_left(), None);
        assert_eq!(movie.technical_rows(), [("Video", "1080p".to_owned())]);
    }

    fn file() -> Metadata {
        item(
            json!({"ratingKey": "101", "type": "movie", "title": "First Light", "Media": [{
                "container": "mkv", "videoResolution": "1080", "width": 1920, "height": 1080,
                "videoCodec": "h264", "videoFrameRate": "24p", "bitrate": 8000, "audioCodec": "ac3",
                "audioChannels": 6,
                "Part": [{"id": 1, "key": "/part", "file": "/media/101.mkv", "size": 4_187_593_113_u64,
                    "duration": 120_000, "Stream": [
                    {"id": 1, "streamType": 1, "codec": "h264", "width": 1920, "height": 1080,
                     "bitDepth": 8, "frameRate": 23.976, "displayTitle": "1080p (H.264)"},
                    {"id": 2, "streamType": 2, "codec": "aac", "channels": 2, "language": "Japanese",
                     "displayTitle": "Japanese (AAC Stereo)"},
                    {"id": 3, "streamType": 2, "codec": "ac3", "channels": 6, "language": "English",
                     "selected": true, "displayTitle": "English (AC3 5.1)"},
                    {"id": 4, "streamType": 3, "codec": "srt", "forced": 1, "displayTitle": "English"}
                ]}]
            }]}),
        )
    }

    #[test]
    fn the_strip_shows_the_tracks_that_would_play() {
        let rows = file().technical_rows();
        let expected = [
            ("Video", "1080p (H.264)"),
            ("Audio", "English (AC3 5.1)"),
            ("Subtitles", "English"),
        ];
        assert_eq!(rows, expected.map(|(k, v)| (k, v.to_owned())));
        assert_eq!(
            file().media[0].quality_label(),
            "Original (8.0 Mbps, 1080p HD)"
        );
        assert_eq!(Media::default().quality_label(), "Original");
    }

    #[test]
    fn get_info_lists_the_file_and_every_stream() {
        let info = file().media_info();
        let find = |rows: &[InfoRow], label| {
            rows.iter()
                .find(|(name, _)| *name == label)
                .map(|(_, value)| value.clone())
                .unwrap_or_default()
        };
        assert_eq!(info[0].label, "Media");
        assert_eq!(find(&info[0].rows, "Container"), "MKV");
        assert_eq!(find(&info[0].rows, "Resolution"), "1080 (1920×1080)");
        assert_eq!(find(&info[0].rows, "Bitrate"), "8.0 Mbps");
        assert_eq!(find(&info[0].rows, "Audio channels"), "6");
        let part = &info[0].files[0];
        assert_eq!(part.file.as_deref(), Some("/media/101.mkv"));
        assert_eq!(find(&part.rows, "Size"), "3.9 GB");
        let kinds: Vec<_> = part.streams.iter().map(|s| s.kind).collect();
        assert_eq!(kinds, ["Video", "Audio", "Audio", "Subtitle"]);
        assert_eq!(find(&part.streams[0].rows, "Frame rate"), "23.976 fps");
        assert_eq!(find(&part.streams[0].rows, "Bit depth"), "8-bit");
        assert_eq!(find(&part.streams[2].rows, "Selected"), "Yes");
        assert_eq!(find(&part.streams[3].rows, "Forced"), "Yes");
        assert_eq!(file_size(500).as_deref(), Some("500 B"));
        assert_eq!(bitrate(640).as_deref(), Some("640 kbps"));
    }

    #[test]
    fn runtimes_and_time_left_read_as_in_every_app() -> Result<(), Box<dyn std::error::Error>> {
        let contract: Value = serde_json::from_str(include_str!(
            "../../../spec/conformance/parity.contract.json"
        ))?;
        let cases = |name: &str| contract["formatting"][name].as_array().cloned();
        let ms = |case: &Value, name: &str| case[name].as_u64();
        for case in cases("duration").ok_or("no duration cases")? {
            let duration = ms(&case, "durationMs").ok_or("no duration")?;
            assert_eq!(runtime(duration).as_deref(), case["expected"].as_str());
        }
        for case in cases("remainingTime").ok_or("no remaining time cases")? {
            // The contract also writes what is left of a title nobody started. This app shows none.
            if ms(&case, "viewOffsetMs") == Some(0) {
                continue;
            }
            let title = item(json!({
                "ratingKey": "1", "type": "movie", "title": "X",
                "duration": case["durationMs"], "viewOffset": case["viewOffsetMs"]
            }));
            assert_eq!(title.time_left().as_deref(), case["expected"].as_str());
        }
        assert_eq!(runtime(0), None);
        Ok(())
    }
}
