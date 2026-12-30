//! Plays every case of `spec/conformance/succession.vectors.json`.
use mpx_core_rs::SeatName;
use mpx_core_rs::succession::{
    self, Arrival, NextRooms, RoomListing, Seat, Seated, Why, is_complete, next_room, open, turn,
};
use serde::Deserialize;

type TestResult = Result<(), Box<dyn std::error::Error>>;

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Spec {
    times: Times,
    seat_vectors: Vec<SeatCase>,
    turn_vectors: Vec<TurnCase>,
    next_room_vectors: Vec<RoomCase>,
    complete_vectors: Vec<CompleteCase>,
    open_vectors: Vec<OpenCase>,
    start_vectors: Vec<StartCase>,
}
#[derive(Debug, PartialEq, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Times {
    look_ms: u64,
    turn_ms: u64,
    settle_ms: u64,
    come_ms: u64,
    grace_ms: u64,
    start_ms: u64,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct SeatCase {
    id: String,
    seat: String,
    goes_on: bool,
    account: Option<u64>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct TurnCase {
    id: String,
    seats: Vec<String>,
    host_id: Option<u64>,
    order: Vec<String>,
}
#[derive(Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Listed {
    id: String,
    created_by: Option<u64>,
    starts_at: Option<f64>,
    source_uri: String,
    users: Vec<u64>,
}
impl From<Listed> for RoomListing {
    fn from(room: Listed) -> Self {
        Self {
            id: room.id,
            created_by: room.created_by,
            starts_at: room.starts_at,
            source_uri: room.source_uri,
            users: room.users,
        }
    }
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct RoomCase {
    id: String,
    own_id: u64,
    current: Listed,
    source_uri: String,
    rooms: Vec<Listed>,
    first: Option<String>,
    twins: Vec<String>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct SeatHere {
    name: String,
    is_ready: Option<bool>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct CompleteCase {
    id: String,
    own: String,
    seats: Vec<SeatHere>,
    awaited: Vec<String>,
    is_complete: bool,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct OpenCase {
    id: String,
    own: String,
    seats: Vec<String>,
    host_id: u64,
    members: Vec<u64>,
    friends: Vec<u64>,
    refuses_others: bool,
    why: String,
    listed: Vec<ListedAt>,
    expect: Expected,
}
#[derive(Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
struct ListedAt {
    at_ms: u64,
    room: Listed,
}
#[derive(Debug, PartialEq, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Expected {
    looks_at_ms: Vec<u64>,
    makes: Vec<Made>,
    takes: String,
    leaves: Vec<String>,
    done_at_ms: u64,
}
#[derive(Debug, PartialEq, Deserialize)]
#[serde(rename_all = "camelCase")]
struct Made {
    at_ms: u64,
    users: Vec<u64>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct StartCase {
    id: String,
    own: String,
    host_id: u64,
    awaited: Vec<String>,
    events: Vec<Event>,
    starts_at_ms: Option<u64>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Event {
    at_ms: u64,
    seats: Option<Vec<SeatHere>>,
    #[serde(default)]
    has_started: bool,
}

fn spec() -> Result<Spec, Box<dyn std::error::Error>> {
    let path = concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../spec/conformance/succession.vectors.json"
    );
    Ok(serde_json::from_str(&std::fs::read_to_string(path)?)?)
}

fn seats(from: &[SeatHere]) -> Vec<Seat> {
    let seat = |seat: &SeatHere| Seat {
        name: seat.name.clone(),
        is_ready: seat.is_ready == Some(true),
    };
    from.iter().map(seat).collect()
}

const NEXT: &str = "server://pms/com.plexapp.plugins.library/library/metadata/204";

/// Plex, on a clock that only waiting moves.
struct Script<'a> {
    case: &'a OpenCase,
    account: u64,
    now_ms: u64,
    mine: Option<RoomListing>,
    seen: Expected,
}

impl NextRooms for Script<'_> {
    type Error = &'static str;
    fn wait(&mut self, ms: u64) -> Result<(), Self::Error> {
        self.now_ms += ms;
        Ok(())
    }
    fn list(&mut self) -> Result<Vec<RoomListing>, Self::Error> {
        self.seen.looks_at_ms.push(self.now_ms);
        let listed = self.case.listed.iter().filter(|l| l.at_ms <= self.now_ms);
        let others = listed.map(|listed| listed.room.clone().into());
        Ok(others.chain(self.mine.clone()).collect())
    }
    fn members(&mut self) -> Vec<u64> {
        self.case.members.clone()
    }
    fn friends(&mut self) -> Result<Vec<u64>, Self::Error> {
        Ok(self.case.friends.clone())
    }
    fn make(&mut self, users: &[u64]) -> Result<RoomListing, Self::Error> {
        self.seen.makes.push(Made {
            at_ms: self.now_ms,
            users: users.to_vec(),
        });
        if self.case.refuses_others && users.iter().any(|u| !self.case.friends.contains(u)) {
            return Err("refused");
        }
        let mine = RoomListing {
            id: "mine".into(),
            created_by: Some(self.account),
            starts_at: Some(1_000.0),
            source_uri: NEXT.into(),
            users: [&[self.account], users].concat(),
        };
        self.mine = Some(mine.clone());
        Ok(mine)
    }
    fn is_refusal(error: &Self::Error) -> bool {
        *error == "refused"
    }
    fn leave(&mut self, id: &str) {
        self.seen.leaves.push(id.into());
    }
}

#[test]
fn every_seat_works_out_the_same() -> TestResult {
    let spec = spec()?;
    let ours = Times {
        look_ms: succession::LOOK_MS,
        turn_ms: succession::TURN_MS,
        settle_ms: succession::SETTLE_MS,
        come_ms: succession::COME_MS,
        grace_ms: succession::GRACE_MS,
        start_ms: succession::START_MS,
    };
    assert_eq!(spec.times, ours);
    assert!(!spec.seat_vectors.is_empty() && !spec.turn_vectors.is_empty());
    assert!(!spec.next_room_vectors.is_empty() && !spec.complete_vectors.is_empty());
    for case in spec.seat_vectors {
        assert_eq!(SeatName::goes_on(&case.seat), case.goes_on, "{}", case.id);
        let account = SeatName::read(&case.seat).map(|seat| seat.account);
        assert_eq!(account, case.account, "{}", case.id);
    }
    for mut case in spec.turn_vectors {
        for _ in 0..2 {
            for (at, own) in case.order.iter().enumerate() {
                assert_eq!(
                    turn(&case.seats, own, case.host_id),
                    at as u64,
                    "{}",
                    case.id
                );
            }
            case.seats.reverse();
        }
        let going = case.seats.iter().filter(|name| SeatName::goes_on(name));
        assert_eq!(going.count(), case.order.len(), "{}", case.id);
    }
    for case in spec.next_room_vectors {
        let rooms: Vec<RoomListing> = case.rooms.into_iter().map(Into::into).collect();
        let current = case.current.into();
        let (first, twins) = next_room(&rooms, &current, &case.source_uri, case.own_id);
        assert_eq!(
            first.map(|room| &room.id),
            case.first.as_ref(),
            "{}",
            case.id
        );
        let twins: Vec<_> = twins.iter().map(|room| &room.id).collect();
        assert_eq!(twins, case.twins.iter().collect::<Vec<_>>(), "{}", case.id);
    }
    for case in spec.complete_vectors {
        let complete = is_complete(&seats(&case.seats), &case.own, &case.awaited);
        assert_eq!(complete, case.is_complete, "{}", case.id);
    }
    Ok(())
}

#[test]
fn the_room_is_made_by_whose_turn_it_is() -> TestResult {
    let cases = spec()?.open_vectors;
    assert!(!cases.is_empty());
    for case in cases {
        let account = SeatName::read(&case.own).ok_or("no account")?.account;
        let mut plex = Script {
            case: &case,
            account,
            now_ms: 0,
            mine: None,
            seen: Expected {
                looks_at_ms: vec![],
                makes: vec![],
                takes: String::new(),
                leaves: vec![],
                done_at_ms: 0,
            },
        };
        let from = Seated {
            room: RoomListing {
                id: "now".into(),
                created_by: Some(case.host_id),
                starts_at: Some(900.0),
                source_uri: "server://pms/library/metadata/203".into(),
                users: case.members.clone(),
            },
            names: case.seats.clone(),
            own: case.own.clone(),
            account,
        };
        let why = match case.why.as_str() {
            "Asked" => Why::Asked,
            _ => Why::Due,
        };
        let opened = open(&mut plex, &from, NEXT, why)?;
        plex.seen.takes = opened.room.id;
        plex.seen.done_at_ms = plex.now_ms;
        assert_eq!(plex.seen, case.expect, "{}", case.id);
        let refused = case.refuses_others && case.expect.takes == "mine";
        let missing = |user: &&u64| !case.friends.contains(user) && **user != account;
        let left_out: Vec<_> = case.members.iter().filter(missing).copied().collect();
        assert_eq!(
            opened.left_out,
            if refused { left_out } else { vec![] },
            "{}",
            case.id
        );
    }
    Ok(())
}

#[test]
fn the_room_is_started_by_whose_turn_it_is() -> TestResult {
    const STEP_MS: u64 = 50;
    let cases = spec()?.start_vectors;
    assert!(!cases.is_empty());
    for case in cases {
        let mut arrival = Arrival::new(case.awaited);
        let (mut here, mut has_started, mut starts) = (vec![], false, vec![]);
        for now_ms in (0..60_000).step_by(STEP_MS as usize) {
            for event in case.events.iter().filter(|event| event.at_ms == now_ms) {
                if let Some(now_here) = &event.seats {
                    here = seats(now_here);
                }
                has_started |= event.has_started;
            }
            if arrival.starts(now_ms, &here, &case.own, Some(case.host_id), has_started) {
                starts.push(now_ms);
            }
        }
        let expected: Vec<_> = case.starts_at_ms.into_iter().collect();
        assert_eq!(starts, expected, "{}", case.id);
    }
    Ok(())
}
