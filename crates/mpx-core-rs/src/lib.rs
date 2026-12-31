#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Pure deterministic Multiplex v2 client state machine.
//!
//! Performs zero OS I/O and accepts all timestamps explicitly so the exact
//! same crate compiles and behaves identically on native targets and
//! `wasm32-unknown-unknown`.

pub mod discovery;
pub mod guide;
pub mod library;
pub mod lobby;
pub mod rotation;
pub mod seat_name;
pub mod standstill;
pub mod succession;
pub mod syncplay;
pub mod up_next;

pub use discovery::{DiscoveryError, RankedConnection, rank_connections, verify_endpoint};
pub use guide::{GuideSpan, GuideWindow};
pub use library::{Direction, LibraryFilter, LibraryMeta, LibraryQuery, LibrarySort, LibraryType};
pub use lobby::{LobbyError, LobbyMachine, SeatStatus, lobby_hint};
pub use rotation::{
    AtomicRoomSwap, LeaderCandidate, LeaderClaim, RotationError, RotationMachine, RotationPhase,
    elect_leader_order, evaluate_leader_claim, failover_delay_ms,
};
pub use seat_name::SeatName;
pub use standstill::Standstill;
pub use succession::RoomListing;
pub use syncplay::{
    Authority, RejectReason, SyncplayAction, SyncplayEvent, SyncplayMachine, SyncplayOutcome,
};
pub use up_next::{EpisodeProgress, episode_to_play};
