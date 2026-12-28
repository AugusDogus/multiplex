use mpx_protocol::{DriftConfig, SyncplayState};
use serde::{Deserialize, Serialize};

/// Whether the current revision has been acknowledged by the server.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum Authority {
    Confirmed,
    Claimed,
}

/// Reason a remote SyncPlay event was rejected without mutating playback.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum RejectReason {
    StaleCommand,
    SelfEcho,
}

/// Deterministic input events fed into [`SyncplayMachine`].
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum SyncplayEvent {
    RemoteState {
        now_ms: u64,
        from_device_id: String,
        command_id: u64,
        paused: bool,
        position_ms: u64,
        local_position_ms: Option<u64>,
    },
    LocalSeek {
        now_ms: u64,
        position_ms: u64,
    },
    LocalPause {
        now_ms: u64,
        position_ms: u64,
    },
    LocalPlay {
        now_ms: u64,
        position_ms: u64,
    },
}

/// Corrective or outbound action emitted by [`SyncplayMachine::apply`].
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(tag = "action", rename_all = "snake_case")]
pub enum SyncplayAction {
    None,
    SoftNudge {
        playback_rate: f64,
        drift_ms: i64,
    },
    HardSeek {
        target_position_ms: u64,
        paused: bool,
    },
    Broadcast {
        command_id: u64,
        paused: bool,
        position_ms: u64,
    },
}

impl SyncplayAction {
    /// Canonical action tag matching `spec/conformance/syncplay.vectors.json`.
    #[must_use]
    pub const fn tag(&self) -> &'static str {
        match self {
            Self::None => "none",
            Self::SoftNudge { .. } => "soft_nudge",
            Self::HardSeek { .. } => "hard_seek",
            Self::Broadcast { .. } => "broadcast",
        }
    }
}

/// Output produced by [`SyncplayMachine::apply`].
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SyncplayOutcome {
    pub accepted: bool,
    pub reject_reason: Option<RejectReason>,
    pub command_id: u64,
    pub paused: bool,
    pub position_ms: u64,
    pub playback_rate: f64,
    pub action: SyncplayAction,
}

/// Deterministic SyncPlay command arbiter and drift reconciler.
#[derive(Debug, Clone, PartialEq)]
pub struct SyncplayMachine {
    local_device_id: String,
    authority: Authority,
    command_id: u64,
    paused: bool,
    position_ms: u64,
    last_update_ms: u64,
    playback_rate: f64,
    last_sender_device_id: Option<String>,
    drift: DriftConfig,
}

impl SyncplayMachine {
    #[must_use]
    pub fn new(
        local_device_id: impl Into<String>,
        command_id: u64,
        paused: bool,
        position_ms: u64,
        last_update_ms: u64,
        drift: DriftConfig,
    ) -> Self {
        Self {
            local_device_id: local_device_id.into(),
            authority: Authority::Confirmed,
            command_id,
            paused,
            position_ms,
            last_update_ms,
            playback_rate: 1.0,
            last_sender_device_id: None,
            drift,
        }
    }

    #[must_use]
    pub fn with_authority(mut self, authority: Authority) -> Self {
        self.authority = authority;
        self
    }

    #[must_use]
    pub fn with_playback_rate(mut self, playback_rate: f64) -> Self {
        self.playback_rate = playback_rate;
        self
    }

    #[must_use]
    pub fn authority(&self) -> Authority {
        self.authority
    }

    /// Goes by the name the server gave this connection. It is not the one asked for when another
    /// device of the same person, or our own lost connection, still has that.
    pub fn joined_as(&mut self, name: impl Into<String>) {
        self.local_device_id = name.into();
    }

    /// How long a claim waits for its receipt before a tick wins. The real server answers within its
    /// round trip; one that never will has dropped the claim, and the room is where the ticks say.
    pub const CLAIM_WAIT_MS: u64 = 2_000;

    /// The claim goes out once more: from where the timeline is by now, and waiting anew.
    pub fn send_again(&mut self, now_ms: u64) {
        self.position_ms = self.projected_position_ms(now_ms);
        self.last_update_ms = now_ms;
    }

    /// Gives up a claim that has waited [`Self::CLAIM_WAIT_MS`], so that it does not keep us apart.
    /// The room is at `command_id`; without one the counter stays used, so a late receipt never
    /// passes for the next claim's.
    pub fn give_up_unanswered_claim(&mut self, now_ms: u64, command_id: Option<u64>) {
        let room = command_id.unwrap_or(self.command_id);
        let waited = now_ms.saturating_sub(self.last_update_ms);
        if self.authority == Authority::Claimed
            && room <= self.command_id
            && waited >= Self::CLAIM_WAIT_MS
        {
            self.command_id = room;
            self.authority = Authority::Confirmed;
        }
    }

    #[must_use]
    pub fn local_device_id(&self) -> &str {
        &self.local_device_id
    }

    #[must_use]
    pub fn snapshot(&self) -> SyncplayState {
        SyncplayState {
            command_id: self.command_id,
            paused: self.paused,
            position_ms: self.position_ms,
            playback_rate: self.playback_rate,
            last_update_ms: self.last_update_ms,
            last_sender_device_id: self.last_sender_device_id.clone(),
        }
    }

    /// Projects the shared room timeline at 1x, independent of local rate nudges.
    #[must_use]
    pub fn projected_position_ms(&self, now_ms: u64) -> u64 {
        if self.paused {
            self.position_ms
        } else {
            let elapsed = now_ms.saturating_sub(self.last_update_ms);
            self.position_ms.saturating_add(elapsed)
        }
    }

    /// Applies one SyncPlay event and returns the resulting action and state.
    pub fn apply(&mut self, event: SyncplayEvent) -> SyncplayOutcome {
        match event {
            SyncplayEvent::RemoteState {
                now_ms,
                from_device_id,
                command_id,
                paused,
                position_ms,
                local_position_ms,
            } => self.apply_remote(
                now_ms,
                &from_device_id,
                command_id,
                paused,
                position_ms,
                local_position_ms,
            ),
            SyncplayEvent::LocalSeek {
                now_ms,
                position_ms,
            } => self.apply_local(now_ms, self.paused, position_ms),
            SyncplayEvent::LocalPause {
                now_ms,
                position_ms,
            } => self.apply_local(now_ms, true, position_ms),
            SyncplayEvent::LocalPlay {
                now_ms,
                position_ms,
            } => self.apply_local(now_ms, false, position_ms),
        }
    }

    fn apply_remote(
        &mut self,
        now_ms: u64,
        from_device_id: &str,
        command_id: u64,
        paused: bool,
        position_ms: u64,
        local_position_ms: Option<u64>,
    ) -> SyncplayOutcome {
        if command_id < self.command_id {
            return self.rejected(RejectReason::StaleCommand);
        }
        let confirming = command_id == self.command_id && self.authority == Authority::Claimed;
        self.authority = Authority::Confirmed;
        if confirming && from_device_id == self.local_device_id {
            return self.rejected(RejectReason::SelfEcho);
        }

        let projected = local_position_ms.unwrap_or_else(|| self.projected_position_ms(now_ms));
        let raw_drift = i128::from(position_ms) - i128::from(projected);
        let drift_ms = raw_drift.clamp(i128::from(i64::MIN), i128::from(i64::MAX)) as i64;
        let abs_drift = drift_ms.unsigned_abs();

        let (action, next_rate) = if self.paused != paused
            || (paused && abs_drift > 0)
            || abs_drift > self.drift.hard_seek_threshold_ms
        {
            (
                SyncplayAction::HardSeek {
                    target_position_ms: position_ms,
                    paused,
                },
                1.0,
            )
        } else if abs_drift > self.drift.soft_threshold_ms {
            let rate = self.compute_nudge_rate(drift_ms, abs_drift);
            (
                SyncplayAction::SoftNudge {
                    playback_rate: rate,
                    drift_ms,
                },
                rate,
            )
        } else {
            (SyncplayAction::None, 1.0)
        };

        self.command_id = command_id;
        self.paused = paused;
        self.position_ms = position_ms;
        self.last_update_ms = now_ms;
        self.playback_rate = next_rate;
        self.last_sender_device_id = Some(from_device_id.to_owned());

        SyncplayOutcome {
            accepted: true,
            reject_reason: None,
            command_id: self.command_id,
            paused: self.paused,
            position_ms: self.position_ms,
            playback_rate: self.playback_rate,
            action,
        }
    }

    /// The position to answer a server tick with. The server adds network delay to whatever it is
    /// told, so echoing its own number back would run the room a little fast forever: a player
    /// following the room answers with where it really is. One still loading or far off echoes
    /// instead, so it catches up without dragging everyone else to it.
    #[must_use]
    pub fn reported_position_ms(
        &self,
        room_ms: u64,
        paused: bool,
        measured_ms: Option<u64>,
    ) -> u64 {
        measured_ms
            .filter(|at| !paused && at.abs_diff(room_ms) <= self.drift.hard_seek_threshold_ms)
            .unwrap_or(room_ms)
    }

    fn apply_local(&mut self, now_ms: u64, paused: bool, position_ms: u64) -> SyncplayOutcome {
        self.command_id = self.command_id.saturating_add(1);
        self.authority = Authority::Claimed;
        self.paused = paused;
        self.position_ms = position_ms;
        self.last_update_ms = now_ms;
        self.playback_rate = 1.0;
        self.last_sender_device_id = Some(self.local_device_id.clone());

        SyncplayOutcome {
            accepted: true,
            reject_reason: None,
            command_id: self.command_id,
            paused: self.paused,
            position_ms: self.position_ms,
            playback_rate: self.playback_rate,
            action: SyncplayAction::Broadcast {
                command_id: self.command_id,
                paused: self.paused,
                position_ms: self.position_ms,
            },
        }
    }

    fn rejected(&self, reason: RejectReason) -> SyncplayOutcome {
        SyncplayOutcome {
            accepted: false,
            reject_reason: Some(reason),
            command_id: self.command_id,
            paused: self.paused,
            position_ms: self.position_ms,
            playback_rate: self.playback_rate,
            action: SyncplayAction::None,
        }
    }

    fn compute_nudge_rate(&self, drift_ms: i64, abs_drift: u64) -> f64 {
        let span = (self.drift.hard_seek_threshold_ms.max(1)) as f64;
        let ratio = (abs_drift as f64 / span).clamp(0.0, 1.0);
        let candidate = if drift_ms >= 0 {
            1.0 + (self.drift.max_rate - 1.0) * ratio
        } else {
            1.0 - (1.0 - self.drift.min_rate) * ratio
        };
        candidate.clamp(self.drift.min_rate, self.drift.max_rate)
    }
}
