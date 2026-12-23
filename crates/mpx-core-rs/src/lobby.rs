use std::collections::BTreeSet;

use mpx_protocol::{LobbyStartPolicy, Participant};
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

/// What the lobby says about one invited person.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SeatStatus {
    /// Asked, but not connected to the room.
    Invited,
    InLobby,
    Watching,
}

impl SeatStatus {
    /// The viewer is in the lobby they are looking at, even before the room echoes their seat.
    #[must_use]
    pub fn new(seat: &Participant, is_local: bool, playing: bool) -> Self {
        match (seat.is_present || is_local, playing) {
            (false, _) => Self::Invited,
            (true, false) => Self::InLobby,
            (true, true) => Self::Watching,
        }
    }

    #[must_use]
    pub const fn label(self) -> &'static str {
        match self {
            Self::Invited => "Invited",
            Self::InLobby => "In lobby",
            Self::Watching => "Watching",
        }
    }
}

/// What a lobby is waiting for, in the order it is reported.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LobbyWait {
    /// Nobody else has been asked yet.
    Friends,
    Arrivals,
    /// Everyone is here and at least one player is still buffering.
    Buffering,
    /// The host can press Start.
    Start,
    /// Only the host can press Start.
    Host,
}

impl LobbyWait {
    #[must_use]
    pub fn new(seats: &[Participant], local_user_id: u64) -> Self {
        let here = |p: &Participant| p.is_present || p.plex_user_id == local_user_id;
        if seats.len() <= 1 {
            Self::Friends
        } else if !seats.iter().all(here) {
            Self::Arrivals
        } else if !seats.iter().all(|p| p.is_ready) {
            Self::Buffering
        } else if seats
            .iter()
            .any(|p| p.is_host && p.plex_user_id == local_user_id)
        {
            Self::Start
        } else {
            Self::Host
        }
    }

    #[must_use]
    pub const fn hint(self) -> &'static str {
        match self {
            Self::Friends => "Invite a friend to start watching together.",
            Self::Arrivals => "Waiting for everyone to join",
            Self::Buffering => "Everyone is here. Getting the stream ready",
            Self::Start => "Press Start when you're ready to watch.",
            Self::Host => "Waiting for the host to start",
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn seat(id: u64, present: bool, ready: bool) -> Participant {
        Participant {
            plex_user_id: id,
            display_name: format!("Viewer {id}"),
            device_id: String::new(),
            is_host: id == 1,
            is_present: present,
            is_ready: ready,
            capabilities: Default::default(),
            reported_position_ms: 0,
            paused: true,
        }
    }

    #[test]
    fn everyone_invited_has_a_status() {
        let status = |seat: &Participant, playing| SeatStatus::new(seat, false, playing).label();
        assert_eq!(status(&seat(2, false, false), false), "Invited");
        assert_eq!(status(&seat(2, true, false), false), "In lobby");
        assert_eq!(status(&seat(2, true, true), false), "In lobby");
        assert_eq!(status(&seat(2, true, true), true), "Watching");
        // An invited person who never joined is not watching.
        assert_eq!(status(&seat(2, false, false), true), "Invited");
        let local = SeatStatus::new(&seat(1, false, false), true, false);
        assert_eq!(local, SeatStatus::InLobby);
    }

    #[test]
    fn the_lobby_names_the_one_thing_it_waits_for() {
        let wait = |seats: &[Participant], local| LobbyWait::new(seats, local);
        assert_eq!(wait(&[seat(1, true, true)], 1), LobbyWait::Friends);
        let absent = [seat(1, true, true), seat(2, false, false)];
        assert_eq!(wait(&absent, 1), LobbyWait::Arrivals);
        let buffering = [seat(1, true, true), seat(2, true, false)];
        assert_eq!(wait(&buffering, 1), LobbyWait::Buffering);
        let ready = [seat(1, true, true), seat(2, true, true)];
        assert_eq!(wait(&ready, 1), LobbyWait::Start);
        assert_eq!(wait(&ready, 2), LobbyWait::Host);
    }
}
