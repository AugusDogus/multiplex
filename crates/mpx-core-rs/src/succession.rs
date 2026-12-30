//! Going on to the next episode together, by the rules in `spec/conformance/README.md` that every
//! app shares. A room's item never changes, so the next episode needs a room of its own. Every seat
//! works out by itself, from what all of them see, who makes it and who starts it.
use crate::SeatName;
use std::collections::BTreeSet;

/// Between two looks at the list of rooms.
pub const LOOK_MS: u64 = 1_500;
/// How long each seat gives the one before it to make the room.
pub const TURN_MS: u64 = 2_500;
/// How long a room that another seat makes at the same moment can take to be listed.
pub const SETTLE_MS: u64 = 1_000;
/// How long the first one ready waits for others to come, who may stay behind on purpose.
pub const COME_MS: u64 = 2_500;
/// How long it then waits for those who came to load.
pub const GRACE_MS: u64 = 5_000;
/// How long each seat gives the one before it to start the room.
pub const START_MS: u64 = 2_000;

/// A room as Plex lists it.
#[derive(Debug, Clone, PartialEq)]
pub struct RoomListing {
    pub id: String,
    pub created_by: Option<u64>,
    /// In seconds.
    pub starts_at: Option<f64>,
    pub source_uri: String,
    pub users: Vec<u64>,
}

impl RoomListing {
    /// Who made the room.
    #[must_use]
    pub fn host(&self) -> Option<u64> {
        self.created_by.or_else(|| self.users.first().copied())
    }

    /// By age, and within one second by id: the same for every seat that looks.
    fn age(&self, other: &Self) -> std::cmp::Ordering {
        let at = |room: &Self| room.starts_at.unwrap_or_default();
        let by_time = at(self).total_cmp(&at(other));
        by_time.then_with(|| self.id.cmp(&other.id))
    }
}

/// The server and key of `server://<machine>/com.plexapp.plugins.library/library/metadata/1`, whose
/// middle part can be missing.
fn source(uri: &str) -> Option<(&str, &str)> {
    let rest = uri.strip_prefix("server://")?;
    let (machine, key) = rest.split_at(rest.find('/')?);
    let library = key.strip_prefix("/com.plexapp.plugins.library");
    let key = library.filter(|key| key.starts_with('/')).unwrap_or(key);
    let is_path = key.len() > 1 && !key[1..].starts_with(['/', '\\']);
    (!machine.is_empty() && is_path).then_some((machine, key))
}

/// The other seats that go on by themselves.
fn others<'a>(names: &'a [String], own: &'a str) -> impl Iterator<Item = &'a String> {
    names
        .iter()
        .filter(move |name| *name != own && SeatName::goes_on(name))
}

/// When it is this seat's turn to act for all: 0 is first, and whoever comes later only steps in for
/// one that did not.
#[must_use]
pub fn turn(names: &[String], own: &str, host: Option<u64>) -> u64 {
    let rank = |name: &str| {
        let account = SeatName::read(name).map(|seat| seat.account);
        account.is_none() || account != host
    };
    let mine = (rank(own), own);
    others(names, own)
        .filter(|name| (rank(name), name.as_str()) < mine)
        .count() as u64
}

/// The room in which the people of `current` go on with `source_uri`, and those made twice, which
/// everybody leaves.
#[must_use]
pub fn next_room<'a>(
    rooms: &'a [RoomListing],
    current: &RoomListing,
    source_uri: &str,
    own: u64,
) -> (Option<&'a RoomListing>, Vec<&'a RoomListing>) {
    let known: BTreeSet<_> = [Some(own), current.host()]
        .into_iter()
        .flatten()
        .chain(current.users.iter().copied())
        .collect();
    let is_theirs = |room: &RoomListing| room.host().is_some_and(|host| known.contains(&host));
    let is_newer = |room: &RoomListing| match (room.starts_at, current.starts_at) {
        (Some(at), Some(since)) => at >= since,
        _ => true,
    };
    let wanted = source(source_uri);
    let mut found: Vec<_> = rooms
        .iter()
        .filter(|room| room.id != current.id && is_newer(room))
        .filter(|room| wanted.is_some() && source(&room.source_uri) == wanted)
        .collect();
    found.sort_by(|a, b| a.age(b));
    // Whoever was invited after this seat opened the room is not known here, but makes rooms too.
    let first = found.iter().find(|room| is_theirs(room)).or(found.first());
    let first = first.copied();
    found.retain(|room| Some(&room.id) != first.map(|first| &first.id) && is_theirs(room));
    (first, found)
}

/// What opening the next room needs from Plex.
pub trait NextRooms {
    type Error;
    /// Fails when the viewer has called it off meanwhile.
    fn wait(&mut self, ms: u64) -> Result<(), Self::Error>;
    fn list(&mut self) -> Result<Vec<RoomListing>, Self::Error>;
    /// Everybody in the current room by now.
    fn members(&mut self) -> Vec<u64>;
    fn friends(&mut self) -> Result<Vec<u64>, Self::Error>;
    fn make(&mut self, users: &[u64]) -> Result<RoomListing, Self::Error>;
    /// Whether Plex understood and said no, rather than did not answer.
    fn is_refusal(error: &Self::Error) -> bool;
    /// Takes this viewer out of a room. One that stays in a list for a while is no failure.
    fn leave(&mut self, id: &str);
}

/// What a seat goes on from.
#[derive(Debug, Clone)]
pub struct Seated {
    pub room: RoomListing,
    pub names: Vec<String>,
    /// This seat's name in the room.
    pub own: String,
    pub account: u64,
}

impl Seated {
    /// The seats that were here too, and go on by themselves.
    #[must_use]
    pub fn awaited(&self) -> Vec<String> {
        others(&self.names, &self.own).cloned().collect()
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Why {
    /// The viewer pressed Play Now, or follows the others later.
    Asked,
    /// The episode ended, or somebody else went on.
    Due,
}

/// The room for the next episode, and who of the old one could not be invited.
#[derive(Debug, Clone, PartialEq)]
pub struct Opened {
    pub room: RoomListing,
    pub left_out: Vec<u64>,
}

/// Looks for the room of `source_uri`, and leaves those made twice.
pub fn look<R: NextRooms>(
    plex: &mut R,
    from: &Seated,
    source_uri: &str,
) -> Result<Option<RoomListing>, R::Error> {
    let rooms = plex.list()?;
    let (first, twins) = next_room(&rooms, &from.room, source_uri, from.account);
    for twin in twins {
        plex.leave(&twin.id);
    }
    Ok(first.cloned())
}

/// Finds the room for `source_uri`, or makes it when it is this seat's turn. Blocks until then.
pub fn open<R: NextRooms>(
    plex: &mut R,
    from: &Seated,
    source_uri: &str,
    why: Why,
) -> Result<Opened, R::Error> {
    let others = others(&from.names, &from.own).count() as u64;
    let turn = match why {
        Why::Asked => 0,
        Why::Due => turn(&from.names, &from.own, from.room.host()),
    };
    let found = match look_for(plex, from, source_uri, turn)? {
        Some(room) => Some(room),
        // The last look also finds the room of an earlier try whose answer got lost.
        None => look(plex, from, source_uri)?,
    };
    if let Some(room) = found {
        let room = if others > 1 {
            settle(plex, from, source_uri, room)?
        } else {
            room
        };
        return Ok(Opened {
            room,
            left_out: vec![],
        });
    }
    let mut members = plex.members();
    members.retain(|user| *user != from.account);
    let (made, left_out) = match make(plex, &members, &members) {
        Ok(made) => made,
        Err(refused) if R::is_refusal(&refused) => {
            // Not everybody here has to be a friend of this viewer's. Another seat may be allowed to.
            if let Some(room) = look_for(plex, from, source_uri, others)? {
                return Ok(Opened {
                    room,
                    left_out: vec![],
                });
            }
            let Ok(friends) = plex.friends() else {
                return Err(refused);
            };
            let allowed: Vec<_> = members
                .iter()
                .copied()
                .filter(|user| friends.contains(user))
                .collect();
            make(plex, &allowed, &members)?
        }
        Err(error) => return Err(error),
    };
    if others == 0 {
        return Ok(Opened {
            room: made,
            left_out,
        });
    }
    let room = settle(plex, from, source_uri, made.clone())?;
    // Another seat's room was made by its own friends, and says so there.
    let left_out = if room.id == made.id { left_out } else { vec![] };
    Ok(Opened { room, left_out })
}

fn make<R: NextRooms>(
    plex: &mut R,
    users: &[u64],
    members: &[u64],
) -> Result<(RoomListing, Vec<u64>), R::Error> {
    let room = plex.make(users)?;
    let missing = members.iter().filter(|user| !room.users.contains(user));
    let missing = missing.copied().collect();
    Ok((room, missing))
}

/// Looks for as long as `turns` last. A look that fails is made up for by the next one.
fn look_for<R: NextRooms>(
    plex: &mut R,
    from: &Seated,
    source_uri: &str,
    turns: u64,
) -> Result<Option<RoomListing>, R::Error> {
    let mut left = turns * TURN_MS;
    while left > 0 {
        if let Ok(Some(room)) = look(plex, from, source_uri) {
            return Ok(Some(room));
        }
        plex.wait(left.min(LOOK_MS))?;
        left = left.saturating_sub(LOOK_MS);
    }
    Ok(None)
}

/// `found`, or the one that another seat made at the same moment and everybody takes.
fn settle<R: NextRooms>(
    plex: &mut R,
    from: &Seated,
    source_uri: &str,
    found: RoomListing,
) -> Result<RoomListing, R::Error> {
    plex.wait(SETTLE_MS)?;
    Ok(look(plex, from, source_uri).ok().flatten().unwrap_or(found))
}

/// Somebody in a room, and whether their player can play.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Seat {
    pub name: String,
    pub is_ready: bool,
}

/// Whether everybody who was `awaited` sits here, and all who go on by themselves can play.
#[must_use]
pub fn is_complete(seats: &[Seat], own: &str, awaited: &[String]) -> bool {
    let is_other = |seat: &&Seat| seat.name != own && SeatName::goes_on(&seat.name);
    let here: Vec<_> = seats.iter().filter(is_other).collect();
    let came = |name: &String| {
        here.iter()
            .any(|seat| SeatName::bare(&seat.name) == SeatName::bare(name))
    };
    here.iter().all(|seat| seat.is_ready) && awaited.iter().all(came)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Step {
    /// This player loads.
    Loading,
    /// The others are on their way, since then.
    Coming(u64),
    /// Those who came load, since then.
    Grace(u64),
    /// A seat before this one can start the room until then.
    Turn(u64),
    Over,
}

/// Everybody arrives in the room of the next episode, and one seat starts it.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Arrival {
    awaited: Vec<String>,
    step: Step,
}

impl Arrival {
    #[must_use]
    pub fn new(awaited: Vec<String>) -> Self {
        Self {
            awaited,
            step: Step::Loading,
        }
    }

    /// Whether this seat starts the room now, which it says once. To be asked often.
    pub fn starts(
        &mut self,
        now_ms: u64,
        seats: &[Seat],
        own: &str,
        host: Option<u64>,
        has_started: bool,
    ) -> bool {
        if has_started {
            self.step = Step::Over;
        }
        loop {
            let waited = |since: u64, ms: u64| now_ms.saturating_sub(since) >= ms;
            self.step = match self.step {
                Step::Loading if seats.iter().any(|seat| seat.name == own && seat.is_ready) => {
                    Step::Coming(now_ms)
                }
                Step::Coming(since)
                    if waited(since, COME_MS) || is_complete(seats, own, &self.awaited) =>
                {
                    Step::Grace(now_ms)
                }
                Step::Grace(since) if waited(since, GRACE_MS) || is_complete(seats, own, &[]) => {
                    let names: Vec<_> = seats.iter().map(|seat| seat.name.clone()).collect();
                    Step::Turn(now_ms + turn(&names, own, host) * START_MS)
                }
                Step::Turn(until) if now_ms >= until => {
                    self.step = Step::Over;
                    return true;
                }
                Step::Loading | Step::Coming(_) | Step::Grace(_) | Step::Turn(_) | Step::Over => {
                    return false;
                }
            };
        }
    }
}
