#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Canonical Multiplex v2 protocol models covering discovery, the 5-kind media catalog
//! and Watch Together.

pub mod discovery;
pub mod lenient;
pub mod media;
pub mod playback;
pub mod watch_together;

pub use discovery::{
    ConnectionProtocol, ConnectionSchemePolicy, PlexServerResource, ServerConnection,
    VerifiedEndpoint,
};
pub use media::{
    ArtworkRef, EpgAiring, LibraryShelf, LiveTvChannel, MediaItem, MediaKind, MovieItem,
    MusicTrack, PhotoItem, TvEpisode,
};
pub use playback::{AudioCodec, TierProfile};
pub use watch_together::{
    ClientCapabilities, DriftConfig, LobbyStartPolicy, Participant, RotationConfig, SyncplayState,
};
