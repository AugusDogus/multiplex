use std::error::Error;
use std::fs;
use std::path::Path;

use mpx_core_rs::{
    Authority, DiscoveryError, LeaderCandidate, LobbyError, LobbyMachine, RotationError,
    RotationMachine, RotationPhase, SocialLog, SyncplayAction, SyncplayEvent, SyncplayMachine,
    elect_leader_order, evaluate_leader_claim, failover_delay_ms, rank_connections,
    verify_endpoint,
};
use mpx_protocol::{
    ChatMessage, ConnectionProtocol, ConnectionSchemePolicy, DriftConfig, LobbyStartPolicy,
    PlexServerResource, ReactionEvent, RotationConfig, ServerConnection,
};
use serde::Deserialize;

type TestResult = Result<(), Box<dyn Error>>;

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct ConformanceFile {
    drift: DriftConfig,
    rotation: RotationConfig,
    syncplay_vectors: Vec<SyncplayVector>,
    leader_election_vectors: Vec<LeaderElectionVector>,
    social_vectors: Vec<SocialVector>,
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct SyncplayVector {
    id: String,
    initial: SyncplayInitial,
    event: SyncplayVectorEvent,
    expect: SyncplayExpect,
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct SyncplayInitial {
    local_device_id: String,
    authority: Authority,
    command_id: u64,
    paused: bool,
    position_ms: u64,
    last_update_ms: u64,
    playback_rate: Option<f64>,
}

#[derive(Debug, Deserialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
enum SyncplayVectorEvent {
    #[serde(rename_all = "camelCase")]
    RemoteState {
        now_ms: u64,
        from_device_id: String,
        command_id: u64,
        paused: bool,
        position_ms: u64,
        local_position_ms: Option<u64>,
    },
    #[serde(rename_all = "camelCase")]
    LocalSeek { now_ms: u64, position_ms: u64 },
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct SyncplayExpect {
    accepted: bool,
    command_id: u64,
    paused: bool,
    position_ms: u64,
    action: String,
    playback_rate: f64,
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct LeaderElectionVector {
    id: String,
    participants: Vec<LeaderCandidate>,
    expect_order: Vec<String>,
}

#[derive(Debug, Deserialize)]
#[serde(rename_all = "camelCase")]
struct SocialVector {
    id: String,
    max_messages: usize,
    events: Vec<SocialVectorEvent>,
    expect_chat_ids: Vec<String>,
    expect_last_reaction_emoji: String,
}

#[derive(Debug, Deserialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
enum SocialVectorEvent {
    #[serde(rename_all = "camelCase")]
    Chat {
        id: String,
        user_id: u64,
        author: String,
        body: String,
        sent_at_ms: u64,
    },
    #[serde(rename_all = "camelCase")]
    Reaction {
        id: String,
        user_id: u64,
        emoji: String,
        sent_at_ms: u64,
    },
}

fn load_vectors() -> Result<ConformanceFile, Box<dyn Error>> {
    let path =
        Path::new(env!("CARGO_MANIFEST_DIR")).join("../../spec/conformance/syncplay.vectors.json");
    let raw = fs::read_to_string(&path)?;
    Ok(serde_json::from_str(&raw)?)
}

#[test]
fn golden_syncplay_vectors_pass_100_percent() -> TestResult {
    let spec = load_vectors()?;
    assert_eq!(spec.syncplay_vectors.len(), 11);

    for vec in &spec.syncplay_vectors {
        let mut machine = SyncplayMachine::new(
            vec.initial.local_device_id.clone(),
            vec.initial.command_id,
            vec.initial.paused,
            vec.initial.position_ms,
            vec.initial.last_update_ms,
            spec.drift,
        )
        .with_authority(vec.initial.authority)
        .with_playback_rate(vec.initial.playback_rate.unwrap_or(1.0));

        let event = match &vec.event {
            SyncplayVectorEvent::RemoteState {
                now_ms,
                from_device_id,
                command_id,
                paused,
                position_ms,
                local_position_ms,
            } => SyncplayEvent::RemoteState {
                local_position_ms: *local_position_ms,
                now_ms: *now_ms,
                from_device_id: from_device_id.clone(),
                command_id: *command_id,
                paused: *paused,
                position_ms: *position_ms,
            },
            SyncplayVectorEvent::LocalSeek {
                now_ms,
                position_ms,
            } => SyncplayEvent::LocalSeek {
                now_ms: *now_ms,
                position_ms: *position_ms,
            },
        };

        let out = machine.apply(event);
        assert_eq!(
            out.accepted, vec.expect.accepted,
            "vector {} accepted",
            vec.id
        );
        assert_eq!(
            out.command_id, vec.expect.command_id,
            "vector {} commandId",
            vec.id
        );
        assert_eq!(out.paused, vec.expect.paused, "vector {} paused", vec.id);
        assert_eq!(
            out.position_ms, vec.expect.position_ms,
            "vector {} positionMs",
            vec.id
        );
        assert_eq!(
            out.action.tag(),
            vec.expect.action,
            "vector {} action",
            vec.id
        );

        let authority = match vec.event {
            SyncplayVectorEvent::LocalSeek { .. } => Authority::Claimed,
            SyncplayVectorEvent::RemoteState { command_id, .. }
                if command_id < vec.initial.command_id =>
            {
                vec.initial.authority
            }
            SyncplayVectorEvent::RemoteState { .. } => Authority::Confirmed,
        };
        assert_eq!(
            machine.authority(),
            authority,
            "vector {} authority",
            vec.id
        );
        assert!(
            (out.playback_rate - vec.expect.playback_rate).abs() <= 1e-6,
            "vector {} playbackRate {} expected {}",
            vec.id,
            out.playback_rate,
            vec.expect.playback_rate
        );
        if let SyncplayAction::SoftNudge { playback_rate, .. } = out.action {
            assert_eq!(playback_rate, out.playback_rate);
        }
    }
    Ok(())
}

#[test]
fn syncplay_local_pause_play_and_negative_drift_nudge() {
    let cfg = DriftConfig::default();
    let mut machine = SyncplayMachine::new("dev-a", 1, false, 10_000, 1_000, cfg);

    // Local is ahead of remote by 200ms -> soft nudge slows rate below 1.0 within [0.97, 1.03].
    let out = machine.apply(SyncplayEvent::RemoteState {
        now_ms: 1_000,
        from_device_id: "dev-b".to_owned(),
        command_id: 2,
        paused: false,
        position_ms: 9_800,
        local_position_ms: None,
    });
    assert!(out.accepted);
    match out.action {
        SyncplayAction::SoftNudge {
            playback_rate,
            drift_ms,
        } => {
            assert_eq!(drift_ms, -200);
            assert!((playback_rate - 0.985).abs() <= 1e-6);
            assert_eq!(machine.projected_position_ms(2_000), 10_800);
        }
        other => panic!("expected SoftNudge, got {other:?}"),
    }

    let paused = machine.apply(SyncplayEvent::LocalPause {
        now_ms: 2_000,
        position_ms: 10_800,
    });
    assert_eq!(paused.command_id, 3);
    assert!(paused.paused);
    assert_eq!(paused.action.tag(), "broadcast");

    let resumed = machine.apply(SyncplayEvent::LocalPlay {
        now_ms: 3_000,
        position_ms: 10_800,
    });
    assert_eq!(resumed.command_id, 4);
    assert!(!resumed.paused);
    assert_eq!(resumed.action.tag(), "broadcast");
    let echo = |command_id| SyncplayEvent::RemoteState {
        now_ms: 3_100,
        from_device_id: "dev-a".into(),
        command_id,
        paused: false,
        position_ms: 10_800,
        local_position_ms: Some(10_400),
    };
    assert!(!machine.apply(echo(3)).accepted);
    assert_eq!(machine.authority(), Authority::Claimed);
    assert!(!machine.apply(echo(4)).accepted);
    assert_eq!(machine.authority(), Authority::Confirmed);
    let heartbeat = machine.apply(echo(4));
    assert!(heartbeat.accepted);
    assert_eq!(heartbeat.playback_rate, cfg.max_rate);
}

#[test]
fn golden_leader_election_vectors_pass_100_percent() -> TestResult {
    let spec = load_vectors()?;
    assert!(!spec.leader_election_vectors.is_empty());

    for vec in &spec.leader_election_vectors {
        let ordered = elect_leader_order(&vec.participants);
        let ids: Vec<String> = ordered.into_iter().map(|c| c.device_id).collect();
        assert_eq!(ids, vec.expect_order, "vector {} order", vec.id);
    }
    Ok(())
}

#[test]
fn golden_social_vectors_pass_100_percent() -> TestResult {
    let spec = load_vectors()?;
    assert!(!spec.social_vectors.is_empty());

    for vec in &spec.social_vectors {
        let mut log = SocialLog::new(vec.max_messages, 16);
        for evt in &vec.events {
            match evt {
                SocialVectorEvent::Chat {
                    id,
                    user_id,
                    author,
                    body,
                    sent_at_ms,
                } => {
                    log.push_chat(ChatMessage {
                        id: id.clone(),
                        user_id: *user_id,
                        author: author.clone(),
                        body: body.clone(),
                        sent_at_ms: *sent_at_ms,
                    });
                }
                SocialVectorEvent::Reaction {
                    id,
                    user_id,
                    emoji,
                    sent_at_ms,
                } => {
                    log.push_reaction(ReactionEvent {
                        id: id.clone(),
                        user_id: *user_id,
                        emoji: emoji.clone(),
                        sent_at_ms: *sent_at_ms,
                        expires_at_ms: None,
                    });
                }
            }
        }

        let actual_ids: Vec<String> = log.messages().iter().map(|m| m.id.clone()).collect();
        assert_eq!(actual_ids, vec.expect_chat_ids, "vector {} chatIds", vec.id);
        assert_eq!(
            log.last_reaction().map(|r| r.emoji.as_str()),
            Some(vec.expect_last_reaction_emoji.as_str()),
            "vector {} lastReactionEmoji",
            vec.id
        );
    }
    Ok(())
}

#[test]
fn lobby_sticky_presence_and_policies() -> TestResult {
    let mut lobby = LobbyMachine::new(LobbyStartPolicy::AllInvitedPresent, 100, [100, 200]);
    assert!(!lobby.everyone_present());
    assert!(!lobby.can_start_playback());

    lobby.set_presence(100, true, 1_000);
    assert!(!lobby.everyone_present());

    lobby.set_presence(200, true, 1_500);
    assert!(lobby.everyone_present());
    assert!(lobby.can_start_playback());

    // Observer-to-driver handoff temporarily drops user 200; latch must remain sticky.
    lobby.set_presence(200, false, 2_000);
    assert!(lobby.everyone_present());
    assert!(lobby.can_start_playback());

    let mut host_lobby = LobbyMachine::new(LobbyStartPolicy::HostControlled, 100, [100, 200]);
    host_lobby.set_presence(100, true, 1_000);
    host_lobby.set_presence(200, true, 1_100);
    assert!(host_lobby.everyone_present());
    assert!(!host_lobby.can_start_playback());
    assert_eq!(
        host_lobby.host_start(200),
        Err(LobbyError::NotHost {
            user_id: 200,
            host_user_id: 100,
        })
    );
    host_lobby.host_start(100)?;
    assert!(host_lobby.can_start_playback());
    Ok(())
}

#[test]
fn rotation_staggered_failover_and_atomic_swap() -> TestResult {
    let spec = load_vectors()?;
    let cfg = spec.rotation;
    let candidates = &spec.leader_election_vectors[0].participants;

    assert_eq!(failover_delay_ms(0, &cfg), 0);
    assert_eq!(failover_delay_ms(1, &cfg), 8_000);
    assert_eq!(failover_delay_ms(2, &cfg), 16_000);

    // Rank 0 ("rune-1") can create immediately at 0ms.
    let Some(claim0) = evaluate_leader_claim("rune-1", candidates, 0, &cfg) else {
        panic!("expected rank 0 claim");
    };
    assert_eq!(claim0.rank, 0);
    assert_eq!(claim0.delay_ms, 0);

    // Rank 1 ("web-2") must wait until 8000ms.
    assert!(evaluate_leader_claim("web-2", candidates, 7_999, &cfg).is_none());
    let Some(claim1) = evaluate_leader_claim("web-2", candidates, 8_000, &cfg) else {
        panic!("expected rank 1 claim");
    };
    assert_eq!(claim1.rank, 1);

    // Observer-only ("gc-1") can never claim room creation even after stagger.
    assert!(evaluate_leader_claim("gc-1", candidates, 60_000, &cfg).is_none());

    let mut rot = RotationMachine::new("room-a", "ep-1", 10_000, cfg);
    assert!(!rot.should_prepare_next(1_400_000, 1_440_000, 12_000));
    assert!(rot.should_prepare_next(1_400_000, 1_440_000, 20_000));

    rot.begin_preparing("ep-2", 20_000)?;
    assert_eq!(
        rot.commit_atomic_swap(21_000),
        Err(RotationError::NextRoomNotReady)
    );

    rot.attach_prepared_room("room-b", 20_500)?;
    let swap = rot.commit_atomic_swap(25_000)?;
    assert_eq!(swap.from_room_id, "room-a");
    assert_eq!(swap.from_item_key, "ep-1");
    assert_eq!(swap.to_room_id, "room-b");
    assert_eq!(swap.to_item_key, "ep-2");
    assert_eq!(
        rot.phase(),
        &RotationPhase::Playing {
            room_id: "room-b".to_owned(),
            item_key: "ep-2".to_owned(),
            started_at_ms: 25_000,
        }
    );
    Ok(())
}

#[test]
fn discovery_enforces_machine_id_and_no_https_downgrade() -> TestResult {
    let server = PlexServerResource {
        name: "Living Room PMS".to_owned(),
        machine_identifier: "srv-abc123".to_owned(),
        product_version: "1.41.0".to_owned(),
        owned: true,
        access_token: Some("tok".to_owned()),
        connections: vec![
            ServerConnection {
                uri: "http://192.168.1.50:32400".to_owned(),
                protocol: ConnectionProtocol::Http,
                address: "192.168.1.50".to_owned(),
                port: 32400,
                local: true,
                relay: false,
                ipv6: false,
            },
            ServerConnection {
                uri: "https://relay.plex.direct:8443".to_owned(),
                protocol: ConnectionProtocol::Https,
                address: "198.51.100.4".to_owned(),
                port: 8443,
                local: false,
                relay: true,
                ipv6: false,
            },
            ServerConnection {
                uri: "https://192-168-1-50.abc.plex.direct:32400".to_owned(),
                protocol: ConnectionProtocol::Https,
                address: "192.168.1.50".to_owned(),
                port: 32400,
                local: true,
                relay: false,
                ipv6: false,
            },
        ],
    };

    assert!(matches!(
        rank_connections(&server, "srv-other", ConnectionSchemePolicy::HttpsOnly),
        Err(DiscoveryError::MachineIdentifierMismatch { .. })
    ));

    let ranked = rank_connections(&server, "srv-abc123", ConnectionSchemePolicy::HttpsOnly)?;
    assert_eq!(ranked.len(), 2);
    assert!(ranked.iter().all(|c| c.connection.is_https()));
    assert_eq!(
        ranked[0].connection.uri,
        "https://192-168-1-50.abc.plex.direct:32400"
    );
    assert_eq!(ranked[1].connection.uri, "https://relay.plex.direct:8443");

    let http_only = PlexServerResource {
        connections: vec![server.connections[0].clone()],
        ..server.clone()
    };
    assert!(matches!(
        rank_connections(&http_only, "srv-abc123", ConnectionSchemePolicy::HttpsOnly),
        Err(DiscoveryError::NoSecureConnections { .. })
    ));

    assert!(matches!(
        verify_endpoint(
            &server.name,
            server.connections[0].clone(),
            "srv-abc123",
            "srv-abc123",
            ConnectionSchemePolicy::HttpsOnly,
            12,
            1_000,
        ),
        Err(DiscoveryError::InsecureSchemeRejected { .. })
    ));
    let verified = verify_endpoint(
        &server.name,
        ranked[0].connection.clone(),
        "srv-abc123",
        "srv-abc123",
        ConnectionSchemePolicy::HttpsOnly,
        4,
        1_000,
    )?;
    assert_eq!(verified.machine_identifier, "srv-abc123");
    Ok(())
}
