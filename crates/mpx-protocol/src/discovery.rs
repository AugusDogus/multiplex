use serde::{Deserialize, Serialize};

use crate::lenient;

/// Transport scheme reported by Plex server discovery.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ConnectionProtocol {
    Https,
    Http,
}

/// Policy controlling whether insecure HTTP LAN candidates may be used.
/// Defaults to strict HTTPS-only so clients never silently downgrade HTTPS -> HTTP.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ConnectionSchemePolicy {
    #[default]
    HttpsOnly,
    AllowExplicitLanHttp,
}

/// Candidate connection reported for a Plex Media Server (`*.plex.direct` or LAN).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ServerConnection {
    #[serde(deserialize_with = "lenient::name")]
    pub uri: String,
    #[serde(deserialize_with = "lenient::known_word")]
    pub protocol: ConnectionProtocol,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    pub address: String,
    #[serde(default, deserialize_with = "lenient::number")]
    pub port: Option<u16>,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub local: bool,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub relay: bool,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub ipv6: bool,
}

impl ServerConnection {
    /// Returns `true` only when both the declared protocol and URI scheme are HTTPS.
    #[must_use]
    pub fn is_https(&self) -> bool {
        self.protocol == ConnectionProtocol::Https && self.uri.starts_with("https://")
    }
}

/// Discovered Plex Media Server entry from `plex.tv/api/v2/resources`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PlexServerResource {
    pub name: String,
    pub machine_identifier: String,
    pub product_version: String,
    pub owned: bool,
    pub access_token: Option<String>,
    pub connections: Vec<ServerConnection>,
}

/// Server endpoint verified to answer with the expected `machine_identifier`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct VerifiedEndpoint {
    pub machine_identifier: String,
    pub server_name: String,
    pub connection: ServerConnection,
    pub latency_ms: u32,
    pub verified_at_ms: u64,
}
