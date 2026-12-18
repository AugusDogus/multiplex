use serde::{Deserialize, Serialize};

use crate::playback::TierProfile;

/// Capability flags replacing v1 hardcoded device-name heuristics in Watch Together.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ClientCapabilities {
    pub can_create_room: bool,
    pub can_host_control: bool,
    pub can_send_chat: bool,
    pub can_send_reactions: bool,
    pub supports_episode_rotation: bool,
    pub tier: TierProfile,
}

impl Default for ClientCapabilities {
    fn default() -> Self {
        Self {
            can_create_room: true,
            can_host_control: true,
            can_send_chat: true,
            can_send_reactions: true,
            supports_episode_rotation: true,
            tier: TierProfile::Tier1,
        }
    }
}

/// Participant inside a Watch Together room.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Participant {
    pub plex_user_id: u64,
    pub display_name: String,
    pub device_id: String,
    pub is_host: bool,
    pub is_present: bool,
    pub is_ready: bool,
    pub capabilities: ClientCapabilities,
    pub reported_position_ms: u64,
    pub paused: bool,
}

/// Lobby start policy governing when playback may transition out of lobby.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum LobbyStartPolicy {
    #[default]
    AllInvitedPresent,
    HostControlled,
}

/// Drift reconciliation parameters shared with `spec/conformance/syncplay.vectors.json`.
#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct DriftConfig {
    pub soft_threshold_ms: u64,
    pub hard_seek_threshold_ms: u64,
    pub min_rate: f64,
    pub max_rate: f64,
}

impl Default for DriftConfig {
    fn default() -> Self {
        Self {
            soft_threshold_ms: 40,
            hard_seek_threshold_ms: 400,
            min_rate: 0.97,
            max_rate: 1.03,
        }
    }
}

/// Episode rotation and failover timings shared with `spec/conformance/syncplay.vectors.json`.
#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct RotationConfig {
    pub advance_lead_seconds: u64,
    pub min_playback_seconds: u64,
    pub end_threshold_seconds: f64,
    pub create_stagger_ms: u64,
    pub everyone_joined_grace_ms: u64,
    pub max_room_age_ms: u64,
}

impl Default for RotationConfig {
    fn default() -> Self {
        Self {
            advance_lead_seconds: 45,
            min_playback_seconds: 5,
            end_threshold_seconds: 0.5,
            create_stagger_ms: 8_000,
            everyone_joined_grace_ms: 10_000,
            max_room_age_ms: 1_800_000,
        }
    }
}

/// Synchronized SyncPlay playback snapshot.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SyncplayState {
    pub command_id: u64,
    pub paused: bool,
    pub position_ms: u64,
    pub playback_rate: f64,
    pub last_update_ms: u64,
    pub last_sender_device_id: Option<String>,
}

/// Wire command exchanged over `syncplay.plex.tv` / `together.plex.tv`.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum SyncplayCommand {
    Play {
        command_id: u64,
        from_device_id: String,
        position_ms: u64,
        timestamp_ms: u64,
    },
    Pause {
        command_id: u64,
        from_device_id: String,
        position_ms: u64,
        timestamp_ms: u64,
    },
    Seek {
        command_id: u64,
        from_device_id: String,
        position_ms: u64,
        timestamp_ms: u64,
    },
    RateNudge {
        command_id: u64,
        from_device_id: String,
        playback_rate: f64,
        timestamp_ms: u64,
    },
    RoomSwap {
        command_id: u64,
        from_device_id: String,
        next_room_id: String,
        next_media_rating_key: String,
        timestamp_ms: u64,
    },
    Heartbeat {
        command_id: u64,
        from_device_id: String,
        paused: bool,
        position_ms: u64,
        timestamp_ms: u64,
    },
}

/// Watch Together room state snapshot.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct WatchTogetherRoom {
    pub room_id: String,
    pub server_machine_id: String,
    pub media_rating_key: String,
    pub host_user_id: u64,
    pub start_policy: LobbyStartPolicy,
    pub created_at_ms: u64,
    pub participants: Vec<Participant>,
    pub sync_state: SyncplayState,
}

/// Bounded Watch Together chat message.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ChatMessage {
    pub id: String,
    pub user_id: u64,
    pub author: String,
    pub body: String,
    pub sent_at_ms: u64,
}

/// Ephemeral Watch Together reaction burst.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ReactionEvent {
    pub id: String,
    pub user_id: u64,
    pub emoji: String,
    pub sent_at_ms: u64,
    #[serde(default)]
    pub expires_at_ms: Option<u64>,
}
