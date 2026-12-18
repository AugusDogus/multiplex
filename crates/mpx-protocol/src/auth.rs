use serde::{Deserialize, Serialize};

/// Stable client identity sent in `X-Plex-*` request headers.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ClientIdentity {
    pub client_identifier: String,
    pub product: String,
    pub version: String,
    pub platform: String,
    pub device_name: String,
}

/// Lifecycle state of a `plex.tv` PIN link flow (`plex.tv/link`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum PlexPinStatus {
    Pending,
    Claimed,
    Expired,
}

/// `plex.tv/api/v2/pins` PIN linking session.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PlexPin {
    pub id: u64,
    pub code: String,
    pub client_identifier: String,
    pub auth_token: Option<String>,
    pub expires_in_seconds: u32,
    pub created_at_ms: u64,
    pub expires_at_ms: u64,
}

impl PlexPin {
    /// Derives the deterministic PIN lifecycle state at `now_ms`.
    #[must_use]
    pub fn status(&self, now_ms: u64) -> PlexPinStatus {
        if self.auth_token.as_deref().is_some_and(|t| !t.is_empty()) {
            PlexPinStatus::Claimed
        } else if now_ms >= self.expires_at_ms {
            PlexPinStatus::Expired
        } else {
            PlexPinStatus::Pending
        }
    }
}

/// Authenticated `plex.tv` user account profile.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PlexAccount {
    pub id: u64,
    pub uuid: String,
    pub username: String,
    pub title: String,
    pub email: Option<String>,
    pub thumb: Option<String>,
    pub has_plex_pass: bool,
    pub auth_token: String,
}
