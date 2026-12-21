use std::collections::BTreeSet;

use mpx_protocol::LobbyStartPolicy;
use thiserror::Error;

/// Errors returned by [`LobbyMachine`] state transitions.
#[derive(Debug, Error, Clone, PartialEq, Eq)]
pub enum LobbyError {
    #[error("user {user_id} is not the room host ({host_user_id})")]
    NotHost { user_id: u64, host_user_id: u64 },
}

/// Deterministic Watch Together lobby presence machine.
///
/// `everyone_present` is intentionally sticky once all invited users have
/// joined so observer-to-driver handoffs or brief reconnects never pull an
/// already-ready lobby backward.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LobbyMachine {
    start_policy: LobbyStartPolicy,
    host_user_id: u64,
    invited_user_ids: BTreeSet<u64>,
    present_user_ids: BTreeSet<u64>,
    everyone_present_sticky: bool,
    everyone_present_since_ms: Option<u64>,
    host_started: bool,
}

impl LobbyMachine {
    #[must_use]
    pub fn new(
        start_policy: LobbyStartPolicy,
        host_user_id: u64,
        invited_user_ids: impl IntoIterator<Item = u64>,
    ) -> Self {
        let invited: BTreeSet<u64> = invited_user_ids.into_iter().collect();
        Self {
            start_policy,
            host_user_id,
            invited_user_ids: invited,
            present_user_ids: BTreeSet::new(),
            everyone_present_sticky: false,
            everyone_present_since_ms: None,
            host_started: false,
        }
    }

    /// A new invitation changes the quorum. Reconnecting an existing seat does not.
    pub fn invite(&mut self, user_id: u64) {
        if self.invited_user_ids.insert(user_id) && !self.present_user_ids.contains(&user_id) {
            self.everyone_present_sticky = false;
            self.everyone_present_since_ms = None;
        }
    }

    /// Updates a participant's live presence and latches `everyone_present` once satisfied.
    pub fn set_presence(&mut self, user_id: u64, present: bool, now_ms: u64) {
        if present {
            self.present_user_ids.insert(user_id);
        } else {
            self.present_user_ids.remove(&user_id);
        }

        if !self.invited_user_ids.is_empty()
            && self
                .invited_user_ids
                .iter()
                .all(|invited| self.present_user_ids.contains(invited))
        {
            self.everyone_present_sticky = true;
            if self.everyone_present_since_ms.is_none() {
                self.everyone_present_since_ms = Some(now_ms);
            }
        }
    }

    /// Records explicit host start confirmation for [`LobbyStartPolicy::HostControlled`].
    pub fn host_start(&mut self, acting_user_id: u64) -> Result<(), LobbyError> {
        if acting_user_id != self.host_user_id {
            return Err(LobbyError::NotHost {
                user_id: acting_user_id,
                host_user_id: self.host_user_id,
            });
        }
        self.host_started = true;
        Ok(())
    }

    #[must_use]
    pub const fn start_policy(&self) -> LobbyStartPolicy {
        self.start_policy
    }

    /// Sticky presence latch that remains `true` across handoffs once all invited joined.
    #[must_use]
    pub const fn everyone_present(&self) -> bool {
        self.everyone_present_sticky
    }

    /// Returns `true` when the lobby satisfies its configured start policy.
    #[must_use]
    pub const fn can_start_playback(&self) -> bool {
        match self.start_policy {
            LobbyStartPolicy::AllInvitedPresent => self.everyone_present_sticky,
            LobbyStartPolicy::HostControlled => self.host_started,
        }
    }

    /// Returns `true` once the post-join grace window has elapsed after everyone arrived.
    #[must_use]
    pub fn grace_elapsed(&self, now_ms: u64, grace_ms: u64) -> bool {
        self.everyone_present_since_ms
            .is_some_and(|since| now_ms.saturating_sub(since) >= grace_ms)
    }
}
