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

/// What the lobby waits for, in the words every client uses: who Start still waits for, else who
/// has not come yet.
#[must_use]
pub fn lobby_hint(seats: &[Participant], local_user_id: u64) -> String {
    let is_local = |p: &Participant| p.plex_user_id == local_user_id;
    if !seats.iter().any(|p| p.is_host && is_local(p)) {
        return "Waiting for the host to start".into();
    }
    if seats.len() <= 1 {
        return "Invite a friend to start watching together.".into();
    }
    let here = |p: &&Participant| p.is_present || is_local(p);
    let named = |people: &[&Participant]| {
        let names: Vec<_> = people
            .iter()
            .map(|p| if is_local(p) { "you" } else { &*p.display_name })
            .collect();
        names.join(" and ")
    };
    let buffering: Vec<_> = seats.iter().filter(here).filter(|p| !p.is_ready).collect();
    match buffering.len() {
        0 => {}
        n if n > 2 => return format!("Waiting for {n} viewers to buffer"),
        _ => return format!("Waiting for {} to buffer", named(&buffering)),
    }
    let missing: Vec<_> = seats.iter().filter(|p| !here(p)).collect();
    let who = match missing.len() {
        0 => return "Everyone you invited is ready. Start when you like.".into(),
        1 => format!("{} has", named(&missing)),
        2 => format!("{} have", named(&missing)),
        n => format!("{n} friends have"),
    };
    format!("{who} not joined yet. You can start without them.")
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
    fn the_lobby_says_who_is_missing_and_when_everyone_is_ready() {
        let hint = |others: &[(bool, bool)], local| {
            let others = others.iter().zip(2..);
            let others = others.map(|((present, ready), id)| seat(id, *present, *ready));
            let seats: Vec<_> = std::iter::once(seat(1, true, true)).chain(others).collect();
            lobby_hint(&seats, local)
        };
        let (gone, loads, ready) = ((false, false), (true, false), (true, true));
        assert_eq!(hint(&[], 1), "Invite a friend to start watching together.");
        assert_eq!(
            hint(&[gone, ready], 1),
            "Viewer 2 has not joined yet. You can start without them."
        );
        assert!(hint(&[gone, gone], 1).starts_with("Viewer 2 and Viewer 3 have not joined"));
        assert!(hint(&[gone, gone, gone], 1).starts_with("3 friends have not joined"));
        assert_eq!(hint(&[loads, gone], 1), "Waiting for Viewer 2 to buffer");
        assert_eq!(
            hint(&[ready, ready], 1),
            "Everyone you invited is ready. Start when you like."
        );
        assert_eq!(hint(&[ready], 2), "Waiting for the host to start");
    }
}
