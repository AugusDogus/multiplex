//! Going on to the next episode with everybody in the room. A room's item never changes, so the next
//! episode gets a room of its own. `mpx_core_rs::succession` has the rules that all apps share; here
//! is when this app follows them. Plex is asked on another thread: the room plays on meanwhile.
use super::{Notify, Update, Worker};
use crate::{
    net::{Error, Result, Room, Session, now_ms},
    playback::TransportState,
    state::media_item_title,
    syncplay_ws::Syncplay,
};
use mpx_core_rs::{
    RoomListing,
    succession::{self, Arrival, NextRooms, Seated, Why},
};
use std::{
    collections::HashMap,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
        mpsc::{self, Receiver, TryRecvError},
    },
    thread,
    time::{Duration, Instant},
};

/// How long after its end a room takes along a player that never got there.
const STUCK_MS: u64 = 3_000;

/// What the card that offers the next episode is doing.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) enum Card {
    #[default]
    Offered,
    /// This viewer stays, and is not taken along.
    Dismissed,
    /// The room of the next episode is on its way.
    Opening,
}

/// How the room goes on, as the viewer sees it.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub(crate) struct NextEpisode {
    pub card: Card,
    /// The others went on while this viewer was not in the player.
    pub have_gone: bool,
}

impl From<&Room> for RoomListing {
    fn from(room: &Room) -> Self {
        Self {
            id: room.id.clone(),
            created_by: room.created_by,
            starts_at: room.starts_at,
            source_uri: room.source_uri.clone(),
            users: room.users.iter().map(|user| user.id).collect(),
        }
    }
}

/// The room of the next episode, with this seat taken.
struct Found {
    seat: Syncplay,
    left_out: Vec<u64>,
    awaited: Vec<String>,
}

enum Halt {
    CalledOff,
    Failed(Error),
}

/// Plex, asked by [`succession::open`].
struct Plex {
    session: Session,
    current: String,
    /// Who was in the current room when this seat last heard.
    members: Vec<u64>,
    title: String,
    key: String,
    seen: HashMap<String, Room>,
    called_off: Arc<AtomicBool>,
}

impl Plex {
    fn see(&mut self, room: Room) -> RoomListing {
        let listing = RoomListing::from(&room);
        self.seen.insert(room.id.clone(), room);
        listing
    }
}

impl NextRooms for Plex {
    type Error = Halt;
    fn wait(&mut self, ms: u64) -> std::result::Result<(), Halt> {
        let until = Instant::now() + Duration::from_millis(ms);
        while !self.called_off.load(Ordering::Acquire) {
            let left = until.saturating_duration_since(Instant::now());
            if left.is_zero() {
                return Ok(());
            }
            thread::sleep(left.min(Duration::from_millis(50)));
        }
        Err(Halt::CalledOff)
    }
    fn list(&mut self) -> std::result::Result<Vec<RoomListing>, Halt> {
        let rooms = self.session.rooms().map_err(Halt::Failed)?;
        Ok(rooms.into_iter().map(|room| self.see(room)).collect())
    }
    fn members(&mut self) -> Vec<u64> {
        match self.session.room(&self.current) {
            Ok(room) => room.users.iter().map(|user| user.id).collect(),
            Err(_) => self.members.clone(),
        }
    }
    fn friends(&mut self) -> std::result::Result<Vec<u64>, Halt> {
        let friends = self.session.friends().map_err(Halt::Failed)?;
        Ok(friends.iter().map(|friend| friend.id).collect())
    }
    fn make(&mut self, users: &[u64]) -> std::result::Result<RoomListing, Halt> {
        // The viewer closed the player while others were asked.
        self.wait(0)?;
        let room = self.session.create(&self.title, &self.key, users);
        room.map(|room| self.see(room)).map_err(Halt::Failed)
    }
    fn is_refusal(error: &Halt) -> bool {
        matches!(error, Halt::Failed(Error::Status(_, 400..=499))
            if !matches!(error, Halt::Failed(Error::Status(_, 401 | 429))))
    }
    fn leave(&mut self, id: &str) {
        // Plex ends a room nobody is in any more. Until then it only stays in a list.
        let _ = self.session.leave(id);
    }
}

fn open(mut plex: Plex, from: &Seated, why: Why) -> std::result::Result<Found, Halt> {
    let source = plex.session.source(&plex.key);
    let opened = succession::open(&mut plex, from, &source, why)?;
    let room = plex.seen.remove(&opened.room.id);
    let room = room.ok_or(Halt::Failed(Error::RoomGone))?;
    Ok(Found {
        seat: Syncplay::connect(&plex.session, room).map_err(Halt::Failed)?,
        left_out: opened.left_out,
        awaited: from.awaited(),
    })
}

/// A room being opened. Dropping it calls it off.
struct Opening {
    answer: Receiver<std::result::Result<Found, Halt>>,
    called_off: Arc<AtomicBool>,
}
impl Drop for Opening {
    fn drop(&mut self) {
        self.called_off.store(true, Ordering::Release);
    }
}

/// One room's way to its next episode.
#[derive(Default)]
pub(super) struct GoingOn {
    /// Whether the player is on screen. Whoever closed it is not taken along.
    watching: bool,
    shown: NextEpisode,
    /// Whether the end of this episode has been acted on.
    has_ended: bool,
    opening: Option<Opening>,
    /// Whether the others have a room already, once the look is over.
    look: Option<Receiver<bool>>,
    looked: Option<Instant>,
    /// How many sat here at the last look. One less can mean that they go on.
    seated: Option<usize>,
    /// Everybody comes from the episode before, and one of them starts the room.
    arrival: Option<Arrival>,
}

impl GoingOn {
    /// Another room, whose player is on screen as before.
    fn anew(&self, arrival: Option<Arrival>) -> Self {
        Self {
            watching: self.watching,
            arrival,
            ..Self::default()
        }
    }
}

impl Worker {
    pub(super) fn in_new_room(&mut self) {
        self.going = self.going.anew(None);
    }

    fn show_next(&mut self, change: impl FnOnce(&mut NextEpisode)) {
        let before = self.going.shown;
        change(&mut self.going.shown);
        if self.going.shown != before {
            (self.send)(Update::NextEpisode(self.going.shown));
        }
    }

    /// Tells whether the player is on screen. Closing it calls off what is on its way.
    pub(super) fn watching(&mut self, watching: bool) {
        self.going.watching = watching;
        self.going.look = None;
        self.going.looked = None;
        self.going.seated = None;
        if !watching && self.going.opening.take().is_some() {
            self.show_next(|next| next.card = Card::Offered);
        }
    }

    pub(super) fn dismiss_next(&mut self) {
        if self.going.opening.is_none() {
            self.show_next(|next| next.card = Card::Dismissed);
        }
    }

    fn plex(&self, called_off: Arc<AtomicBool>) -> Option<(Plex, Seated)> {
        let from = self.room.as_ref()?.seated();
        let next = self.details.next.as_deref()?;
        let plex = Plex {
            session: self.session.clone(),
            current: from.room.id.clone(),
            members: from.room.users.clone(),
            title: media_item_title(next),
            key: next.key().to_owned(),
            seen: HashMap::new(),
            called_off,
        };
        Some((plex, from))
    }

    /// Takes this seat to the room of the next episode, which is found or made.
    pub(super) fn go_on(&mut self, why: Why) -> Result<()> {
        if self.going.opening.is_some() {
            return Ok(());
        }
        let called_off = Arc::new(AtomicBool::new(false));
        let (plex, from) = self.plex(called_off.clone()).ok_or(Error::Media)?;
        let (send, answer) = mpsc::channel();
        thread::spawn(move || {
            // Nobody waits for it any more when the room was left.
            let _ = send.send(open(plex, &from, why));
        });
        self.going.look = None;
        self.going.opening = Some(Opening { answer, called_off });
        self.show_next(|next| next.card = Card::Opening);
        Ok(())
    }

    /// Looks whether the others have gone on, without holding up the player.
    fn look_for_others(&mut self) {
        let Some((mut plex, from)) = self.plex(Arc::default()) else {
            return;
        };
        let (send, answer) = mpsc::channel();
        thread::spawn(move || {
            let source = plex.session.source(&plex.key);
            // A look that fails is made up for by the next one, and by the end of the episode.
            if let Ok(found) = succession::look(&mut plex, &from, &source) {
                let _ = send.send(found.is_some());
            }
        });
        self.going.look = Some(answer);
        self.going.looked = Some(Instant::now());
    }

    /// Whether the room has played on past the end of a player that never got there.
    fn has_run_over(&self, duration_ms: u64) -> bool {
        self.room.as_ref().is_some_and(|room| {
            let clock = &room.state.syncplay;
            room.has_started()
                && !clock.snapshot().paused
                && clock.projected_position_ms(now_ms()) > duration_ms + STUCK_MS
        })
    }

    /// Goes on when it is time to. To be called often while there is a room.
    pub(super) fn follow_room(&mut self) {
        self.arrive();
        let answer = self.going.opening.as_ref().map(|o| o.answer.try_recv());
        match answer {
            Some(Ok(Ok(found))) => return self.move_on(found),
            Some(Ok(Err(Halt::Failed(error)))) => self.stay(&error),
            Some(Ok(Err(Halt::CalledOff)) | Err(TryRecvError::Disconnected)) => {
                self.stay(&Error::RoomGone);
            }
            Some(Err(TryRecvError::Empty)) => return,
            None => {}
        }
        let Some(tel) = self.player.as_ref().map(|player| player.telemetry()) else {
            return;
        };
        if self.details.next.is_none() || tel.duration_ms == 0 {
            return;
        }
        let others_went = self.going.look.as_ref().map(Receiver::try_recv);
        if !matches!(others_went, None | Some(Err(TryRecvError::Empty))) {
            self.going.look = None;
        }
        if !self.going.watching {
            if let Some(Ok(have_gone)) = others_went {
                self.show_next(|next| next.have_gone = have_gone);
            }
            let seated = self.room.as_ref().map(|room| room.state.connections.len());
            if self.going.look.is_none() && self.going.seated != seated {
                self.going.seated = seated;
                self.look_for_others();
            }
            return;
        }
        let is_over = tel.state == TransportState::Idle || self.has_run_over(tel.duration_ms);
        if !is_over {
            self.going.has_ended = false;
        }
        let is_offered = self.auto_play
            && self.going.shown.card == Card::Offered
            && (is_over || self.details.offers_next(&tel));
        if !is_offered {
            return;
        }
        // Somebody can go on while the credits roll. Whoever is offered the same goes with them.
        if (is_over && !self.going.has_ended) || matches!(others_went, Some(Ok(true))) {
            self.going.has_ended = is_over;
            if let Err(error) = self.go_on(Why::Due) {
                self.stay(&error);
            }
            return;
        }
        let is_due = self
            .going
            .looked
            .is_none_or(|at| at.elapsed() >= Duration::from_millis(succession::LOOK_MS));
        let has_company = self
            .room
            .as_ref()
            .is_some_and(|room| !room.seated().awaited().is_empty());
        if self.going.look.is_none() && is_due && has_company {
            self.look_for_others();
        }
    }

    /// The next episode did not open. The room of this one still works.
    fn stay(&mut self, error: &Error) {
        self.going.opening = None;
        self.show_next(|next| next.card = Card::Offered);
        (self.send)(Update::Status(format!(
            "The next episode did not open for the room. {error} You are still in this one. Press Play Now to try again."
        )));
    }

    fn move_on(&mut self, found: Found) {
        self.going.opening = None;
        let Found {
            mut seat,
            left_out,
            awaited,
        } = found;
        let Some(next) = self.details.next.clone() else {
            return;
        };
        let before = self.room.take();
        let chase = std::mem::take(&mut self.chase);
        self.chase.opens(now_ms());
        seat.state.arriving = true;
        if let Err(error) = self.load(&next, Some(&mut seat)) {
            if self.player.is_some() {
                (self.room, self.chase) = (before, chase);
                return self.stay(&error);
            }
            self.room = before;
            self.detach_room();
            return (self.send)(Update::Status(format!(
                "{error} The others are in the room of the next episode. It is in your list."
            )));
        }
        self.going = self.going.anew(Some(Arrival::new(awaited)));
        // What the update says of the new room comes after its player.
        (self.send)(Update::Room(Box::new(seat.state.clone())));
        self.room = Some(seat);
        if let Some(before) = before {
            let names = before.state.participants.iter();
            let names: Vec<_> = names
                .filter(|seat| left_out.contains(&seat.plex_user_id))
                .map(|seat| seat.display_name.as_str())
                .collect();
            if !names.is_empty() {
                (self.send)(Update::Status(format!(
                    "{} could not be invited to this episode, because Plex did not let you. Somebody who is friends with them on Plex has to start it for them.",
                    names.join(" and ")
                )));
            }
            leave_behind(&self.session, before, self.send.clone());
        }
    }

    /// Starts the room of the next episode once everybody had time to come, if it is this seat's turn.
    fn arrive(&mut self) {
        let (Some(arrival), Some(room)) = (&mut self.going.arrival, &self.room) else {
            return;
        };
        if !room.connected() {
            return;
        }
        let (seats, own) = room.seats();
        if arrival.starts(now_ms(), &seats, own, room.host(), room.has_started())
            && let Err(error) = self.handle(super::Command::Pause(false))
        {
            (self.send)(Update::Status(error.to_string()));
        }
    }
}

/// Everybody takes only themselves out of the room they come from, after they have moved.
fn leave_behind(session: &Session, room: Syncplay, send: Notify) {
    let session = session.clone();
    thread::spawn(move || {
        let id = room.state.room_id.clone();
        drop(room);
        if let Err(error) = session.leave(&id) {
            send(Update::Status(format!(
                "The room of the last episode is still in your list. {error}"
            )));
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        live::{
            Command,
            tests::{TestResult, films, plex as server, with_fixture},
        },
        net::Client,
    };

    fn until(worker: &mut Worker, what: &str, holds: impl Fn(&Worker) -> bool) -> TestResult {
        let began = Instant::now();
        while !holds(worker) {
            worker.follow_room();
            if began.elapsed() > Duration::from_secs(5) {
                return Err(what.into());
            }
            thread::sleep(Duration::from_millis(10));
        }
        Ok(())
    }

    #[test]
    fn a_failure_leaves_everybody_in_a_room_that_works() -> TestResult {
        with_fixture(|worker, fixture| {
            let room = worker.session.room("room-1")?;
            worker.room = Some(Syncplay::connect(&worker.session, room)?);
            let [next, _] = films(worker)?;
            worker.details.next = Some(Box::new(next));
            // Plex lists rooms, and then does not make one.
            let origin = server(|method, path| match (method, path) {
                ("GET", "/rooms") => Some((200, serde_json::json!({"rooms":[]}))),
                (_, "/rooms" | "/rooms/room-1") => Some((500, serde_json::json!({}))),
                _ => None,
            })?;
            let own = worker.session.clone();
            worker.session = Client::new(Some(&origin))?.connect_with_token("account")?;
            worker.handle(Command::Next)?;
            assert_eq!(worker.going.shown.card, Card::Opening);
            until(worker, "no answer", |w| w.going.opening.is_none())?;
            assert_eq!(worker.going.shown.card, Card::Offered);
            assert!(worker.room.is_some() && worker.player.is_some());
            let said =
                |u| matches!(u, Update::Status(s) if s.contains("You are still in this one"));
            assert!(fixture.updates.try_iter().any(said));
            worker.session = own;
            Ok(())
        })
    }

    #[test]
    fn closing_the_player_calls_off_what_is_on_its_way() -> TestResult {
        with_fixture(|worker, _| {
            let room = worker.session.room("room-1")?;
            worker.room = Some(Syncplay::connect(&worker.session, room)?);
            let [next, _] = films(worker)?;
            worker.details.next = Some(Box::new(next));
            worker.watching(true);
            let (answers, answer) = mpsc::channel();
            let called_off = Arc::new(AtomicBool::new(false));
            worker.going.opening = Some(Opening {
                answer,
                called_off: called_off.clone(),
            });
            worker.watching(false);
            assert!(called_off.load(Ordering::Acquire));
            assert!(
                answers.send(Err(Halt::CalledOff)).is_err(),
                "still waited for"
            );
            Ok(())
        })
    }

    #[test]
    fn only_a_no_to_what_was_asked_is_a_refusal() {
        let refused =
            |status| Plex::is_refusal(&Halt::Failed(Error::Status("/rooms".into(), status)));
        assert!([400, 403, 422].into_iter().all(refused));
        assert!(![401, 429, 500, 503].into_iter().any(refused));
        assert!(!Plex::is_refusal(&Halt::Failed(Error::Transport(
            "/rooms".into()
        ))));
        assert!(!Plex::is_refusal(&Halt::CalledOff));
    }
}
