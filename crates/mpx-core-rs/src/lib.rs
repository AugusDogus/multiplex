#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Pure deterministic Multiplex v2 client state machine.
//!
//! Performs zero OS I/O and accepts all timestamps explicitly so the exact
//! same crate compiles and behaves identically on native targets and
//! `wasm32-unknown-unknown`.

pub mod discovery;
pub mod lobby;
pub mod rotation;
pub mod social;
pub mod syncplay;

pub use discovery::{DiscoveryError, RankedConnection, rank_connections, verify_endpoint};
pub use lobby::{LobbyError, LobbyMachine};
pub use rotation::{
    AtomicRoomSwap, LeaderCandidate, LeaderClaim, RotationError, RotationMachine, RotationPhase,
    elect_leader_order, evaluate_leader_claim, failover_delay_ms,
};
pub use social::SocialLog;
pub use syncplay::{
    Authority, RejectReason, SyncplayAction, SyncplayEvent, SyncplayMachine, SyncplayOutcome,
};
