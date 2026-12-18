use mpx_protocol::{
    ConnectionProtocol, ConnectionSchemePolicy, PlexServerResource, ServerConnection,
    VerifiedEndpoint,
};
use thiserror::Error;

/// Errors produced when ranking or verifying Plex server connection candidates.
#[derive(Debug, Error, Clone, PartialEq, Eq)]
pub enum DiscoveryError {
    #[error("server machine_identifier mismatch: expected '{expected}', got '{actual}'")]
    MachineIdentifierMismatch { expected: String, actual: String },
    #[error("no eligible HTTPS connections available for server '{machine_identifier}' (HTTPS downgrade forbidden)")]
    NoSecureConnections { machine_identifier: String },
    #[error("insecure HTTP connection '{uri}' rejected under HttpsOnly policy")]
    InsecureSchemeRejected { uri: String },
}

/// Connection candidate annotated with its deterministic preference tier.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RankedConnection {
    pub priority_tier: u8,
    pub connection: ServerConnection,
}

/// Ranks eligible server connection candidates while strictly enforcing:
/// 1. `server.machine_identifier == expected_machine_id`
/// 2. Under [`ConnectionSchemePolicy::HttpsOnly`], never allowing or silently
///    downgrading to `http://` candidates.
pub fn rank_connections(
    server: &PlexServerResource,
    expected_machine_id: &str,
    policy: ConnectionSchemePolicy,
) -> Result<Vec<RankedConnection>, DiscoveryError> {
    if server.machine_identifier != expected_machine_id {
        return Err(DiscoveryError::MachineIdentifierMismatch {
            expected: expected_machine_id.to_owned(),
            actual: server.machine_identifier.clone(),
        });
    }

    let mut ranked: Vec<RankedConnection> = server
        .connections
        .iter()
        .filter(|conn| match policy {
            ConnectionSchemePolicy::HttpsOnly => conn.is_https(),
            ConnectionSchemePolicy::AllowExplicitLanHttp => {
                conn.is_https()
                    || (conn.local
                        && !conn.relay
                        && conn.protocol == ConnectionProtocol::Http
                        && conn.uri.starts_with("http://"))
            }
        })
        .map(|conn| RankedConnection {
            priority_tier: connection_priority(conn),
            connection: conn.clone(),
        })
        .collect();

    if ranked.is_empty() {
        return Err(DiscoveryError::NoSecureConnections {
            machine_identifier: server.machine_identifier.clone(),
        });
    }

    ranked.sort_by(|a, b| {
        a.priority_tier
            .cmp(&b.priority_tier)
            .then_with(|| a.connection.ipv6.cmp(&b.connection.ipv6))
            .then_with(|| a.connection.uri.cmp(&b.connection.uri))
    });

    Ok(ranked)
}

/// Verifies a probed endpoint against the expected `machine_identifier` and scheme policy.
pub fn verify_endpoint(
    server_name: impl Into<String>,
    connection: ServerConnection,
    observed_machine_id: &str,
    expected_machine_id: &str,
    policy: ConnectionSchemePolicy,
    latency_ms: u32,
    verified_at_ms: u64,
) -> Result<VerifiedEndpoint, DiscoveryError> {
    if observed_machine_id != expected_machine_id {
        return Err(DiscoveryError::MachineIdentifierMismatch {
            expected: expected_machine_id.to_owned(),
            actual: observed_machine_id.to_owned(),
        });
    }

    if policy == ConnectionSchemePolicy::HttpsOnly && !connection.is_https() {
        return Err(DiscoveryError::InsecureSchemeRejected {
            uri: connection.uri,
        });
    }

    Ok(VerifiedEndpoint {
        machine_identifier: observed_machine_id.to_owned(),
        server_name: server_name.into(),
        connection,
        latency_ms,
        verified_at_ms,
    })
}

fn connection_priority(conn: &ServerConnection) -> u8 {
    match (conn.is_https(), conn.local, conn.relay) {
        (true, true, false) => 0,   // Local direct HTTPS (*.plex.direct LAN)
        (true, false, false) => 1,  // Remote direct HTTPS
        (true, _, true) => 2,       // Plex Relay HTTPS
        (false, true, false) => 3,  // Explicit opt-in LAN HTTP only
        (false, _, _) => 4,
    }
}
