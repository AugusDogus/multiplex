//! Watch Together: entering a room, keeping the player in step with it, and leaving.
use super::{Command, Update, Worker, chase::Chase};
use crate::{
    net::{Error, Result, Room, room_rating_key},
    playback::{PlaybackBackend, PlaybackError, PlaybackTelemetry, TransportState},
    state::WatchTogetherState,
    syncplay_ws::Syncplay,
};
use mpx_core_rs::SyncplayAction;
use mpx_protocol::MediaItem;
use std::time::{Duration, Instant};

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
        connecting.phase = if connecting.phase == crate::state::RoomPhase::Started {
            crate::state::RoomPhase::Reconnecting
        } else {
            crate::state::RoomPhase::Connecting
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
        if previous.state.phase == crate::state::RoomPhase::Started {
            fresh.state.phase = crate::state::RoomPhase::Reconnecting;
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
            tests::{Preroll, TestResult, async_transcode, with_direct_play, with_fixture},
        },
        net::Client,
        playback::SeekTarget,
        state::RoomPhase,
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
