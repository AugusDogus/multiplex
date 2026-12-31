//! Watch Together: entering a room, keeping the player in step with it, and leaving.
use super::{Command, Update, Worker, chase::Chase};
use crate::{
    net::{Error, Result, Room, room_rating_key},
    playback::{PlaybackBackend, PlaybackError, PlaybackTelemetry, TransportState},
    state::{RoomPhase, WatchTogetherState, media_item_title},
    syncplay_ws::Syncplay,
};
use mpx_core_rs::SyncplayAction;
use mpx_protocol::MediaItem;
use std::time::{Duration, Instant};

/// How long a new room may take to let its first seat in.
const SEAT_PATIENCE: Duration = Duration::from_secs(5);

fn nudge_deadline(now: Instant, drift_ms: i64, playback_rate: f64) -> Option<Instant> {
    let delta = (playback_rate - 1.0).abs();
    if !playback_rate.is_finite() || playback_rate <= 0.0 || delta <= 1e-6 {
        return None;
    }
    let seconds = drift_ms.unsigned_abs() as f64 / 1000.0 / delta;
    now.checked_add(Duration::try_from_secs_f64(seconds).ok()?)
}

pub(super) fn correct(
    player: &mut (impl PlaybackBackend + ?Sized),
    action: &SyncplayAction,
) -> std::result::Result<Option<Instant>, PlaybackError> {
    match action {
        SyncplayAction::HardSeek {
            target_position_ms,
            paused,
        } => {
            // The room's clock runs on past the end; a finished video stays finished.
            let now = player.telemetry();
            let end = now.duration_ms.saturating_sub(500);
            if !*paused && end > 0 && *target_position_ms >= end && now.position_ms >= end {
                return Ok(None);
            }
            player.nudge(1.0)?;
            player.seek_ms(*target_position_ms)?;
            if *paused {
                player.pause()?
            } else {
                player.play()?
            }
        }
        SyncplayAction::SoftNudge {
            playback_rate,
            drift_ms,
        } => {
            let rate = if playback_rate.is_finite() && *playback_rate > 0. {
                playback_rate.clamp(0.97, 1.03)
            } else {
                1.
            };
            let deadline = nudge_deadline(Instant::now(), *drift_ms, rate);
            player.nudge(if deadline.is_some() { rate } else { 1.0 })?;
            return Ok(deadline);
        }
        SyncplayAction::None => player.nudge(1.0)?,
        SyncplayAction::Broadcast { .. } => {}
    }
    Ok(None)
}

impl Worker {
    pub(super) fn report_readiness(&mut self, ready: bool) {
        if self
            .room
            .as_ref()
            .is_some_and(|room| room.needs_ready(ready))
            && let Err(error) = self.handle(Command::Ready(ready))
        {
            // The next socket poll handles reconnection. A failed write must not close the room.
            (self.send)(Update::Status(error.to_string()));
        }
    }

    pub(super) fn local_playback_ready(&mut self, tel: &PlaybackTelemetry, now: Instant) -> bool {
        let connected = self.room.as_ref().is_some_and(Syncplay::connected);
        if self.is_still() {
            self.last_progress = None;
            return false;
        }
        // A picture held for the room could go on at any moment.
        if self.chase.is_holding() {
            self.last_progress = None;
            return connected;
        }
        let buffered = connected
            && self
                .player
                .as_ref()
                .is_some_and(|player| player.playback_ready());
        if !buffered || tel.state != TransportState::Playing {
            self.last_progress = None;
            return buffered && tel.state == TransportState::Paused;
        }
        // A stalled decoder can stop delivering frames without a buffering event.
        // External mpv exposes the playhead instead of a frame counter.
        let progress = if tel.presented_frames > 0 {
            tel.presented_frames
        } else {
            tel.position_ms
        };
        if let Some((previous, since)) = self.last_progress
            && previous == progress
        {
            return now.duration_since(since) < Duration::from_secs(1);
        }
        self.last_progress = Some((progress, now));
        true
    }

    pub(super) fn enter(&mut self, room: Room) -> Result<()> {
        // The room may be on a server that has not answered yet.
        while self.session.room_source(&room.source_uri).is_err()
            && let Ok((_, server)) = self.late.recv()
        {
            self.add_server(server);
        }
        let (index, key) = self.session.room_source(&room.source_uri)?;
        if self.session.servers[index].endpoint.machine_identifier
            != self.session.endpoint.machine_identifier
        {
            self.install(self.session.switched(index)?, false, None)?;
        }
        let item = self
            .catalog
            .shelves
            .iter()
            .flat_map(|s| &s.items)
            .find(|item| item.key() == key)
            .cloned()
            .map_or_else(|| self.session.library_item(key), Ok)?;
        if !matches!(item, MediaItem::Movie(_) | MediaItem::Tv(_)) {
            return Err(Error::Media);
        }
        let mut room = Syncplay::connect(&self.session, room)?;
        self.picked_quality = None;
        self.chase = Chase::default();
        self.chase.opens(crate::net::now_ms());
        self.load(&item, Some(&mut room))?;
        self.room = Some(room);
        self.in_new_room();
        Ok(())
    }

    /// Makes a room of a title and goes into it, with `enter`. One that cannot be used is taken back.
    pub(super) fn make_room(
        &mut self,
        item: &MediaItem,
        users: &[u64],
        enter: impl FnOnce(&mut Self, Room) -> Result<()>,
    ) -> Result<()> {
        let title = media_item_title(item);
        let room = self.session.create(&title, item.key(), users)?;
        let id = room.id.clone();
        enter(self, room).inspect_err(|_| {
            if let Err(cleanup) = self.session.leave(&id) {
                (self.send)(Update::Status(format!(
                    "Could not close the new room. {cleanup}"
                )));
            }
        })
    }

    /// Whether this title is in the player now, and its stream there.
    pub(super) fn is_playing(&self, item: &MediaItem) -> bool {
        self.player.is_some() && self.playing_key == item.key() && !self.has_stopped()
    }

    /// Takes the first seat in a room made of what plays, and tells the room where that is. The
    /// player goes on as it is: nothing is loaded again, and no lobby shows.
    pub(super) fn go_on_in(&mut self, room: Room) -> Result<()> {
        let mut room = Syncplay::connect(&self.session, room)?;
        room.wait_for_seat(SEAT_PATIENCE)?;
        let tel = self.sample_player()?;
        if tel.state == TransportState::Idle {
            return Err(Error::Media);
        }
        let paused = tel.state == TransportState::Paused;
        room.control(tel.position_ms, Some(paused))?;
        room.state.phase = RoomPhase::Started;
        self.chase = Chase::default();
        self.reset_rate = None;
        self.held_rate = None;
        // The room sets the speed.
        if tel.playback_rate != 1.0 {
            let player = self.player.as_mut().ok_or(Error::Media)?;
            player.set_rate(1.0)?;
            self.chase.sent(crate::net::now_ms());
        }
        self.queue.clear();
        self.show_queue();
        self.last_progress = None;
        self.room = Some(room);
        self.in_new_room();
        Ok(())
    }

    /// Handles an error from the room's socket. Returns whether the room is connecting again.
    pub(super) fn room_failed(&mut self, error: Error) -> bool {
        // The socket is fine. One message is lost, not the room.
        if matches!(error, Error::Frame) {
            (self.send)(Update::Status(error.to_string()));
            return false;
        }
        // Try once on transport loss. A peer that repeatedly closes
        // during the handshake must not trap the worker in a retry loop.
        let error = if matches!(error, Error::Socket)
            && self
                .last_reconnect
                .is_none_or(|at| at.elapsed() >= Duration::from_secs(30))
        {
            self.last_reconnect = Some(Instant::now());
            match self.reconnect_room() {
                Ok(()) => return true,
                Err(error) => error,
            }
        } else {
            error
        };
        self.stop();
        (self.send)(Update::Status(error.to_string()));
        false
    }

    fn reconnect_room(&mut self) -> Result<()> {
        let previous = self.room.as_ref().ok_or(Error::Socket)?;
        let mut connecting = previous.state.clone();
        // A room that is already playing keeps its player on screen, not its lobby.
        connecting.phase = if connecting.phase == RoomPhase::Started {
            RoomPhase::Reconnecting
        } else {
            RoomPhase::Connecting
        };
        (self.send)(Update::Room(Box::new(connecting)));
        let room = self.session.join(&previous.state.room_id)?;
        if room_rating_key(&room.source_uri, &self.session.endpoint.machine_identifier)?
            != self.playing_key
        {
            return Err(Error::Media);
        }
        let mut fresh = Syncplay::connect(&self.session, room)?;
        fresh.state.arriving = previous.state.arriving;
        if previous.state.phase == RoomPhase::Started {
            fresh.state.phase = RoomPhase::Reconnecting;
        }
        // Match the fresh machine's paused state until the first room replay.
        if let Some(player) = &mut self.player {
            self.chase.end(player.as_mut())?;
            player.pause()?;
            player.nudge(1.0)?;
        }
        self.reset_rate = None;
        self.last_progress = None;
        self.room = Some(fresh);
        Ok(())
    }

    /// Hangs up. The seat can be taken again.
    pub(super) fn detach_room(&mut self) {
        if self.room.take().is_some() {
            self.last_progress = None;
            self.in_new_room();
            (self.send)(Update::Room(Box::new(WatchTogetherState::empty("", &[]))));
        }
    }

    pub(super) fn room_mut(&mut self) -> Result<&mut Syncplay> {
        self.room.as_mut().ok_or(Error::Socket)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        in_window::{InWindowPlayer, LivePlayer},
        live::{
            support,
            tests::{Preroll, TestResult, async_transcode, films, with_direct_play, with_fixture},
        },
        net::Client,
        playback::SeekTarget,
    };
    use mpx_core_rs::SyncplayEvent;
    use mpx_protocol::MediaKind;
    use std::{
        sync::{
            Arc,
            mpsc::{self},
        },
        thread,
    };

    #[test]
    fn a_room_that_ended_says_so() -> TestResult {
        let origin = crate::live::tests::plex(|_, path| {
            path.starts_with("/rooms/")
                .then(|| (404, serde_json::json!({})))
        })?;
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let error = session.join("gone").err().ok_or("it opened")?;
        assert!(matches!(error, Error::RoomGone));
        assert!(!error.to_string().contains("404"));
        Ok(())
    }

    #[test]
    fn whoever_is_out_of_a_room_already_has_left_it() -> TestResult {
        let origin = crate::live::tests::plex(|method, path| {
            let status = path.strip_prefix("/rooms/")?.parse().ok()?;
            (method == "DELETE").then(|| (status, serde_json::json!({})))
        })?;
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        for status in ["204", "403", "404"] {
            session.leave(status)?;
        }
        assert!(matches!(session.leave("500"), Err(Error::Status(_, 500))));
        Ok(())
    }

    /// All of a request. With a part of it unread, the connection would be reset as it closes, and
    /// the answer lost.
    fn request(stream: &mut std::net::TcpStream) -> std::io::Result<String> {
        use std::io::{BufRead, BufReader, Read};
        let mut reader = BufReader::new(stream);
        let mut head = String::new();
        while !head.ends_with("\r\n\r\n") && reader.read_line(&mut head)? > 0 {}
        let lower = head.to_ascii_lowercase();
        let length = lower
            .lines()
            .find_map(|line| line.strip_prefix("content-length:")?.trim().parse().ok());
        reader.read_exact(&mut vec![0; length.unwrap_or(0)])?;
        Ok(head)
    }

    /// Rooms alone: what was asked of them and what the seat in one said. With `lets_in` false, a
    /// room is made that nobody can take a seat in.
    fn rooms(lets_in: bool) -> std::io::Result<(String, mpsc::Receiver<String>)> {
        use std::io::Write;
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let (tell, told) = mpsc::channel();
        let seat = |stream: std::net::TcpStream, tell: mpsc::Sender<String>| -> TestResult {
            let mut peer = tungstenite::accept(stream)?;
            let hello = peer.read()?;
            peer.send(hello)?;
            // A new room stands at its beginning, and says so to everybody who comes in.
            let state = serde_json::json!({"State":{"commandId":0,
                "playstate":{"paused":true,"position":0.0,"doSeek":false,"setBy":null}}});
            peer.send(tungstenite::Message::text(state.to_string()))?;
            loop {
                tell.send(peer.read()?.into_text()?.to_string())?;
            }
        };
        thread::spawn(move || -> std::io::Result<()> {
            for stream in listener.incoming() {
                let mut stream = stream?;
                let mut start = [0; 7];
                stream.peek(&mut start)?;
                if start.starts_with(b"GET /ws") {
                    let tell = tell.clone();
                    if lets_in {
                        thread::spawn(move || seat(stream, tell).map_err(|e| e.to_string()));
                    }
                    continue;
                }
                let head = request(&mut stream)?;
                let line: Vec<_> = head.split(' ').take(2).collect();
                let _ = tell.send(line.join(" "));
                let body = serde_json::json!({"id":"new","title":"First Light",
                    "users":[{"id":1,"title":"Viewer 1"}]});
                let body = body.to_string();
                let length = body.len();
                write!(
                    stream,
                    "HTTP/1.1 200 OK\r\nContent-Length: {length}\r\nConnection: close\r\n\r\n{body}"
                )?;
            }
            Ok(())
        });
        Ok((origin, told))
    }

    #[test]
    fn what_plays_goes_on_in_its_new_room() -> TestResult {
        for paused in [false, true] {
            with_fixture(|worker, fixture| {
                let [film, next] = films(worker)?;
                worker.queue.push_back(next);
                let player = worker.player.as_mut().ok_or("player")?;
                player.seek_ms(40_000)?;
                player.set_rate(1.5)?;
                if paused {
                    player.pause()?;
                } else {
                    player.play()?;
                }
                let stream = player.telemetry().media_key;
                let (origin, told) = rooms(true)?;
                let own = worker.session.clone();
                worker.session = own.with_rooms_at(&origin);
                let made = worker.handle(Command::Create(Box::new(film), vec![2]));
                worker.session = own;
                made?;

                let room = &worker.room.as_ref().ok_or("room")?.state;
                assert_eq!(room.phase, RoomPhase::Started, "no lobby");
                let clock = room.syncplay.snapshot();
                assert_eq!((clock.position_ms, clock.paused), (40_000, paused));
                assert_eq!(told.recv()?, "POST /rooms");
                let said = std::iter::from_fn(|| told.recv_timeout(Duration::from_secs(3)).ok());
                let state = said
                    .filter_map(|line| serde_json::from_str::<serde_json::Value>(&line).ok())
                    .find(|frame| frame["State"]["ignoringOnTheFly"]["client"] == 1)
                    .ok_or("the room was not told")?;
                let place = &state["State"]["playstate"];
                assert_eq!(place["position"], 40.0);
                assert_eq!(place["paused"], paused);

                let tel = worker.player.as_ref().ok_or("player")?.telemetry();
                assert_eq!((tel.media_key, tel.position_ms), (stream, 40_000));
                assert_eq!(tel.state == TransportState::Paused, paused);
                assert_eq!(tel.playback_rate, 1.0, "the room sets the speed");
                assert!(worker.queue.is_empty());
                let opened = |u| matches!(u, Update::Details(..) | Update::Stopped);
                assert!(!fixture.updates.try_iter().any(opened));
                Ok(())
            })?;
        }
        Ok(())
    }

    /// What the room hears first of these two: where it is taken, or that this seat is ready.
    fn next_word(told: &mpsc::Receiver<String>) -> Option<serde_json::Value> {
        std::iter::from_fn(|| told.recv_timeout(Duration::from_millis(500)).ok())
            .filter_map(|line| serde_json::from_str::<serde_json::Value>(&line).ok())
            .find(|frame| {
                frame["State"]["playstate"]["doSeek"] == true || frame["Set"]["ready"].is_object()
            })
    }

    /// A minute ago the server went away in a room at 0:40, and now it is back.
    #[test]
    fn a_room_goes_back_only_to_what_nobody_saw() -> TestResult {
        for (bob, goes_back) in [
            (Some(false), true),
            // He has a server of his own, or Plex's own app, or has not said anything.
            (Some(true), false),
            (None, false),
        ] {
            with_fixture(|worker, fixture| {
                let preroll = async_transcode(worker, fixture)?;
                let [film, _] = films(worker)?;
                worker.player.as_mut().ok_or("player")?.seek_ms(40_000)?;
                let (origin, told) = rooms(true)?;
                let own = worker.session.clone();
                worker.session = own.with_rooms_at(&origin);
                let made = worker.handle(Command::Create(Box::new(film), vec![2]));
                worker.session = own;
                made?;
                worker.tick()?;
                let ready =
                    |is_ready: bool| serde_json::json!({"Set":{"ready":{"isReady":is_ready}}});
                assert_eq!(next_word(&told), Some(ready(true)));

                worker.break_off(&Error::Transport("stream".into()));
                assert_eq!(next_word(&told), Some(ready(false)));
                let now_ms = crate::net::now_ms();
                let room = worker.room_mut()?;
                room.state.syncplay.apply(SyncplayEvent::RemoteState {
                    now_ms: now_ms - 60_000,
                    from_device_id: "bob".into(),
                    command_id: 9,
                    paused: false,
                    position_ms: 40_000,
                    local_position_ms: None,
                });
                for (name, is_ready) in [("alice", Some(false)), ("bob", bob)] {
                    let user_id = 1;
                    let seat = crate::state::Connection { user_id, is_ready };
                    room.state.connections.insert(name.into(), seat);
                }
                room.look(now_ms - 60_000);
                room.look(now_ms);

                worker.go_on_by_itself(true);
                let at = |worker: &Worker| -> TestResult<u64> {
                    let player = worker.player.as_ref().ok_or("player")?;
                    Ok(player.telemetry().position_ms)
                };
                let opened_at = at(worker)?;
                if goes_back {
                    assert_eq!(opened_at, 40_000);
                } else {
                    assert!((100_000..103_000).contains(&opened_at), "{opened_at}");
                }
                // It loads, and then the first picture stands: neither is a picture that runs.
                worker.tick()?;
                preroll.set(Preroll::Ready);
                worker.tick()?;
                assert!(worker.is_still());
                assert_eq!(next_word(&told), None, "nobody has a picture yet");

                worker.player.as_mut().ok_or("player")?.play()?;
                worker.tick()?;
                assert!(!worker.is_still());
                if goes_back {
                    let word = next_word(&told).ok_or("the room was not told")?;
                    assert_eq!(word["State"]["playstate"]["position"], 40.0);
                    assert_eq!(word["State"]["playstate"]["paused"], false);
                }
                assert_eq!(next_word(&told), Some(ready(true)));
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn a_new_room_that_cannot_be_used_is_taken_back_and_the_film_goes_on() -> TestResult {
        with_fixture(|worker, fixture| {
            let [film, _] = films(worker)?;
            let player = worker.player.as_mut().ok_or("player")?;
            player.seek_ms(40_000)?;
            player.play()?;
            let (origin, told) = rooms(false)?;
            let own = worker.session.clone();
            worker.session = own.with_rooms_at(&origin);
            let made = worker.handle(Command::Create(Box::new(film), vec![]));
            worker.session = own;
            let said = made.err().ok_or("it was made")?.to_string();
            assert_eq!(
                said,
                "The room was not made. Plex did not answer. Check your connection, then try again."
            );
            assert!(worker.room.is_none());
            let asked: Vec<_> = told.try_iter().collect();
            assert_eq!(asked, ["POST /rooms", "DELETE /rooms/new"]);
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(
                (tel.position_ms, tel.state),
                (40_000, TransportState::Playing)
            );
            let gone = |u| matches!(u, Update::Stopped | Update::Room(_));
            assert!(!fixture.updates.try_iter().any(gone));
            Ok(())
        })
    }

    #[test]
    fn a_frame_nobody_can_read_does_not_end_the_room() -> TestResult {
        with_fixture(|worker, fixture| {
            let room = worker.session.room("room-1")?;
            worker.room = Some(Syncplay::connect(&worker.session, room)?);
            assert!(!worker.room_failed(Error::Frame));
            assert!(worker.room.is_some());
            assert!(worker.player.is_some());
            let told = Error::Frame.to_string();
            let mut updates = fixture.updates.try_iter();
            assert!(updates.any(|u| matches!(u, Update::Status(status) if status == told)));
            Ok(())
        })
    }

    #[test]
    fn a_guest_starts_the_room_from_its_place_even_while_the_player_opens() -> TestResult {
        for lost in [false, true] {
            with_fixture(|worker, fixture| {
                let preroll = async_transcode(worker, fixture)?;
                preroll.set(Preroll::Loading);
                let mut room = Syncplay::connect(&worker.session, worker.session.room("room-1")?)?;
                // The room lists somebody else first, and they are not ready.
                room.state.local_user_id = 2;
                assert!(!room.state.is_host());
                room.state.phase = RoomPhase::Lobby;
                worker.room = Some(room);
                let early = worker.handle(Command::Pause(false));
                assert!(matches!(early, Err(Error::Lobby)), "the room said nothing");

                let clock = &mut worker.room_mut()?.state.syncplay;
                clock.apply(SyncplayEvent::RemoteState {
                    now_ms: 0,
                    from_device_id: "server".into(),
                    command_id: 0,
                    paused: true,
                    position_ms: 40_000,
                    local_position_ms: None,
                });
                let skipped = worker.handle(Command::Seek(SeekTarget::Absolute(9_000)));
                assert!(matches!(skipped, Err(Error::Lobby)));
                if lost {
                    worker.break_off(&Error::Transport("/".into()));
                }
                worker.handle(Command::Pause(false))?;
                let room = &worker.room_mut()?.state;
                let clock = room.syncplay.snapshot();
                assert_eq!((clock.position_ms, clock.paused), (40_000, false));
                assert_eq!(room.phase, RoomPhase::Started);
                assert!(!worker.has_stopped());
                let tel = worker.player.as_ref().ok_or("player")?.telemetry();
                assert_eq!(tel.state, TransportState::Playing);
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn a_room_waits_for_its_server_and_the_ui_hears_of_every_late_one() -> TestResult {
        with_fixture(|worker, fixture| {
            let late = |id: &str| {
                let mut server = worker.session.servers[0].clone();
                server.endpoint.machine_identifier = id.into();
                // Nothing listens here, so entering the room stops once its server is chosen.
                server.endpoint.connection.uri = "http://127.0.0.1:1".into();
                Some(server)
            };
            let (found, servers) = mpsc::channel();
            for answer in [(1, None), (2, late("cabin")), (3, late("lodge"))] {
                found.send(answer)?;
            }
            worker.late = servers;
            let room = |uri: &str| {
                serde_json::from_value::<Room>(serde_json::json!({
                    "id":"r", "title":"Late", "users":[], "sourceUri":uri
                }))
            };
            let error = worker.enter(room("server://cabin/library/metadata/9")?);
            assert!(matches!(error, Err(Error::Transport(_))));
            assert!(worker.session.server_index("cabin").is_some());
            assert!(worker.session.server_index("lodge").is_none());
            drop(found);
            let error = worker.enter(room("server://nowhere/library/metadata/9")?);
            assert!(matches!(error, Err(Error::Media)));
            let listed: Vec<_> = fixture
                .updates
                .try_iter()
                .filter_map(|update| match update {
                    Update::Server(server) => Some(server.machine_id),
                    _ => None,
                })
                .collect();
            assert_eq!(listed, ["cabin", "lodge"]);
            Ok(())
        })
    }

    #[test]
    fn room_reports_player_buffering_once_per_transition_and_connection() -> TestResult {
        use gstreamer::prelude::ElementExt;
        use serde_json::{Value, json};

        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let http = listener.try_clone()?;
        let server = thread::spawn(move || support::serve(http));
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let catalog = session.catalog()?;
        let rooms = [session.room("room-1")?, session.room("room-1")?];
        session.leave("room-1")?;
        server
            .join()
            .map_err(|_| "HTTP peer panicked")?
            .map_err(|e| e.to_string())?;

        let mut worker = Worker::new(session, catalog, Arc::new(|_| {}), false);
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("room.mp4");
        assert!(
            std::process::Command::new("ffmpeg")
                .args([
                    "-loglevel",
                    "error",
                    "-f",
                    "lavfi",
                    "-i",
                    "testsrc2=size=96x64",
                    "-c:v",
                    "libx264",
                    "-t",
                    "2"
                ])
                .arg(&path)
                .status()?
                .success()
        );
        let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
        let mut player = InWindowPlayer::new(rune::NativeSurface::new())?;
        let bus = player.playbin().bus().ok_or("missing playbin bus")?;
        player.load(url.as_str(), MediaKind::Movie, 2000)?;
        player.pause()?;
        let start = Instant::now();
        while !player.playback_ready() {
            assert!(
                start.elapsed() < Duration::from_secs(5),
                "preroll timed out"
            );
            player.tick(0)?;
            thread::sleep(Duration::from_millis(10));
        }
        worker.player = Some(Box::new(player));
        for room in rooms {
            let socket = listener.try_clone()?;
            let server = thread::spawn(move || {
                let (tcp, _) = socket.accept()?;
                tcp.set_read_timeout(Some(Duration::from_secs(3)))?;
                tungstenite::accept(tcp).map_err(std::io::Error::other)
            });
            worker.room = Some(Syncplay::connect(&worker.session, room)?);
            let mut peer = server.join().map_err(|_| "WebSocket peer panicked")??;
            worker.tick()?; // No readiness before Hello.
            let tel = worker.sample_player()?;
            assert!(!worker.local_playback_ready(&tel, Instant::now()));
            let hello = peer.read()?;
            peer.send(hello)?;
            worker.room_mut()?.poll()?;
            let mut read = || -> std::result::Result<Value, Box<dyn std::error::Error>> {
                Ok(serde_json::from_str(peer.read()?.to_text()?)?)
            };
            assert!(read()?["List"].is_object());
            assert!(read()?["Set"]["file"].is_object());
            assert!(read()?["Ping"].is_number());
            for (percent, ready) in [(100, true), (15, false), (100, true)] {
                bus.post(gstreamer::message::Buffering::new(percent))?;
                worker.tick()?;
                worker.tick()?;
                assert_eq!(read()?, json!({"Set":{"ready":{"isReady":ready}}}));
            }
            let mut playing = tel;
            playing.state = TransportState::Playing;
            let now = Instant::now();
            assert!(worker.local_playback_ready(&playing, now));
            let later = now + Duration::from_secs(2);
            assert!(!worker.local_playback_ready(&playing, later));
            playing.presented_frames += 1;
            assert!(worker.local_playback_ready(&playing, later));
        }
        Ok(())
    }

    #[test]
    fn invitation_selects_the_verified_source_server() -> TestResult {
        with_direct_play(|worker, _| {
            let mut other = worker.session.servers[0].clone();
            other.endpoint.machine_identifier = "other".into();
            worker.session.servers.push(other);
            let (index, key) = worker
                .session
                .room_source("server://other/library/metadata/101")?;
            assert_eq!(
                worker.session.switched(index)?.endpoint.machine_identifier,
                "other"
            );
            assert_eq!(key, "101");
            assert!(matches!(
                worker
                    .session
                    .room_source("server://unknown/library/metadata/101"),
                Err(Error::Media)
            ));
            Ok(())
        })
    }

    #[test]
    fn only_room_nudges_are_clamped() -> Result<()> {
        let mut player = crate::playback::MockVideoSurface::new(16, 16)?;
        for (rate, expected) in [(0.5, 0.97), (2., 1.03)] {
            player.set_rate(rate)?;
            assert_eq!(player.telemetry().playback_rate, rate);
            correct(
                &mut player,
                &SyncplayAction::SoftNudge {
                    playback_rate: rate,
                    drift_ms: 100,
                },
            )?;
            assert_eq!(player.telemetry().playback_rate, expected);
        }
        Ok(())
    }

    #[test]
    fn nudge_deadlines_reject_invalid_rates_and_overflow() {
        let now = Instant::now();
        for rate in [
            1.0,
            1.0 + f64::EPSILON,
            0.0,
            -1.0,
            f64::NAN,
            f64::INFINITY,
            f64::NEG_INFINITY,
        ] {
            assert_eq!(nudge_deadline(now, 100, rate), None);
        }
        assert_eq!(nudge_deadline(now, i64::MIN, 1.00001), None);
        for (drift, rate) in [(200, 1.015), (-200, 0.985)] {
            assert_eq!(
                nudge_deadline(now, drift, rate),
                now.checked_add(Duration::from_nanos(13_333_333_333))
            );
        }
    }
}
