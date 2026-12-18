#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Canonical Multiplex v2 protocol models covering Plex auth, discovery,
//! 5-kind media catalog, playback intent, Watch Together, and telemetry.

pub mod auth;
pub mod discovery;
pub mod error;
pub mod media;
pub mod perf;
pub mod playback;
pub mod watch_together;

pub use auth::{ClientIdentity, PlexAccount, PlexPin, PlexPinStatus};
pub use discovery::{
    ConnectionProtocol, ConnectionSchemePolicy, PlexServerResource, ServerConnection,
    VerifiedEndpoint,
};
pub use error::ProtocolError;
pub use media::{
    ArtworkRef, AudioQueue, AudioRepeatMode, CatalogSection, EpgAiring, LibraryShelf,
    LiveTvChannel, MediaItem, MediaKind, MediaStream, MediaStreamKind, MovieItem, MusicAlbum,
    MusicArtist, MusicTrack, PhotoAlbum, PhotoItem, TunerStream, TvEpisode, TvSeason, TvSeries,
};
pub use perf::MpxPerfFrame;
pub use playback::{
    AudioCodec, ClientPlaybackProfile, ContainerFormat, HdrProfile, PlaybackDecision,
    PlaybackIntent, SubtitleFormat, TierProfile, VideoCodec,
};
pub use watch_together::{
    ChatMessage, ClientCapabilities, DriftConfig, LobbyStartPolicy, Participant, ReactionEvent,
    RotationConfig, SyncplayCommand, SyncplayState, WatchTogetherRoom,
};
