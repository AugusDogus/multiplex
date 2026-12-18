use mpx_protocol::{Participant, RotationConfig};
use serde::{Deserialize, Serialize};
use thiserror::Error;

/// Minimal participant projection used for deterministic leader election.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LeaderCandidate {
    pub plex_user_id: u64,
    pub device_id: String,
    pub can_create_room: bool,
    pub is_present: bool,
}

impl From<&Participant> for LeaderCandidate {
    fn from(participant: &Participant) -> Self {
        Self {
            plex_user_id: participant.plex_user_id,
            device_id: participant.device_id.clone(),
            can_create_room: participant.capabilities.can_create_room,
            is_present: participant.is_present,
        }
    }
}

/// Rank-staggered authorization for a client to create the next episode room.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LeaderClaim {
    pub device_id: String,
    pub rank: usize,
    pub delay_ms: u64,
}

/// Deterministic capability-first leader ordering across present participants:
/// 1. `can_create_room` (`true` before `false`)
/// 2. `plex_user_id` ascending
/// 3. `device_id` lexicographically ascending
#[must_use]
pub fn elect_leader_order(candidates: &[LeaderCandidate]) -> Vec<LeaderCandidate> {
    let mut present: Vec<LeaderCandidate> = candidates
        .iter()
        .filter(|candidate| candidate.is_present)
        .cloned()
        .collect();

    present.sort_by(|a, b| {
        b.can_create_room
            .cmp(&a.can_create_room)
            .then_with(|| a.plex_user_id.cmp(&b.plex_user_id))
            .then_with(|| a.device_id.cmp(&b.device_id))
    });

    present
}

/// Computes the rank-staggered failover delay (`0ms`, `8000ms`, `16000ms`, ...).
#[must_use]
pub const fn failover_delay_ms(rank: usize, config: &RotationConfig) -> u64 {
    (rank as u64).saturating_mul(config.create_stagger_ms)
}

/// Evaluates whether `local_device_id` is authorized to create the next room
/// after `elapsed_since_trigger_ms`.
#[must_use]
pub fn evaluate_leader_claim(
    local_device_id: &str,
    candidates: &[LeaderCandidate],
    elapsed_since_trigger_ms: u64,
    config: &RotationConfig,
) -> Option<LeaderClaim> {
    let order = elect_leader_order(candidates);
    let (rank, candidate) = order
        .iter()
        .enumerate()
        .find(|(_, item)| item.device_id == local_device_id)?;

    if !candidate.can_create_room {
        return None;
    }

    let delay_ms = failover_delay_ms(rank, config);
    if elapsed_since_trigger_ms < delay_ms {
        return None;
    }

    Some(LeaderClaim {
        device_id: candidate.device_id.clone(),
        rank,
        delay_ms,
    })
}

/// Errors produced during episode rotation state transitions.
#[derive(Debug, Error, Clone, PartialEq, Eq)]
pub enum RotationError {
    #[error("rotation is not preparing a next episode")]
    NotPreparing,
    #[error("next room id has not been attached yet")]
    NextRoomNotReady,
    #[error("atomic swap requires a distinct room id (got '{room_id}')")]
    SameRoomId { room_id: String },
    #[error("atomic swap requires a distinct item key (got '{item_key}')")]
    SameItemKey { item_key: String },
    #[error("prepared room '{room_id}' exceeded max room age ({age_ms}ms > {max_age_ms}ms)")]
    PreparedRoomExpired {
        room_id: String,
        age_ms: u64,
        max_age_ms: u64,
    },
}

/// Record emitted by an atomic `Playing(roomA, itemN) -> Playing(roomB, itemN+1)` swap.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AtomicRoomSwap {
    pub from_room_id: String,
    pub from_item_key: String,
    pub to_room_id: String,
    pub to_item_key: String,
    pub swapped_at_ms: u64,
}

/// Current phase of the episode rotation state machine.
/// Illegal intermediate idle/unbound states are unrepresentable.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum RotationPhase {
    Playing {
        room_id: String,
        item_key: String,
        started_at_ms: u64,
    },
    PreparingNext {
        current_room_id: String,
        current_item_key: String,
        current_started_at_ms: u64,
        next_item_key: String,
        next_room_id: Option<String>,
        triggered_at_ms: u64,
        next_room_created_at_ms: Option<u64>,
    },
}

/// Deterministic episode rotation machine enforcing atomic room swaps.
#[derive(Debug, Clone, PartialEq)]
pub struct RotationMachine {
    phase: RotationPhase,
    config: RotationConfig,
}

impl RotationMachine {
    #[must_use]
    pub fn new(
        room_id: impl Into<String>,
        item_key: impl Into<String>,
        started_at_ms: u64,
        config: RotationConfig,
    ) -> Self {
        Self {
            phase: RotationPhase::Playing {
                room_id: room_id.into(),
                item_key: item_key.into(),
                started_at_ms,
            },
            config,
        }
    }

    #[must_use]
    pub const fn phase(&self) -> &RotationPhase {
        &self.phase
    }

    /// Returns `true` when playback is within `advance_lead_seconds` of completion
    /// and has played at least `min_playback_seconds`.
    #[must_use]
    pub fn should_prepare_next(&self, position_ms: u64, duration_ms: u64, now_ms: u64) -> bool {
        let RotationPhase::Playing { started_at_ms, .. } = &self.phase else {
            return false;
        };

        let elapsed_playback_ms = now_ms.saturating_sub(*started_at_ms);
        let min_playback_ms = self.config.min_playback_seconds.saturating_mul(1_000);
        if elapsed_playback_ms < min_playback_ms || duration_ms == 0 {
            return false;
        }

        let remaining_ms = duration_ms.saturating_sub(position_ms);
        let lead_ms = self.config.advance_lead_seconds.saturating_mul(1_000);
        remaining_ms <= lead_ms
    }

    /// Transitions from `Playing(roomA, itemN)` into `PreparingNext` for `next_item_key`.
    pub fn begin_preparing(
        &mut self,
        next_item_key: impl Into<String>,
        now_ms: u64,
    ) -> Result<(), RotationError> {
        let next_item_key = next_item_key.into();
        let (room_id, item_key, started_at_ms) = match &self.phase {
            RotationPhase::Playing {
                room_id,
                item_key,
                started_at_ms,
            } => (room_id.clone(), item_key.clone(), *started_at_ms),
            RotationPhase::PreparingNext { .. } => return Ok(()),
        };

        if next_item_key == item_key {
            return Err(RotationError::SameItemKey {
                item_key: next_item_key,
            });
        }

        self.phase = RotationPhase::PreparingNext {
            current_room_id: room_id,
            current_item_key: item_key,
            current_started_at_ms: started_at_ms,
            next_item_key,
            next_room_id: None,
            triggered_at_ms: now_ms,
            next_room_created_at_ms: None,
        };
        Ok(())
    }

    /// Records the newly created next room while keeping current playback active.
    pub fn attach_prepared_room(
        &mut self,
        next_room_id: impl Into<String>,
        created_at_ms: u64,
    ) -> Result<(), RotationError> {
        let next_room_id = next_room_id.into();
        match &mut self.phase {
            RotationPhase::PreparingNext {
                current_room_id,
                next_room_id: slot,
                next_room_created_at_ms,
                ..
            } => {
                if next_room_id == *current_room_id {
                    return Err(RotationError::SameRoomId {
                        room_id: next_room_id,
                    });
                }
                *slot = Some(next_room_id);
                *next_room_created_at_ms = Some(created_at_ms);
                Ok(())
            }
            RotationPhase::Playing { .. } => Err(RotationError::NotPreparing),
        }
    }

    /// Executes an atomic `Playing(roomA, itemN) -> Playing(roomB, itemN+1)` swap
    /// with zero intermediate unbound state.
    pub fn commit_atomic_swap(&mut self, now_ms: u64) -> Result<AtomicRoomSwap, RotationError> {
        let RotationPhase::PreparingNext {
            current_room_id,
            current_item_key,
            next_item_key,
            next_room_id,
            next_room_created_at_ms,
            ..
        } = &self.phase
        else {
            return Err(RotationError::NotPreparing);
        };

        let Some(target_room_id) = next_room_id.clone() else {
            return Err(RotationError::NextRoomNotReady);
        };

        if let Some(created_at_ms) = next_room_created_at_ms {
            let age_ms = now_ms.saturating_sub(*created_at_ms);
            if age_ms > self.config.max_room_age_ms {
                return Err(RotationError::PreparedRoomExpired {
                    room_id: target_room_id,
                    age_ms,
                    max_age_ms: self.config.max_room_age_ms,
                });
            }
        }

        let swap = AtomicRoomSwap {
            from_room_id: current_room_id.clone(),
            from_item_key: current_item_key.clone(),
            to_room_id: target_room_id.clone(),
            to_item_key: next_item_key.clone(),
            swapped_at_ms: now_ms,
        };

        self.phase = RotationPhase::Playing {
            room_id: target_room_id,
            item_key: next_item_key.clone(),
            started_at_ms: now_ms,
        };

        Ok(swap)
    }
}
