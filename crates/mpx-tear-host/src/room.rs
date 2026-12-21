//! A three-peer Watch Together room built from real `mpx_core_rs` machines.
//!
//! The relay keeps one total order of broadcasts, like `syncplay.plex.tv`; each
//! peer drains it at its own pace. Leader claims are planned concurrently on
//! scoped threads against a read-only view of the room, then reach the relay in
//! the order tear drew them, so a raced round replays identically.

use mpx_core_rs::{
    Authority, LeaderCandidate, LobbyMachine, RejectReason, RotationError, RotationMachine,
    RotationPhase, SocialLog, SyncplayAction, SyncplayEvent, SyncplayMachine, elect_leader_order,
    evaluate_leader_claim, failover_delay_ms,
};
use mpx_protocol::{
    ChatMessage, DriftConfig, LobbyStartPolicy, ReactionEvent, RotationConfig, SyncplayState,
};
use std::collections::VecDeque;

use serde::{Deserialize, Serialize};
use tear_host::{Failure, Host, HostCtx, expect_eq, parallel_round};

/// The bug `--plant-bug` turns on.
pub const STALE_CLAIM_WINS: &str = "stale-claim-wins";
pub const CHAT_CAPACITY: usize = 3;
pub const REACTION_CAPACITY: usize = 3;
pub const REACTION_TTL_MS: u64 = 3_000;
const HOST_USER_ID: u64 = 1;

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum Op {
    Play,
    Pause,
    Seek { position_ms: u64 },
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum Action {
    /// A peer issues a local play, pause or seek, which it broadcasts through the relay.
    Command {
        peer: usize,
        op: Op,
    },
    /// One peer receives the next relayed broadcast it has not seen.
    Deliver {
        peer: usize,
    },
    /// Every peer drains the relay.
    DeliverAll,
    /// The room's clock moves forward; expired reactions are pruned.
    Advance {
        ms: u64,
    },
    /// A participant joins or leaves the lobby.
    Presence {
        peer: usize,
        present: bool,
    },
    /// The current episode nears its end and the room starts preparing the next one.
    Trigger,
    /// A peer that believes it is authorized sends its create-room request.
    Claim {
        peer: usize,
    },
    /// The oldest in-flight create-room request reaches the relay.
    Land,
    /// The room swaps atomically to the prepared room.
    Commit,
    Chat {
        peer: usize,
        id: u8,
    },
    React {
        peer: usize,
        id: u8,
    },
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Delivery {
    pub peer: usize,
    pub command_id: u64,
    pub accepted: bool,
    pub reject_reason: Option<RejectReason>,
    pub action: String,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum ClaimReply {
    /// The request is in flight to the relay.
    Requested {
        room: String,
        rank: usize,
    },
    /// An eligible creator whose staggered failover delay has not elapsed.
    Waiting {
        rank: usize,
    },
    Ineligible,
    AlreadyPrepared,
    NotPreparing,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum LandReply {
    Accepted {
        room: String,
        rank: usize,
        generation: u64,
    },
    /// Another creator's room reached the relay first; this request is stale.
    Superseded {
        room: String,
        winner: String,
    },
    /// A retried request for the room already prepared.
    Retried,
    /// The request belongs to a rotation that already finished.
    Expired {
        generation: u64,
    },
    NothingInFlight,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum CommitReply {
    Swapped {
        from_room: String,
        to_room: String,
        item_key: String,
    },
    NotReady,
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum Reply {
    Command {
        command_id: u64,
    },
    /// The peer is absent or the lobby has not started playback.
    CommandRefused,
    Delivered {
        deliveries: Vec<Delivery>,
    },
    Advanced {
        now_ms: u64,
        pruned: usize,
    },
    Presence {
        everyone_present: bool,
        can_start: bool,
    },
    Triggered {
        generation: Option<u64>,
    },
    Claim(ClaimReply),
    Landed(LandReply),
    Commit(CommitReply),
    Social {
        inserted: bool,
        evicted: bool,
    },
}

#[derive(Serialize)]
pub struct Snap {
    pub now_ms: u64,
    pub room_id: String,
    pub peers: Vec<SyncplayState>,
    pub present: Vec<bool>,
    pub relay_len: usize,
    pub claims_in_flight: usize,
}

#[derive(Clone, Debug)]
struct ClaimRequest {
    rank: usize,
    room: String,
    generation: u64,
}

#[derive(Clone, Debug)]
struct Relayed {
    from: usize,
    command_id: u64,
    paused: bool,
    position_ms: u64,
}

pub struct Peer {
    pub user_id: u64,
    pub device_id: &'static str,
    pub can_create_room: bool,
    pub present: bool,
    pub player: SyncplayMachine,
    cursor: usize,
}

pub struct Room {
    stale_claim_wins: bool,
    config: RotationConfig,
    pub now_ms: u64,
    pub peers: [Peer; 3],
    relay: Vec<Relayed>,
    in_flight: VecDeque<ClaimRequest>,
    pub lobby: LobbyMachine,
    pub rotation: RotationMachine,
    pub social: SocialLog,
    generation: u64,
    episode: u64,
}

/// What a round's concurrent phase decided for one action.
enum Plan {
    Claim(ClaimPlan),
    Apply(Action),
}

enum ClaimPlan {
    Authorized(ClaimRequest),
    Refused(ClaimReply),
}

impl Room {
    fn open(stale_claim_wins: bool) -> Self {
        let peer = |user_id, device_id, can_create_room| Peer {
            user_id,
            device_id,
            can_create_room,
            present: false,
            player: SyncplayMachine::new(device_id, 0, true, 0, 0, DriftConfig::default()),
            cursor: 0,
        };
        let mut room = Self {
            stale_claim_wins,
            config: RotationConfig::default(),
            now_ms: 0,
            peers: [
                peer(HOST_USER_ID, "a", true),
                peer(2, "b", true),
                peer(3, "c", false),
            ],
            relay: Vec::new(),
            in_flight: VecDeque::new(),
            lobby: LobbyMachine::new(LobbyStartPolicy::AllInvitedPresent, HOST_USER_ID, [1, 2, 3]),
            rotation: RotationMachine::new("room-0", "episode-0", 0, RotationConfig::default()),
            social: SocialLog::new(CHAT_CAPACITY, REACTION_CAPACITY),
            generation: 0,
            episode: 0,
        };
        room.peers[0].present = true;
        room.lobby.set_presence(HOST_USER_ID, true, 0);
        room
    }

    pub fn pending(&self, peer: usize) -> bool {
        self.peers
            .get(peer)
            .is_some_and(|p| p.cursor < self.relay.len())
    }

    pub fn claims_in_flight(&self) -> bool {
        !self.in_flight.is_empty()
    }

    pub fn fully_delivered(&self) -> bool {
        self.peers.iter().all(|p| p.cursor == self.relay.len())
    }

    pub fn room_id(&self) -> &str {
        match self.rotation.phase() {
            RotationPhase::Playing { room_id, .. } => room_id,
            RotationPhase::PreparingNext {
                current_room_id, ..
            } => current_room_id,
        }
    }

    pub fn prepared_room(&self) -> Option<&str> {
        match self.rotation.phase() {
            RotationPhase::PreparingNext { next_room_id, .. } => next_room_id.as_deref(),
            RotationPhase::Playing { .. } => None,
        }
    }

    fn peer(&self, peer: usize) -> Result<&Peer, Failure> {
        self.peers.get(peer).ok_or_else(|| bad_peer(peer))
    }

    fn peer_mut(&mut self, peer: usize) -> Result<&mut Peer, Failure> {
        self.peers.get_mut(peer).ok_or_else(|| bad_peer(peer))
    }

    fn candidates(&self) -> Vec<LeaderCandidate> {
        self.peers
            .iter()
            .map(|p| LeaderCandidate {
                plex_user_id: p.user_id,
                device_id: p.device_id.to_owned(),
                can_create_room: p.can_create_room,
                is_present: p.present,
            })
            .collect()
    }

    /// The read-only half of an action, safe to run concurrently with the round's others.
    fn plan(&self, action: Action) -> Result<Plan, Failure> {
        let Action::Claim { peer } = action else {
            return Ok(Plan::Apply(action));
        };
        let device_id = self.peer(peer)?.device_id;
        let RotationPhase::PreparingNext {
            triggered_at_ms,
            next_room_id,
            ..
        } = self.rotation.phase()
        else {
            return Ok(Plan::Claim(ClaimPlan::Refused(ClaimReply::NotPreparing)));
        };
        if next_room_id.is_some() {
            return Ok(Plan::Claim(ClaimPlan::Refused(ClaimReply::AlreadyPrepared)));
        }
        let candidates = self.candidates();
        let elapsed_ms = self.now_ms.saturating_sub(*triggered_at_ms);
        let plan = match evaluate_leader_claim(device_id, &candidates, elapsed_ms, &self.config) {
            Some(claim) => {
                expect_eq!(
                    "stagger-delay",
                    claim.delay_ms,
                    failover_delay_ms(claim.rank, &self.config)
                );
                if claim.delay_ms > elapsed_ms {
                    return Err(Failure::assert(
                        "stagger-respected",
                        format!(
                            "{device_id} was authorized at rank {} after {elapsed_ms}ms, before its {}ms failover delay",
                            claim.rank, claim.delay_ms
                        ),
                    ));
                }
                ClaimPlan::Authorized(ClaimRequest {
                    rank: claim.rank,
                    room: format!("{device_id}-r{}", self.generation),
                    generation: self.generation,
                })
            }
            None => match elect_leader_order(&candidates)
                .iter()
                .position(|c| c.device_id == device_id && c.can_create_room)
            {
                Some(rank) => ClaimPlan::Refused(ClaimReply::Waiting { rank }),
                None => ClaimPlan::Refused(ClaimReply::Ineligible),
            },
        };
        Ok(Plan::Claim(plan))
    }

    /// The ordered half of an action: what reaches the relay, in tear's order.
    fn apply(&mut self, plan: Plan) -> Result<Reply, Failure> {
        match plan {
            Plan::Claim(ClaimPlan::Refused(reply)) => Ok(Reply::Claim(reply)),
            Plan::Claim(ClaimPlan::Authorized(request)) => {
                let reply = ClaimReply::Requested {
                    room: request.room.clone(),
                    rank: request.rank,
                };
                self.in_flight.push_back(request);
                Ok(Reply::Claim(reply))
            }
            Plan::Apply(action) => self.apply_action(action),
        }
    }

    fn apply_action(&mut self, action: Action) -> Result<Reply, Failure> {
        match action {
            Action::Command { peer, op } => self.command(peer, op),
            Action::Deliver { peer } => {
                let deliveries = self.deliver_next(peer)?.into_iter().collect();
                Ok(Reply::Delivered { deliveries })
            }
            Action::DeliverAll => Ok(Reply::Delivered {
                deliveries: self.deliver_all()?,
            }),
            Action::Advance { ms } => {
                self.now_ms = self.now_ms.saturating_add(ms);
                let before = self.social.reactions().len();
                self.social.prune_expired_reactions(self.now_ms);
                Ok(Reply::Advanced {
                    now_ms: self.now_ms,
                    pruned: before - self.social.reactions().len(),
                })
            }
            Action::Presence { peer, present } => self.presence(peer, present),
            Action::Trigger => self.trigger(),
            Action::Claim { .. } => Err(Failure::assert(
                "claim-planned",
                "a claim reached the relay without being planned",
            )),
            Action::Land => Ok(Reply::Landed(self.land())),
            Action::Commit => self.commit(),
            Action::Chat { peer, id } => self.chat(peer, id),
            Action::React { peer, id } => self.react(peer, id),
        }
    }

    fn command(&mut self, peer: usize, op: Op) -> Result<Reply, Failure> {
        let now_ms = self.now_ms;
        let can_start = self.lobby.can_start_playback();
        let sender = self.peer_mut(peer)?;
        if !can_start || !sender.present {
            return Ok(Reply::CommandRefused);
        }
        let player = &mut sender.player;
        let projected = player.projected_position_ms(now_ms);
        let event = match op {
            Op::Play => SyncplayEvent::LocalPlay {
                now_ms,
                position_ms: projected,
            },
            Op::Pause => SyncplayEvent::LocalPause {
                now_ms,
                position_ms: projected,
            },
            Op::Seek { position_ms } => SyncplayEvent::LocalSeek {
                now_ms,
                position_ms,
            },
        };
        let before = player.snapshot().command_id;
        let SyncplayAction::Broadcast {
            command_id,
            paused,
            position_ms,
        } = player.apply(event).action
        else {
            return Err(Failure::assert(
                "local-broadcast",
                format!("peer {peer}'s local command produced no broadcast"),
            ));
        };
        expect_eq!("local-command-id", command_id, before.saturating_add(1));
        expect_eq!(
            "local-claims-authority",
            player.authority(),
            Authority::Claimed
        );
        self.relay.push(Relayed {
            from: peer,
            command_id,
            paused,
            position_ms,
        });
        Ok(Reply::Command { command_id })
    }

    fn deliver_next(&mut self, peer: usize) -> Result<Option<Delivery>, Failure> {
        let cursor = self.peer(peer)?.cursor;
        let Some(entry) = self.relay.get(cursor).cloned() else {
            return Ok(None);
        };
        let from_device_id = self.peer(entry.from)?.device_id.to_owned();
        let now_ms = self.now_ms;
        let target = self.peer_mut(peer)?;
        let before = target.player.snapshot().command_id;
        let out = target.player.apply(SyncplayEvent::RemoteState {
            now_ms,
            from_device_id,
            command_id: entry.command_id,
            paused: entry.paused,
            position_ms: entry.position_ms,
            local_position_ms: None,
        });
        target.cursor += 1;
        if out.command_id < before {
            return Err(Failure::mismatch(
                "command-id-monotonic",
                before,
                out.command_id,
            ));
        }
        if out.accepted {
            expect_eq!(
                "adopts-remote-state",
                (out.command_id, out.paused, out.position_ms),
                (entry.command_id, entry.paused, entry.position_ms)
            );
        }
        Ok(Some(Delivery {
            peer,
            command_id: entry.command_id,
            accepted: out.accepted,
            reject_reason: out.reject_reason,
            action: out.action.tag().to_owned(),
        }))
    }

    fn deliver_all(&mut self) -> Result<Vec<Delivery>, Failure> {
        let mut deliveries = Vec::new();
        for peer in 0..self.peers.len() {
            while let Some(delivery) = self.deliver_next(peer)? {
                deliveries.push(delivery);
            }
        }
        Ok(deliveries)
    }

    fn presence(&mut self, peer: usize, present: bool) -> Result<Reply, Failure> {
        let now_ms = self.now_ms;
        let was_ready = self.lobby.everyone_present();
        let target = self.peer_mut(peer)?;
        target.present = present;
        let user_id = target.user_id;
        self.lobby.set_presence(user_id, present, now_ms);
        if was_ready && !self.lobby.everyone_present() {
            return Err(Failure::assert(
                "sticky-presence",
                format!("user {user_id} toggling presence pulled a ready lobby backward"),
            ));
        }
        Ok(Reply::Presence {
            everyone_present: self.lobby.everyone_present(),
            can_start: self.lobby.can_start_playback(),
        })
    }

    fn trigger(&mut self) -> Result<Reply, Failure> {
        if !self.lobby.can_start_playback()
            || matches!(self.rotation.phase(), RotationPhase::PreparingNext { .. })
        {
            return Ok(Reply::Triggered { generation: None });
        }
        self.generation += 1;
        self.rotation
            .begin_preparing(format!("episode-{}", self.episode + 1), self.now_ms)
            .map_err(rotation_failure)?;
        Ok(Reply::Triggered {
            generation: Some(self.generation),
        })
    }

    /// The relay arbitrates one create-room request: first writer wins.
    fn land(&mut self) -> LandReply {
        let Some(ClaimRequest {
            rank,
            room,
            generation,
        }) = self.in_flight.pop_front()
        else {
            return LandReply::NothingInFlight;
        };
        let RotationPhase::PreparingNext { next_room_id, .. } = self.rotation.phase() else {
            return LandReply::Expired { generation };
        };
        if generation != self.generation {
            return LandReply::Expired { generation };
        }
        if let Some(winner) = next_room_id.clone() {
            if winner == room {
                return LandReply::Retried;
            }
            if !self.stale_claim_wins {
                return LandReply::Superseded { room, winner };
            }
        }
        // `attach_prepared_room` only fails outside PreparingNext or for the current room id,
        // both ruled out above; report it rather than accept a request that was not recorded.
        match self.rotation.attach_prepared_room(&room, self.now_ms) {
            Ok(()) => LandReply::Accepted {
                room,
                rank,
                generation,
            },
            Err(_) => LandReply::Expired { generation },
        }
    }

    fn commit(&mut self) -> Result<Reply, Failure> {
        if self.prepared_room().is_none() {
            return Ok(Reply::Commit(CommitReply::NotReady));
        }
        // The old room's relay drains before everyone moves to the new room.
        self.deliver_all()?;
        let swap = self
            .rotation
            .commit_atomic_swap(self.now_ms)
            .map_err(rotation_failure)?;
        self.episode += 1;
        let leader = self.peers[0].player.snapshot();
        let paused = leader.paused;
        let position_ms = self.peers[0].player.projected_position_ms(self.now_ms);
        for peer in &mut self.peers {
            peer.player = SyncplayMachine::new(
                peer.device_id,
                0,
                paused,
                position_ms,
                self.now_ms,
                DriftConfig::default(),
            );
            peer.cursor = 0;
        }
        self.relay.clear();
        Ok(Reply::Commit(CommitReply::Swapped {
            from_room: swap.from_room_id,
            to_room: swap.to_room_id,
            item_key: swap.to_item_key,
        }))
    }

    fn chat(&mut self, peer: usize, id: u8) -> Result<Reply, Failure> {
        let user_id = self.peer(peer)?.user_id;
        let id = format!("m{id}");
        let before: Vec<String> = self
            .social
            .messages()
            .iter()
            .map(|m| m.id.clone())
            .collect();
        let inserted = self.social.push_chat(ChatMessage {
            id: id.clone(),
            user_id,
            author: format!("user-{user_id}"),
            body: "hello".into(),
            sent_at_ms: self.now_ms,
        });
        let after: Vec<String> = self
            .social
            .messages()
            .iter()
            .map(|m| m.id.clone())
            .collect();
        let evicted = check_ring("chat", CHAT_CAPACITY, &id, &before, inserted, &after)?;
        Ok(Reply::Social { inserted, evicted })
    }

    fn react(&mut self, peer: usize, id: u8) -> Result<Reply, Failure> {
        let user_id = self.peer(peer)?.user_id;
        let id = format!("r{id}");
        let before: Vec<String> = self
            .social
            .reactions()
            .iter()
            .map(|r| r.id.clone())
            .collect();
        let inserted = self.social.push_reaction(ReactionEvent {
            id: id.clone(),
            user_id,
            emoji: "+1".into(),
            sent_at_ms: self.now_ms,
            expires_at_ms: Some(self.now_ms + REACTION_TTL_MS),
        });
        let after: Vec<String> = self
            .social
            .reactions()
            .iter()
            .map(|r| r.id.clone())
            .collect();
        let evicted = check_ring(
            "reaction",
            REACTION_CAPACITY,
            &id,
            &before,
            inserted,
            &after,
        )?;
        Ok(Reply::Social { inserted, evicted })
    }
}

/// Checks one bounded, deduplicated ring insert; returns whether the oldest entry was evicted.
fn check_ring(
    ring: &str,
    capacity: usize,
    id: &str,
    before: &[String],
    inserted: bool,
    after: &[String],
) -> Result<bool, Failure> {
    let duplicate = before.iter().any(|existing| existing == id);
    expect_eq!(&format!("{ring}-dedup"), inserted, !duplicate);
    let evicted = inserted && before.len() == capacity;
    let expected_len = if inserted && !evicted {
        before.len() + 1
    } else {
        before.len()
    };
    expect_eq!(&format!("{ring}-bounded"), after.len(), expected_len);
    if inserted {
        expect_eq!(
            &format!("{ring}-appends"),
            after.last().map(String::as_str),
            Some(id)
        );
        let kept = &before[usize::from(evicted)..];
        expect_eq!(
            &format!("{ring}-evicts-oldest"),
            &after[..after.len() - 1],
            kept
        );
    }
    Ok(evicted)
}

fn bad_peer(peer: usize) -> Failure {
    Failure::assert(
        "peer-index",
        format!("peer {peer} is not in the room (0..3)"),
    )
}

fn rotation_failure(error: RotationError) -> Failure {
    Failure::assert("rotation", error.to_string())
}

pub struct RoomHost;

impl Host for RoomHost {
    type App = Room;
    type Action = Action;
    type Reply = Reply;
    type Snap = Snap;

    fn open(&self, ctx: &HostCtx) -> Result<Room, Failure> {
        let room = Room::open(ctx.bug.as_deref() == Some(STALE_CLAIM_WINS));
        expect_eq!("waits-for-guests", room.lobby.can_start_playback(), false);
        Ok(room)
    }

    fn act(&self, room: &mut Room, action: Action, _ctx: &HostCtx) -> Result<Reply, Failure> {
        let plan = room.plan(action)?;
        room.apply(plan)
    }

    /// Peers plan concurrently against the same view of the room (two backups can both
    /// see no prepared room), then their requests reach the relay in tear's order.
    fn round(
        &self,
        room: &mut Room,
        actions: Vec<Action>,
        _ctx: &HostCtx,
    ) -> Result<Vec<Reply>, Failure> {
        let plans = parallel_round(room, actions, Room::plan)?;
        plans.into_iter().map(|plan| room.apply(plan)).collect()
    }

    fn observe(&self, room: &Room, _ctx: &HostCtx) -> Option<Snap> {
        Some(Snap {
            now_ms: room.now_ms,
            room_id: room.room_id().to_owned(),
            peers: room.peers.iter().map(|p| p.player.snapshot()).collect(),
            present: room.peers.iter().map(|p| p.present).collect(),
            relay_len: room.relay.len(),
            claims_in_flight: room.in_flight.len(),
        })
    }
}
