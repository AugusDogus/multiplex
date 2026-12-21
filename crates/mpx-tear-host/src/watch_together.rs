//! The Watch Together test: choices, reply assertions and quiet invariants.

use std::collections::BTreeSet;

use mpx_core_rs::{RejectReason, RotationPhase};
use serde::Serialize;
use serde_json::Value;
use tear_host::{
    Choice, CoverRequirement, Failure, GenDesc, Hosts, Sent, Test, TestInfo, World, expect_eq, g,
};

use crate::room::{
    Action, ClaimReply, CommitReply, LandReply, Reply, Room, RoomHost, STALE_CLAIM_WINS,
};

const ROOM: &str = "room";

/// Labels every passing batch must reach, with the minimum share of passing trials.
const COVER: [(&str, f64); 13] = [
    ("sticky-presence", 20.0),
    ("self-echo-suppressed", 20.0),
    ("stale-command-rejected", 5.0),
    ("hard-seek", 20.0),
    ("primary-claim", 20.0),
    ("backup-failover-claim", 0.5),
    ("stagger-wait", 5.0),
    ("ineligible-claim", 10.0),
    ("concurrent-claims", 0.5),
    ("stale-claim-refused", 0.5),
    ("atomic-swap", 10.0),
    ("chat-eviction", 1.0),
    ("reaction-expired", 20.0),
];

/// The creator the replies accepted for the rotation in progress.
#[derive(Clone, Debug, Serialize)]
pub struct Creator {
    generation: u64,
    room: String,
    rank: usize,
}

/// The optional oracle: only what replies and sent actions establish.
#[derive(Debug, Serialize)]
pub struct Oracle {
    present: [bool; 3],
    /// Every invited participant has been present at once.
    latched: bool,
    creator: Option<Creator>,
    /// The step the counter below belongs to, and how many create-room requests its
    /// claims sent: two in one step were planned concurrently against the same view.
    step: usize,
    requests: BTreeSet<String>,
}

pub struct WatchTogetherTest;

/// Short hops, plus jumps around the 8s leader failover stagger.
fn advance_gen() -> GenDesc {
    let ms = g::frequency([(1, g::int(1, 2_000)), (1, g::int(7_000, 9_000))]);
    g::object([("Advance", g::object([("ms", ms)]))])
}

fn command_gen() -> GenDesc {
    let op = g::frequency([
        (2, g::constant("Play")),
        (2, g::constant("Pause")),
        (
            1,
            g::object([("Seek", g::object([("position_ms", g::int(0, 120_000))]))]),
        ),
    ]);
    g::object([("Command", g::object([("peer", g::int(0, 2)), ("op", op)]))])
}

fn social_gen(kind: &str) -> GenDesc {
    g::object([(
        kind.to_owned(),
        g::object([("peer", g::int(0, 2)), ("id", g::int(0, 4))]),
    )])
}

fn decode_reply(reply: Value) -> Result<Reply, Failure> {
    serde_json::from_value(reply).map_err(|err| {
        Failure::assert(
            "reply-shape",
            format!("the room host replied with JSON that is not a room Reply: {err}"),
        )
    })
}

impl Test for WatchTogetherTest {
    type State = Oracle;
    type Action = Action;

    fn info(&self) -> TestInfo {
        TestInfo {
            id: "watch-together".into(),
            description: Some(
                "Three real mpx-core-rs peers: SyncPlay relay, sticky lobby, staggered leader claims, atomic swaps, social rings".into(),
            ),
            max_steps: Some(40),
            bug: Some(STALE_CLAIM_WINS.into()),
            services: None,
            hosts: vec![ROOM.into()],
            concurrency: Some(2),
            allow_pending: None,
            processes: None,
            cover: Some(
                COVER
                    .iter()
                    .map(|&(label, min_percent)| CoverRequirement {
                        label: label.into(),
                        min_percent,
                    })
                    .collect(),
            ),
        }
    }

    fn hosts(&self) -> Hosts {
        Hosts::new().host(ROOM, RoomHost)
    }

    fn state(&self) -> Oracle {
        Oracle {
            present: [true, false, false],
            latched: false,
            creator: None,
            step: 0,
            requests: BTreeSet::new(),
        }
    }

    /// The list keeps one shape in every state, so a shrunk or replayed step still names the
    /// same action; only the weights follow the room. Out-of-turn actions are host no-ops.
    fn choices(&self, w: &World<'_, Oracle>) -> Vec<Choice<Action>> {
        let room = w.app::<Room>(ROOM);
        let can_start = room.lobby.can_start_playback();
        let playing = matches!(room.rotation.phase(), RotationPhase::Playing { .. });
        let prepared = room.prepared_room().is_some();
        // While the next room is unclaimed, present peers race their staggered claims.
        let window = !playing && !prepared;
        let weight = |relevant: bool, high: u32| if relevant { high } else { 1 };

        let mut choices =
            vec![Choice::generated("advance", advance_gen()).weight(if window { 8 } else { 2 })];
        for (peer, p) in room.peers.iter().enumerate() {
            choices.push(
                Choice::exact(Action::Presence {
                    peer,
                    present: !p.present,
                })
                .weight(weight(!window, 2)),
            );
        }
        choices.push(
            Choice::generated("command", command_gen()).weight(weight(can_start && !window, 5)),
        );
        choices.push(
            Choice::exact(Action::DeliverAll).weight(weight(!room.fully_delivered() && !window, 3)),
        );
        for peer in 0..room.peers.len() {
            choices.push(
                Choice::exact(Action::Deliver { peer })
                    .weight(weight(room.pending(peer) && !window, 2)),
            );
        }
        choices.push(Choice::exact(Action::Trigger).weight(weight(playing && can_start, 2)));
        for (peer, p) in room.peers.iter().enumerate() {
            choices
                .push(Choice::exact(Action::Claim { peer }).weight(weight(window && p.present, 6)));
        }
        let land = if window { 4 } else { 2 };
        choices.push(Choice::exact(Action::Land).weight(weight(room.claims_in_flight(), land)));
        choices.push(Choice::exact(Action::Commit).weight(weight(prepared, 3)));
        choices.push(Choice::generated("chat", social_gen("Chat")));
        choices.push(Choice::generated("react", social_gen("React")));
        choices
    }

    fn act(&self, w: &mut World<'_, Oracle>, action: Action) -> Result<(), Failure> {
        if w.state.step != w.step {
            w.state.step = w.step;
            w.state.requests.clear();
        }
        if let Action::Presence { peer, present } = &action {
            let slot = w.state.present.get_mut(*peer).ok_or_else(|| {
                Failure::assert("peer-index", format!("presence for unknown peer {peer}"))
            })?;
            *slot = *present;
            w.state.latched |= w.state.present.iter().all(|&p| p);
        }
        w.send(ROOM, action);
        Ok(())
    }

    fn reply(&self, w: &mut World<'_, Oracle>, sent: &Sent, reply: Value) -> Result<(), Failure> {
        let action = sent.decode::<Action>()?;
        match decode_reply(reply)? {
            Reply::Presence {
                everyone_present,
                can_start,
            } => {
                expect_eq!("start-policy", can_start, everyone_present);
                if everyone_present && matches!(action, Action::Presence { present: false, .. }) {
                    w.emit("sticky-presence", ());
                }
            }
            Reply::Delivered { deliveries } => {
                for delivery in deliveries {
                    match delivery.reject_reason {
                        Some(RejectReason::SelfEcho) => w.emit("self-echo-suppressed", ()),
                        Some(RejectReason::StaleCommand) => w.emit("stale-command-rejected", ()),
                        None => w.emit(
                            match delivery.action.as_str() {
                                "none" => "in-sync",
                                "soft_nudge" => "soft-nudge",
                                "hard_seek" => "hard-seek",
                                other => other,
                            },
                            (),
                        ),
                    }
                }
            }
            Reply::Claim(claim) => match claim {
                ClaimReply::Requested { room, .. } => {
                    w.state.requests.insert(room);
                }
                ClaimReply::Waiting { .. } => w.emit("stagger-wait", ()),
                ClaimReply::Ineligible => w.emit("ineligible-claim", ()),
                ClaimReply::AlreadyPrepared | ClaimReply::NotPreparing => {}
            },
            Reply::Landed(landed) => match landed {
                LandReply::Accepted {
                    room,
                    rank,
                    generation,
                } => {
                    if let Some(first) = w.state.creator.as_ref()
                        && first.generation == generation
                    {
                        return Err(Failure::assert(
                            "one-creator-per-rotation",
                            format!(
                                "rotation {generation} accepted {room} (rank {rank}) after already accepting {} (rank {})",
                                first.room, first.rank
                            ),
                        ));
                    }
                    w.emit(
                        if rank == 0 {
                            "primary-claim"
                        } else {
                            "backup-failover-claim"
                        },
                        (),
                    );
                    w.state.creator = Some(Creator {
                        generation,
                        room,
                        rank,
                    });
                }
                LandReply::Superseded { .. } => w.emit("stale-claim-refused", ()),
                LandReply::Expired { .. } => w.emit("expired-claim-refused", ()),
                LandReply::Retried | LandReply::NothingInFlight => {}
            },
            Reply::Commit(CommitReply::Swapped { to_room, .. }) => {
                let creator = w.state.creator.take();
                expect_eq!("winning-room", Some(to_room), creator.map(|c| c.room));
                w.emit("atomic-swap", ());
            }
            Reply::Social { evicted: true, .. } => w.emit(
                if matches!(action, Action::Chat { .. }) {
                    "chat-eviction"
                } else {
                    "reaction-eviction"
                },
                (),
            ),
            Reply::Advanced { pruned, .. } if pruned > 0 => w.emit("reaction-expired", ()),
            Reply::Commit(CommitReply::NotReady)
            | Reply::Command { .. }
            | Reply::CommandRefused
            | Reply::Advanced { .. }
            | Reply::Triggered { .. }
            | Reply::Social { .. } => {}
        }
        Ok(())
    }

    fn check(&self, w: &World<'_, Oracle>) -> Result<(), Failure> {
        let room = w.app::<Room>(ROOM);
        expect_eq!(
            "sticky-lobby",
            room.lobby.everyone_present(),
            w.state.latched
        );
        expect_eq!(
            "lobby-start",
            room.lobby.can_start_playback(),
            w.state.latched
        );

        if room.fully_delivered() {
            let view = |i: usize| {
                let s = room.peers[i].player.snapshot();
                (
                    s.command_id,
                    s.paused,
                    s.position_ms,
                    s.last_sender_device_id,
                )
            };
            for peer in 1..room.peers.len() {
                expect_eq!("peer-convergence", view(peer), view(0));
            }
        }

        expect_eq!(
            "first-claim-wins",
            room.prepared_room(),
            w.state.creator.as_ref().map(|c| c.room.as_str())
        );

        let messages = room.social.messages();
        let unique: BTreeSet<&str> = messages.iter().map(|m| m.id.as_str()).collect();
        expect_eq!("chat-unique", unique.len(), messages.len());
        if let Some(stale) = room
            .social
            .reactions()
            .iter()
            .find(|r| r.expires_at_ms.is_some_and(|exp| exp <= room.now_ms))
        {
            return Err(Failure::assert(
                "reactions-pruned",
                format!(
                    "reaction {} expired at {:?} but is still shown at {}",
                    stale.id, stale.expires_at_ms, room.now_ms
                ),
            ));
        }

        if w.state.requests.len() >= 2 && w.state.step == w.step {
            w.collect("concurrent-claims");
        }
        for event in w.events().iter() {
            w.collect(event.name.clone());
        }
        Ok(())
    }
}
