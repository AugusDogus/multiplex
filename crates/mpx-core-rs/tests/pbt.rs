use mpx_core_rs::{
    Authority, DiscoveryError, LeaderCandidate, RejectReason, SocialLog, SyncplayAction,
    SyncplayEvent, SyncplayMachine, elect_leader_order, evaluate_leader_claim, rank_connections,
    verify_endpoint,
};
use mpx_protocol::{
    ChatMessage, ConnectionProtocol, ConnectionSchemePolicy, DriftConfig, PlexServerResource,
    ReactionEvent, RotationConfig, ServerConnection,
};
use tear_pbt::prelude::*;

#[tear_pbt::test]
fn command_ids_never_regress() {
    property(
        (
            gens::u64_range(0..=u64::MAX),
            gens::bool(),
            gens::u64_range(0..=60_000),
        ),
        |cx, (initial, paused, position_ms)| {
            let mut player =
                SyncplayMachine::new("me", initial, paused, 0, 0, DriftConfig::default());
            let local = player.apply(SyncplayEvent::LocalSeek {
                now_ms: 1,
                position_ms,
            });
            let claimed = player.snapshot();
            prop_assert_eq!(claimed.command_id, initial.saturating_add(1));
            prop_assert_eq!(
                local.action,
                SyncplayAction::Broadcast {
                    command_id: claimed.command_id,
                    paused,
                    position_ms
                }
            );
            prop_assert_eq!(player.authority(), Authority::Claimed);
            cx.collect(if paused { "paused" } else { "playing" });

            let remote = |sender: &str, command_id| SyncplayEvent::RemoteState {
                now_ms: 2,
                from_device_id: sender.into(),
                command_id,
                paused: !paused,
                position_ms: 0,
                local_position_ms: None,
            };
            for (event, reason, authority) in [
                (
                    remote("peer", claimed.command_id - 1),
                    RejectReason::StaleCommand,
                    Authority::Claimed,
                ),
                (
                    remote("me", claimed.command_id),
                    RejectReason::SelfEcho,
                    Authority::Confirmed,
                ),
            ] {
                let rejected = player.apply(event);
                prop_assert!(!rejected.accepted);
                prop_assert_eq!(rejected.reject_reason, Some(reason));
                prop_assert_eq!(rejected.action, SyncplayAction::None);
                prop_assert_eq!(rejected.command_id, claimed.command_id);
                prop_assert_eq!(player.snapshot(), claimed);
                prop_assert_eq!(player.authority(), authority);
            }
            let next = claimed.command_id.saturating_add(1);
            let accepted = player.apply(remote("peer", next));
            prop_assert!(accepted.accepted);
            prop_assert_eq!(accepted.command_id, next);
            prop_assert_eq!(player.snapshot().command_id, next);
        },
    )
    .example((u64::MAX, true, 1))
    .cover("paused", 10.0)
    .cover("playing", 10.0)
    .check();
}

#[tear_pbt::test]
fn drift_correction_respects_thresholds_and_direction() {
    property(
        (gens::i64_range(-800..=800), gens::u32_range(1..=20)),
        |cx, (drift, percent)| {
            let cfg = DriftConfig {
                min_rate: 1.0 - f64::from(percent) / 100.0,
                max_rate: 1.0 + f64::from(percent) / 100.0,
                ..DriftConfig::default()
            };
            let mut player = SyncplayMachine::new("me", 0, false, 1_000, 0, cfg);
            let position_ms = 1_000_u64.saturating_add_signed(drift);
            let out = player.apply(SyncplayEvent::RemoteState {
                now_ms: 0,
                from_device_id: "peer".into(),
                command_id: 1,
                paused: false,
                position_ms,
                local_position_ms: None,
            });
            prop_assert!(out.accepted);
            cx.collect(out.action.tag());
            if drift.unsigned_abs() > cfg.hard_seek_threshold_ms {
                prop_assert_eq!(
                    out.action,
                    SyncplayAction::HardSeek {
                        target_position_ms: position_ms,
                        paused: false
                    }
                );
                prop_assert_eq!(out.playback_rate, 1.0);
            } else if drift.unsigned_abs() > cfg.soft_threshold_ms {
                let rate = out.playback_rate;
                prop_assert_eq!(
                    out.action,
                    SyncplayAction::SoftNudge {
                        playback_rate: rate,
                        drift_ms: drift
                    }
                );
                prop_assert!((cfg.min_rate..=cfg.max_rate).contains(&rate));
                prop_assert!(if drift > 0 { rate > 1.0 } else { rate < 1.0 });
            } else {
                prop_assert_eq!(out.action, SyncplayAction::None);
                prop_assert_eq!(out.playback_rate, 1.0);
            }
        },
    )
    .example((40, 3))
    .example((41, 3))
    .example((400, 3))
    .example((-401, 3))
    .cover("soft_nudge", 10.0)
    .cover("hard_seek", 10.0)
    .check();
}

#[tear_pbt::test]
fn election_is_stable_and_only_present_creators_can_claim() {
    let participant = gens::tuple((gens::u64_range(1..=3), gens::bool(), gens::bool()));
    property(gens::vec(participant, 0..=16), |cx, inputs| {
        let mut candidates: Vec<_> = inputs
            .into_iter()
            .enumerate()
            .map(
                |(index, (plex_user_id, can_create_room, is_present))| LeaderCandidate {
                    device_id: format!("device-{index}"),
                    plex_user_id,
                    can_create_room,
                    is_present,
                },
            )
            .collect();
        let order = elect_leader_order(&candidates);
        candidates.reverse();
        prop_assert_eq!(elect_leader_order(&candidates), order);
        prop_assert_eq!(elect_leader_order(&order), order);
        let key = |c: &LeaderCandidate| (!c.can_create_room, c.plex_user_id, c.device_id.clone());
        prop_assert!(order.is_sorted_by_key(key));
        if order.windows(2).any(|pair| {
            pair[0].plex_user_id == pair[1].plex_user_id
                && pair[0].can_create_room == pair[1].can_create_room
        }) {
            cx.collect("device tie-break");
        }
        for c in &candidates {
            prop_assert_eq!(order.contains(c), c.is_present);
            let claim = evaluate_leader_claim(
                &c.device_id,
                &candidates,
                u64::MAX,
                &RotationConfig::default(),
            );
            prop_assert_eq!(claim.is_some(), c.is_present && c.can_create_room);
            if let Some(claim) = claim {
                prop_assert_eq!(order.get(claim.rank), Some(c));
            } else {
                cx.collect("ineligible");
            }
        }
    })
    .cover("device tie-break", 2.0)
    .cover("ineligible", 20.0)
    .check();
}

#[tear_pbt::test]
fn discovery_enforces_scheme_and_identity_at_both_boundaries() {
    let endpoint = gens::tuple((
        gens::bool(),
        gens::bool(),
        gens::bool(),
        gens::bool(),
        gens::bool(),
    ));
    property(gens::vec(endpoint, 1..=8), |cx, inputs| {
        let server = PlexServerResource {
            name: "PMS".into(),
            machine_identifier: "server".into(),
            product_version: "1".into(),
            owned: true,
            access_token: None,
            connections: inputs
                .into_iter()
                .enumerate()
                .map(|(i, (tls, secure_uri, local, relay, ipv6))| {
                    let scheme = if secure_uri { "https" } else { "http" };
                    let address = format!("host-{i}.plex.direct");
                    ServerConnection {
                        uri: format!("{scheme}://{address}:32400"),
                        protocol: if tls {
                            ConnectionProtocol::Https
                        } else {
                            ConnectionProtocol::Http
                        },
                        address,
                        port: 32400,
                        local,
                        relay,
                        ipv6,
                    }
                })
                .collect(),
        };
        for policy in [
            ConnectionSchemePolicy::HttpsOnly,
            ConnectionSchemePolicy::AllowExplicitLanHttp,
        ] {
            prop_assert!(matches!(
                rank_connections(&server, "other", policy),
                Err(DiscoveryError::MachineIdentifierMismatch { .. })
            ));
            let ranked = rank_connections(&server, "server", policy);
            let mut eligible = 0;
            for conn in &server.connections {
                let verify = |id| verify_endpoint("PMS", conn.clone(), id, "server", policy, 1, 0);
                prop_assert!(matches!(
                    verify("other"),
                    Err(DiscoveryError::MachineIdentifierMismatch { .. })
                ));
                let secure =
                    conn.protocol == ConnectionProtocol::Https && conn.uri.starts_with("https://");
                let allowed = secure
                    || (policy == ConnectionSchemePolicy::AllowExplicitLanHttp
                        && conn.local
                        && !conn.relay
                        && conn.protocol == ConnectionProtocol::Http
                        && conn.uri.starts_with("http://"));
                cx.collect(if secure { "https" } else { "insecure" });
                if allowed {
                    eligible += 1;
                    prop_assert_eq!(
                        verify("server").map(|endpoint| endpoint.connection),
                        Ok(conn.clone())
                    );
                } else {
                    prop_assert!(matches!(
                        verify("server"),
                        Err(DiscoveryError::InsecureSchemeRejected { .. })
                    ));
                }
                prop_assert_eq!(
                    ranked
                        .as_ref()
                        .is_ok_and(|list| list.iter().any(|r| r.connection == *conn)),
                    allowed
                );
            }
            if eligible == 0 {
                prop_assert!(matches!(
                    ranked,
                    Err(DiscoveryError::NoSecureConnections { .. })
                ));
            } else {
                prop_assert!(ranked.is_ok_and(|list| list.len() == eligible
                    && list.is_sorted_by_key(|r| (
                        r.priority_tier,
                        r.connection.ipv6,
                        r.connection.uri.clone()
                    ))));
            }
        }
    })
    .cover("https", 10.0)
    .cover("insecure", 20.0)
    .check();
}

#[tear_pbt::test]
fn social_rings_deduplicate_and_evict_oldest() {
    property(
        (
            gens::usize_range(0..=6),
            gens::usize_range(0..=6),
            gens::vec(gens::u8_range(0..=9), 1..=24),
        ),
        |cx, (chat_cap, reaction_cap, ids)| {
            let mut log = SocialLog::new(chat_cap, reaction_cap);
            for id in ids {
                let id = id.to_string();
                let before = log.clone();
                let chat = ChatMessage {
                    id: id.clone(),
                    user_id: 1,
                    author: "a".into(),
                    body: "hello".into(),
                    sent_at_ms: 0,
                };
                let reaction = ReactionEvent {
                    id: id.clone(),
                    user_id: 1,
                    emoji: "👍".into(),
                    sent_at_ms: 0,
                    expires_at_ms: None,
                };
                let added_chat = log.push_chat(chat.clone());
                let added_reaction = log.push_reaction(reaction.clone());
                prop_assert_eq!(
                    added_chat,
                    chat_cap > 0 && !before.messages().iter().any(|m| m.id == id)
                );
                prop_assert_eq!(
                    added_reaction,
                    reaction_cap > 0 && !before.reactions().iter().any(|r| r.id == id)
                );
                for (len, cap, added) in [
                    (before.messages().len(), chat_cap, added_chat),
                    (before.reactions().len(), reaction_cap, added_reaction),
                ] {
                    if added && len == cap {
                        cx.collect("eviction");
                    } else if !added && cap > 0 {
                        cx.collect("duplicate");
                    }
                }
                let chats = before
                    .messages()
                    .iter()
                    .chain(added_chat.then_some(&chat))
                    .rev()
                    .take(chat_cap);
                let reactions = before
                    .reactions()
                    .iter()
                    .chain(added_reaction.then_some(&reaction))
                    .rev()
                    .take(reaction_cap);
                prop_assert!(log.messages().iter().rev().eq(chats));
                prop_assert!(log.reactions().iter().rev().eq(reactions));
            }
        },
    )
    .cover("eviction", 10.0)
    .cover("duplicate", 5.0)
    .check();
}
