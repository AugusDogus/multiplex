//! Whether the picture moves, and what happens when the server stops sending it.
use super::{Update, Worker};
use crate::{
    net::{Error, Result},
    playback::{PlaybackTelemetry, TransportState},
};
use mpx_protocol::DriftConfig;
use std::time::{Duration, Instant};

/// A stream lost again within this long of being reopened is not coming back.
pub(super) const REOPEN_INTERVAL: Duration = Duration::from_secs(30);

/// How long after its stream was lost a title still goes on by itself. By then nobody may be there any
/// more, and it would start in an empty room.
const GOES_ON_FOR: Duration = Duration::from_secs(10 * 60);

/// How many times in a row a stream is asked for that does not come although the server answers.
const FRUITLESS: u8 = 3;

/// Shorter than this, a wait is the ordinary one after a seek.
const WAITS_AFTER: Duration = Duration::from_secs(1);
/// How long a viewer looks at a spinner before the player says something.
const SLOW_AFTER: Duration = Duration::from_secs(8);

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub(crate) enum Flow {
    #[default]
    Playing,
    /// The picture stands still for data.
    Waiting,
    /// It has for so long that the player says so. It keeps trying.
    Slow,
    /// Nothing more comes by itself, and why.
    Stopped(String),
}

impl Flow {
    fn after(stood: Duration) -> Self {
        if stood < WAITS_AFTER {
            Self::Playing
        } else if stood < SLOW_AFTER {
            Self::Waiting
        } else {
            Self::Slow
        }
    }
}

/// A stream that was lost, until its title has played on for a while.
pub(super) struct Lost {
    since: Instant,
    why: String,
    /// Whether the server went away, rather than that it sends what cannot be played.
    is_gone: bool,
    /// Whether the title plays once the stream is back. The viewer may have paused it.
    plays: bool,
    fruitless: u8,
    reopened: Option<Instant>,
}

impl Lost {
    pub(super) fn plays(&self) -> bool {
        self.plays
    }

    fn goes_on(&self) -> bool {
        self.since.elapsed() < GOES_ON_FOR && self.fruitless < FRUITLESS
    }
}

/// A picture that stands because its stream was lost.
#[derive(Default)]
pub(super) struct Still {
    /// Whether the server was gone meanwhile.
    pub(super) was_gone: bool,
}

impl Worker {
    /// Whether the picture stands since its stream was lost, also while that is opened again.
    pub(super) fn is_still(&self) -> bool {
        self.still.is_some()
    }

    /// Notices that the picture runs again, with the `(frames, position)` of the last look at it. If
    /// nobody in the room had one either, the room comes back to here. Otherwise somebody watched on,
    /// and this seat catches up with them.
    pub(super) fn follow_return(&mut self, tel: &PlaybackTelemetry, before: Option<(u64, u64)>) {
        let Some(player) = self
            .player
            .as_mut()
            .filter(|player| player.playback_ready())
        else {
            return;
        };
        let runs = match before {
            Some((frames, _)) if tel.presented_frames > 0 => tel.presented_frames > frames,
            Some((_, at)) => tel.position_ms > at,
            None => false,
        };
        if !runs && tel.state == TransportState::Playing {
            return;
        }
        let Some(still) = self.still.take() else {
            return;
        };
        let now_ms = crate::net::now_ms();
        let Some(room) = self.room.as_mut().filter(|_| still.was_gone) else {
            return;
        };
        let Some(back) = room.goes_back_to(now_ms) else {
            return;
        };
        let mut returns = || -> Result<()> {
            self.chase.is_met(player.as_mut())?;
            // Usually it was opened there. Then the room is only a moment behind, and gets here.
            let drift = DriftConfig::default();
            if tel.position_ms.abs_diff(back) > drift.hard_seek_threshold_ms {
                player.seek_ms(back)?;
                self.chase.sent(now_ms);
            }
            room.control(back, None)?;
            Ok(())
        };
        if let Err(error) = returns() {
            (self.send)(Update::Status(error.to_string()));
        }
    }

    pub(super) fn has_stopped(&self) -> bool {
        matches!(self.flow, Flow::Stopped(_))
    }

    fn set_flow(&mut self, flow: Flow) {
        if self.flow != flow {
            self.flow = flow.clone();
            (self.send)(Update::Flow(flow));
        }
    }

    /// A stream opens, so what the last one did is over.
    pub(super) fn flows_anew(&mut self) {
        self.moved = None;
        self.set_flow(Flow::Playing);
    }

    pub(super) fn follow_flow(&mut self, tel: &PlaybackTelemetry, now: Instant) {
        let holds = |lost: &Lost| {
            let reopened = lost.reopened.unwrap_or(lost.since);
            now.saturating_duration_since(reopened) >= REOPEN_INTERVAL
        };
        self.lost = self.lost.take().filter(|lost| !holds(lost));
        // A picture held for a room could go on at any moment.
        if tel.state != TransportState::Playing || self.chase.is_holding() {
            return self.flows_anew();
        }
        let progress = (tel.presented_frames, tel.position_ms);
        let since = match self.moved {
            // While frames come, they say it better than the clock, which can run on without any.
            Some(((frames, at), since))
                if frames == progress.0 && (frames > 0 || at == progress.1) =>
            {
                since
            }
            _ => now,
        };
        self.moved = Some((progress, since));
        self.set_flow(Flow::after(now.duration_since(since)));
    }

    /// The stream is lost. The player stays, with its place, so that the viewer can go on from it.
    pub(super) fn break_off(&mut self, error: &Error) {
        let Some(player) = &self.player else {
            self.stop();
            (self.send)(Update::Status(error.to_string()));
            return;
        };
        let tel = player.telemetry();
        let is_new = !self.has_stopped();
        let lost = self.lost.get_or_insert_with(|| Lost {
            since: Instant::now(),
            why: String::new(),
            is_gone: false,
            plays: true,
            fruitless: 0,
            reopened: None,
        });
        if is_new {
            self.place_ms = tel.position_ms;
            lost.plays = tel.state != TransportState::Paused;
        }
        lost.is_gone = error.is_lost();
        let is_gone = lost.is_gone || self.watch.is_gone();
        self.still.get_or_insert_default().was_gone |= is_gone;
        lost.why = if lost.is_gone {
            "Playback stopped because the server no longer answers.".into()
        } else {
            format!("Playback stopped. {error}")
        };
        self.report_readiness(false);
        self.tell_stopped();
    }

    /// Whether the title that stands still goes on without being told to.
    pub(super) fn goes_on(&self) -> bool {
        self.has_stopped() && self.lost.as_ref().is_some_and(Lost::goes_on)
    }

    /// Whether the stream that is lost plays once it is back.
    pub(super) fn plays_again(&self) -> bool {
        self.goes_on() && self.lost.as_ref().is_some_and(|lost| lost.plays)
    }

    /// Says why the title stands, and whether it goes on by itself.
    pub(super) fn tell_stopped(&mut self) {
        let Some(lost) = &self.lost else {
            return;
        };
        let mut why = lost.why.clone();
        if lost.is_gone && lost.plays && lost.goes_on() {
            why.push_str(" It goes on by itself once the server is back.");
        }
        self.set_flow(Flow::Stopped(why));
    }

    /// Pauses a title that stands still, or takes that back.
    pub(super) fn plays_later(&mut self, plays: bool) {
        if let Some(lost) = &mut self.lost {
            lost.plays = plays;
        }
        self.tell_stopped();
    }

    /// What the player shows once its stream is lost.
    pub(super) fn standing(&self) -> Option<PlaybackTelemetry> {
        let mut tel = self.player.as_ref()?.telemetry();
        tel.media_key.clone_from(&self.playing_key);
        tel.position_ms = self.place_ms;
        // A title that had ended still has, so what follows it can start.
        if tel.state != TransportState::Idle || tel.is_cut_short() {
            tel.state = if self.plays_again() {
                TransportState::Playing
            } else {
                TransportState::Paused
            };
        }
        Some(tel)
    }

    /// Asks for the stream again because the viewer said so, from the same place, or from where the
    /// room is by now.
    pub(super) fn try_again(&mut self) {
        // The viewer is there, and wants it to play.
        if let Some(lost) = &mut self.lost {
            lost.since = Instant::now();
            lost.fruitless = 0;
            lost.plays = true;
        }
        self.look_now();
        self.reopen();
        // Whatever came of it, the button is done.
        (self.send)(Update::Flow(self.flow.clone()));
    }

    /// Asks for the stream again because the server answers.
    pub(super) fn go_on_by_itself(&mut self, was_gone: bool) {
        if let Some(lost) = &mut self.lost {
            lost.fruitless = if was_gone { 0 } else { lost.fruitless + 1 };
        }
        if let Some(still) = &mut self.still {
            still.was_gone |= was_gone;
        }
        self.reopen();
    }

    fn reopen(&mut self) {
        self.reopened = None;
        self.retuned = None;
        if let Some(lost) = &mut self.lost {
            lost.reopened = Some(Instant::now());
        }
        if let Err(error) = self.open_again() {
            self.break_off(&error);
        }
    }

    fn open_again(&mut self) -> Result<()> {
        let tel = self.player.as_ref().ok_or(Error::Media)?.telemetry();
        if tel.state == TransportState::Idle && !tel.is_cut_short() {
            return self.play_next();
        }
        if self.direct.is_some() {
            return self.change_quality(self.quality, self.transcode.is_some());
        }
        let at = if self.has_stopped() {
            self.place_ms
        } else {
            tel.position_ms
        };
        let mut items = self.catalog.shelves.iter().flat_map(|shelf| &shelf.items);
        let known = items.find(|item| item.key() == self.playing_key).cloned();
        let item = known.map_or_else(|| self.session.library_item(&self.playing_key), Ok)?;
        let lost = self.lost.take();
        let is_paused = lost.as_ref().is_some_and(|lost| !lost.plays);
        let loaded = self.load(&item, None);
        self.lost = lost;
        loaded?;
        if let Some(player) = &mut self.player {
            if self.tuned.is_none() {
                player.seek_ms(at)?;
            }
            if is_paused {
                player.pause()?;
            }
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        live::{
            Command,
            tests::{Preroll, TestResult, async_transcode, films, with_fixture},
        },
        playback::SeekTarget,
        syncplay_ws::Syncplay,
    };
    use mpx_core_rs::SyncplayMachine;
    use mpx_protocol::{DriftConfig, MediaItem};

    #[test]
    fn a_lost_stream_keeps_the_player_and_goes_on_from_its_place() -> TestResult {
        with_fixture(|worker, fx| {
            let preroll = async_transcode(worker, fx)?;
            worker.reopened = Some(Instant::now());
            worker.player.as_mut().ok_or("player")?.seek_ms(40_000)?;
            preroll.set(Preroll::Fails);
            let lost = worker.tick().err().ok_or("still plays")?;
            worker.break_off(&lost);
            assert!(worker.has_stopped());
            assert_eq!(worker.standing().map(|tel| tel.position_ms), Some(40_000));

            // The viewer can still choose another place, and the stream is asked for there.
            worker.handle(Command::Seek(SeekTarget::Absolute(60_000)))?;
            worker.tick()?;
            assert!(worker.has_stopped());
            worker.handle(Command::Reopen)?;
            assert_eq!(preroll.get(), Preroll::Loading);
            assert_eq!(worker.flow, Flow::Playing);
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(
                (tel.position_ms, tel.state),
                (60_000, TransportState::Playing)
            );
            assert!(!fx.updates.try_iter().any(|u| matches!(u, Update::Stopped)));
            Ok(())
        })
    }

    #[test]
    fn a_stream_cut_short_neither_ends_the_title_nor_starts_the_next() -> TestResult {
        with_fixture(|worker, fx| {
            let [mut following, _] = films(worker)?;
            if let MediaItem::Movie(film) = &mut following {
                film.title = "Second Light".into();
            }
            let preroll = async_transcode(worker, fx)?;
            worker.details.next = Some(Box::new(following));
            worker.played = true;
            worker.reopened = Some(Instant::now());
            worker.player.as_mut().ok_or("player")?.seek_ms(40_000)?;
            preroll.set(Preroll::Ends);
            let lost = worker.tick().err().ok_or("still plays")?;
            worker.break_off(&lost);
            worker.tick()?;
            let tel = worker.standing().ok_or("closed")?;
            assert_eq!(tel.position_ms, 40_000);
            assert_ne!(tel.state, TransportState::Idle);
            // Asked for again it is the same title, from the same place.
            worker.try_again();
            assert_eq!(preroll.get(), Preroll::Loading);
            assert_ne!(worker.playing, "Second Light");
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(tel.position_ms, 40_000);
            let gone = |u| matches!(u, Update::Stopped | Update::Watched(..));
            assert!(!fx.updates.try_iter().any(gone));

            // At its end the next one follows.
            let end = tel.duration_ms - 1_000;
            worker.player.as_mut().ok_or("player")?.seek_ms(end)?;
            preroll.set(Preroll::Ends);
            worker.tick()?;
            assert_eq!(worker.playing, "Second Light");
            Ok(())
        })
    }

    /// Waits for the server as the worker does, until `done`.
    fn wait(worker: &mut Worker, done: impl Fn(&Worker) -> bool) -> TestResult {
        let began = Instant::now();
        while !done(worker) {
            assert!(
                began.elapsed() < Duration::from_secs(20),
                "{:?}",
                worker.flow
            );
            worker.follow_server();
            std::thread::sleep(Duration::from_millis(10));
        }
        Ok(())
    }

    #[test]
    fn a_film_goes_on_by_itself_once_the_server_is_back() -> TestResult {
        for is_paused in [false, true] {
            with_fixture(|worker, fx| {
                let preroll = async_transcode(worker, fx)?;
                worker.reopened = Some(Instant::now());
                worker.player.as_mut().ok_or("player")?.seek_ms(40_000)?;
                let address = std::net::TcpListener::bind("127.0.0.1:0")?.local_addr()?;
                let gone = format!("http://{address}");
                let uri = std::mem::replace(&mut worker.session.endpoint.connection.uri, gone);
                preroll.set(Preroll::Fails);
                worker
                    .tick()
                    .err()
                    .iter()
                    .for_each(|lost| worker.break_off(lost));
                let is_playing = |worker: &Worker| {
                    let tel = worker.standing();
                    tel.is_some_and(|tel| tel.state == TransportState::Playing)
                };
                assert!(is_playing(worker));
                if is_paused {
                    worker.handle(Command::Toggle)?;
                    assert!(!is_playing(worker));
                }
                wait(worker, |worker| worker.watch.is_gone())?;
                assert!(worker.has_stopped());
                worker.session.endpoint.connection.uri = uri;
                wait(worker, |worker| !worker.has_stopped())?;
                let tel = worker.player.as_ref().ok_or("player")?.telemetry();
                let state = if is_paused {
                    TransportState::Paused
                } else {
                    TransportState::Playing
                };
                assert_eq!((tel.position_ms, tel.state), (40_000, state));
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn a_film_plays_what_is_loaded_and_only_then_says_that_the_server_is_away() -> TestResult {
        with_fixture(|worker, fx| {
            async_transcode(worker, fx)?;
            let address = std::net::TcpListener::bind("127.0.0.1:0")?.local_addr()?;
            worker.session.endpoint.connection.uri = format!("http://{address}");
            assert!(worker.session.home_hubs().is_err());
            wait(worker, |worker| worker.watch.is_gone())?;
            // Frames still come.
            for _ in 0..3 {
                worker.player.as_mut().ok_or("player")?.play()?;
                worker.tick()?;
            }
            assert!(!worker.has_stopped());
            let stood = Instant::now().checked_sub(WAITS_AFTER).ok_or("clock")?;
            worker.moved = worker.moved.map(|(progress, _)| (progress, stood));
            let lost = worker.tick().err().ok_or("it waits for nothing")?;
            assert!(lost.is_lost());
            Ok(())
        })
    }

    #[test]
    fn a_film_does_not_start_by_itself_after_a_long_time_or_for_ever() -> TestResult {
        with_fixture(|worker, fx| {
            async_transcode(worker, fx)?;
            worker.break_off(&Error::Transport("/".into()));
            assert!(matches!(&worker.flow, Flow::Stopped(why) if why.contains("by itself")));
            let lost = worker.lost.as_mut().ok_or("nothing is lost")?;
            lost.since = lost.since.checked_sub(GOES_ON_FOR).ok_or("clock")?;
            worker.tick()?;
            assert!(!worker.goes_on());
            assert!(matches!(&worker.flow, Flow::Stopped(why) if !why.contains("by itself")));
            // Play still asks for it, and whoever presses that is there again.
            worker.handle(Command::Toggle)?;
            assert!(!worker.has_stopped());

            // The server answers, and yet what it sends does not play.
            let broken = Error::Playback(crate::playback::PlaybackError::Pipeline("decode this"));
            worker.break_off(&broken);
            for _ in 0..FRUITLESS {
                assert!(worker.goes_on());
                worker.go_on_by_itself(false);
                worker.break_off(&broken);
            }
            assert!(!worker.goes_on());
            Ok(())
        })
    }

    #[test]
    fn a_picture_that_stands_still_is_waited_for_then_spoken_of() -> TestResult {
        with_fixture(|worker, _| {
            let mut tel = worker.player.as_ref().ok_or("player")?.telemetry();
            tel.state = TransportState::Playing;
            let begun = Instant::now();
            let mut after = |tel: &PlaybackTelemetry, seconds| {
                worker.follow_flow(tel, begun + Duration::from_secs(seconds));
                worker.flow.clone()
            };
            assert_eq!(after(&tel, 0), Flow::Playing);
            // The clock runs on, but no frame comes.
            tel.position_ms += 2_000;
            assert_eq!(after(&tel, 2), Flow::Waiting);
            assert_eq!(after(&tel, 8), Flow::Slow);
            tel.presented_frames += 1;
            assert_eq!(after(&tel, 9), Flow::Playing);
            // Nobody waits for a picture that was paused.
            tel.state = TransportState::Paused;
            assert_eq!(after(&tel, 30), Flow::Playing);
            Ok(())
        })
    }

    #[test]
    fn in_a_room_a_lost_stream_goes_on_where_the_room_is() -> TestResult {
        with_fixture(|worker, fx| {
            let preroll = async_transcode(worker, fx)?;
            let room = worker.session.room("room-1")?;
            worker.room = Some(Syncplay::connect(&worker.session, room)?);
            worker.break_off(&Error::Transport("/".into()));
            worker.place_ms = 90_000;
            let now = crate::net::now_ms();
            worker.room_mut()?.state.syncplay =
                SyncplayMachine::new("me", 1, false, 40_000, now, DriftConfig::default());
            worker.try_again();
            assert_eq!(preroll.get(), Preroll::Loading);
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert!((40_000..50_000).contains(&tel.position_ms), "{tel:?}");
            assert_eq!(crate::quality::begins_ms(&tel.media_key), tel.position_ms);
            assert_eq!(tel.state, TransportState::Playing);
            Ok(())
        })
    }
}
