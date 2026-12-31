//! Starting a title, following its player, and stopping it.
use super::{
    Finish, Flow, ServerTracks, Update, Worker,
    flow::REOPEN_INTERVAL,
    timeline::{About, BEGINS_MS},
};
use crate::{
    catalog::{PlaybackDetails, resume_ms},
    in_window::{InWindowPlayer, LivePlayer, Setting},
    metadata::keeps_place,
    net::{Error, Result, Tuned},
    places::Known,
    playback::{MpvIpcBackend, PlaybackError, PlaybackTelemetry, counts_as_watched},
    quality::Quality,
    state::{media_item_duration_ms, media_item_title},
    syncplay_ws::Syncplay,
};
use mpx_protocol::MediaItem;
use std::time::{Duration, Instant};

/// The speed a press and hold plays at.
const HOLD_RATE: f64 = 2.0;

/// How long a title waits to hear where its room is. Loading it from the wrong place costs seconds.
const ROOM_PATIENCE: Duration = Duration::from_millis(300);

/// How long to wait for the server to hear that a title stopped.
pub(super) const FAREWELL: Duration = Duration::from_millis(1_500);

impl Worker {
    pub(super) fn sample_player(&mut self) -> Result<PlaybackTelemetry> {
        let player = self.player.as_mut().ok_or(Error::Media)?;
        let ticked = player.tick(0).and_then(|()| {
            // Taken for the end, it would close the player and count as watched.
            let is_whole = !player.telemetry().is_cut_short();
            is_whole.then_some(()).ok_or(PlaybackError::CutShort)
        });
        if let Err(error) = ticked {
            if self.pending_switch.take().is_some() {
                // The old stream is gone, so the committed tracks cannot resume.
                self.stop();
                return Err(self.abandon_switch(error.into()));
            }
            if self.fallback {
                // A server that is gone does not make a stream either, and says nothing of the file.
                self.change_quality(crate::quality::Quality::Original, true)?;
                self.direct_failed = true;
                self.tell_converted();
                (self.send)(Update::Status(
                    "Direct playback failed. Playing a Plex transcode.".into(),
                ));
            } else if self.transcode.is_some()
                && self.direct.is_some()
                && self
                    .reopened
                    .is_none_or(|at| at.elapsed() >= REOPEN_INTERVAL)
            {
                // PMS drops a transcode that sat paused for a few minutes.
                self.reopened = Some(Instant::now());
                self.change_quality(self.quality, true)?;
            } else {
                return Err(error.into());
            }
        }
        if self.player.as_ref().is_some_and(|p| p.ready())
            && let Some(pending) = self.pending_switch.take()
            && let Err(error) = self.commit_reload(pending)
        {
            (self.send)(Update::Status(error.to_string()));
        }
        if self.apply_tracks && self.player.as_ref().is_some_and(|p| p.ready()) {
            self.apply_tracks = false;
            if let Err(error) = self.restore_tracks() {
                (self.send)(Update::Status(error.to_string()));
            }
        }
        Ok(self.player.as_ref().ok_or(Error::Media)?.telemetry())
    }

    pub(super) fn hold(&mut self, on: bool) -> Result<()> {
        if self.room.is_some() {
            return Ok(());
        }
        let Some(player) = &mut self.player else {
            self.held_rate = None;
            return Ok(());
        };
        let rate = if on {
            if self.held_rate.is_none() {
                self.held_rate = Some(player.telemetry().playback_rate);
            }
            HOLD_RATE
        } else {
            let Some(rate) = self.held_rate.take() else {
                return Ok(());
            };
            rate
        };
        Ok(player.set_rate(rate)?)
    }

    /// Stops what plays. A Plex server breaks off every file it is sending to the account when it hears
    /// of a stop, so another title is opened after its answer. One that takes long to answer does not
    /// hold it up for good: a file that breaks off goes on from there.
    pub(super) fn stop(&mut self) {
        self.close();
        self.reports.finish_within(FAREWELL);
        self.release_tuner();
    }

    /// Closes the player, and gives up the seat in its room for good.
    pub(super) fn leave_room(&mut self) -> Result<()> {
        let room = self.room.as_ref().map(|room| room.state.room_id.clone());
        self.queue.clear();
        self.stop();
        if let Some(id) = room
            && let Err(error) = self.session.leave(&id)
        {
            (self.send)(Update::Status(format!(
                "The room did not hear that you left. {error}"
            )));
        }
        // It shows the new place only once the server has heard of it.
        self.recent_due = true;
        Ok(())
    }

    /// Closes the player and leaves its report on its way. A room stays in the viewer's list, to come
    /// back to: only Leave Room takes them out of it.
    fn close(&mut self) {
        self.detach_room();
        self.pending_switch = None;
        // The player closes at once. What Plex has to hear can take long, if it does not answer.
        let report = self.due_report(true);
        self.flow = Flow::default();
        self.lost = None;
        self.still = None;
        self.moved = None;
        if self.player.take().is_some() {
            (self.send)(Update::Stopped);
        }
        if let Some(id) = self.transcode.take() {
            let session = self.session.clone();
            self.reports.release(move || session.stop_transcode(id));
        }
        if let Some(report) = report {
            if let About::Title(key, kind, _) = &report.about
                && report.position_ms >= BEGINS_MS
                && keeps_place(*kind, report.duration_ms)
                && !counts_as_watched(*kind, report.position_ms, report.duration_ms)
            {
                (self.send)(Update::Left(key.clone(), report.position_ms));
            }
            self.reports.push(report);
        }
    }

    /// Plays `item` from where the viewer left it, or for a room, waits where the room is.
    pub(super) fn load(&mut self, item: &MediaItem, room: Option<&mut Syncplay>) -> Result<()> {
        let result = self.open(item, room);
        // A failure before the old player stopped leaves it, and its tuner, as they were.
        if result.is_err() && self.player.is_none() {
            self.release_tuner();
        }
        result
    }

    fn open(&mut self, item: &MediaItem, room: Option<&mut Syncplay>) -> Result<()> {
        // The channel playing is tuned again under the name its session already has.
        let playing = self
            .tuned
            .as_ref()
            .filter(|_| self.playing_key == item.key());
        let id = playing.map_or_else(uuid::Uuid::new_v4, |tuned| tuned.id);
        let tuned = self.session.tune_channel(&self.catalog, item, id)?;
        let url = match &tuned {
            Some(tuned) => tuned.url.clone(),
            None => self.session.playback_url(&self.catalog, item)?,
        };
        let details = if matches!(item, MediaItem::Movie(_) | MediaItem::Tv(_)) {
            match self.session.playback_details(item.key()) {
                Ok(d) => d,
                Err(Error::Status(_, 404)) => PlaybackDetails::default(),
                Err(error) => return Err(error),
            }
        } else {
            PlaybackDetails::default()
        };
        let key = |tuned: &Option<Tuned>| tuned.as_ref().map(|tuned| tuned.key.clone());
        if key(&self.tuned) == key(&tuned) {
            self.tuned = None;
        }
        self.stop();
        self.tuned = tuned;
        self.held_rate = None;
        let surface = rune::NativeSurface::new();
        let mut player: Box<dyn LivePlayer> =
            if std::env::var("MPX_EXTERNAL_MPV").as_deref() == Ok("1") {
                Box::new(MpvIpcBackend::for_session(&self.session)?)
            } else {
                Box::new(InWindowPlayer::new(surface.clone())?)
            };
        player.volume(self.volume, self.muted)?;
        let video = matches!(item, MediaItem::Movie(_) | MediaItem::Tv(_));
        self.missing_audio = None;
        self.direct_failed = false;
        self.picking = false;
        self.server_tracks = ServerTracks::from_details(&details);
        self.details = details.clone();
        if matches!(item, MediaItem::Music(_)) {
            // The player names the artist and the album, and shows the cover.
            self.details.item = Some(Box::new(item.into()));
        }
        self.known = details.item.as_deref().map(Known::from);
        self.playing_key = item.key().to_owned();
        self.direct = video.then(|| url.clone());
        let duration = media_item_duration_ms(item);
        let paused = room.is_some();
        let starts_at = match room {
            Some(room) => {
                let asked = Instant::now();
                while asked.elapsed() < ROOM_PATIENCE {
                    match room.poll_newest(|| None) {
                        Ok(None) => {}
                        Ok(Some(outcome)) => {
                            self.chase.heard(&outcome);
                            break;
                        }
                        // The worker's next poll meets it again, and connects anew.
                        Err(_) => break,
                    }
                }
                let clock = &room.state.syncplay;
                clock.projected_position_ms(crate::net::now_ms())
            }
            // The app may have been left before the server heard where.
            None => match self.session.places().get(item.key()) {
                Some(place) if place.watched => 0,
                Some(place) if keeps_place(item.media_kind(), duration) => place.offset_ms,
                _ => resume_ms(item),
            },
        };
        let starts_at = if starts_at < duration { starts_at } else { 0 };
        let at_ms = player.prepared_from(starts_at);
        let url = if video {
            let local = self.session.endpoint.connection.local;
            let quality = self
                .picked_quality
                .unwrap_or_else(|| self.defaults.quality(local));
            let changed = self.select_starting_tracks();
            let wanted = self.details.clone();
            match self.plan(&wanted, quality, false, at_ms) {
                Err(_) if changed || quality != Quality::Original => {
                    // The server cannot make it that way, so it plays as Plex has it.
                    self.details = details;
                    let plex = self.details.clone();
                    self.plan(&plex, Quality::Original, false, at_ms)?
                }
                planned => planned?,
            }
        } else {
            self.fallback = false;
            self.apply_tracks = false;
            // A tuned channel arrives already planned. Remember its transcode so closing ends it.
            self.transcode = crate::quality::transcode_session(&url);
            url
        };
        let details = self.details.clone();
        let quality = self.quality;
        let mut start = || -> Result<()> {
            if let Err(error) = player.load(url.as_str(), item.media_kind(), duration) {
                if !self.fallback {
                    return Err(error.into());
                }
                self.direct_failed = true;
                let hls = self.plan(&details, quality, true, at_ms)?;
                player.load(hls.as_str(), item.media_kind(), duration)?;
            }
            if paused {
                player.pause()?;
            }
            if starts_at > 0 {
                player.seek_ms(starts_at)?;
            }
            Ok(())
        };
        if let Err(error) = start() {
            self.stop_transcode();
            return Err(error);
        }
        self.finish = Finish::default();
        self.underway = false;
        self.flows_anew();
        (self.send)(Update::Details(details, surface));
        self.told_converted = false;
        self.tell_converted();
        if video {
            (self.send)(Update::Setting(Setting::Quality(self.quality)));
        }
        self.show_queue();
        self.reset_rate = None;
        self.player = Some(player);
        self.playing = media_item_title(item);
        self.now = Some(item.clone());
        self.played = !paused;
        self.report(false);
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
        playback::TransportState,
    };

    #[test]
    fn dropped_transcode_reopens_in_place_once() -> TestResult {
        with_fixture(|worker, fx| {
            let preroll = async_transcode(worker, fx)?;
            let dropped = worker.transcode;
            let player = worker.player.as_mut().ok_or("missing player")?;
            player.pause()?;
            player.seek_ms(1_000)?;

            preroll.set(Preroll::Fails);
            worker.tick()?;
            assert_eq!(preroll.get(), Preroll::Loading);
            assert!(worker.transcode.is_some() && worker.transcode != dropped);
            assert_eq!(worker.quality, Quality::P720);
            let tel = worker.player.as_ref().ok_or("missing player")?.telemetry();
            assert_eq!(
                (tel.position_ms, tel.state),
                (1_000, TransportState::Paused)
            );

            preroll.set(Preroll::Fails);
            assert!(matches!(worker.tick(), Err(Error::Playback(_))));
            Ok(())
        })
    }

    /// Where the server was told to begin the stream that plays, and where the player is.
    fn begins(worker: &Worker) -> std::result::Result<(u64, u64), &'static str> {
        let tel = worker.player.as_ref().ok_or("missing player")?.telemetry();
        let begins = crate::quality::begins_ms(&tel.media_key);
        Ok((begins, tel.position_ms))
    }

    #[test]
    fn every_new_stream_begins_where_the_player_is() -> TestResult {
        with_fixture(|worker, fx| {
            let preroll = async_transcode(worker, fx)?;
            let seek = |worker: &mut Worker, ms| -> TestResult {
                Ok(worker.player.as_mut().ok_or("player")?.seek_ms(ms)?)
            };
            seek(worker, 61_250)?;
            worker.change_quality(Quality::P480, false)?;
            assert_eq!(begins(worker)?, (61_250, 61_250));
            preroll.set(Preroll::Ready);

            seek(worker, 70_000)?;
            worker.switch_track(Setting::Audio(2))?;
            assert_eq!(begins(worker)?, (70_000, 70_000));
            preroll.set(Preroll::Ready);
            worker.tick()?;

            seek(worker, 80_000)?;
            preroll.set(Preroll::Fails);
            worker.tick()?;
            assert_eq!(begins(worker)?, (80_000, 80_000));
            Ok(())
        })
    }

    #[test]
    #[cfg(target_os = "linux")]
    fn a_title_begins_where_it_was_left_and_a_room_where_the_room_is() -> TestResult {
        with_fixture(|worker, fx| {
            let [mut film, _] = films(worker)?;
            let MediaItem::Movie(movie) = &mut film else {
                return Err("the first title is no film".into());
            };
            movie.view_offset_ms = 40_000;
            let begins_at = |worker: &Worker| -> TestResult<(u64, u64)> {
                let player = worker.player.as_ref().ok_or("player")?;
                let position = player.telemetry().position_ms;
                loop {
                    let asked = fx.requests.recv_timeout(Duration::from_secs(10))?;
                    if asked.contains("/start.m3u8?") {
                        let address = format!("http://plex{asked}");
                        return Ok((crate::quality::begins_ms(&address), position));
                    }
                }
            };
            worker.picked_quality = Some(Quality::P720);
            worker.load(&film, None)?;
            assert_eq!(begins_at(worker)?, (40_000, 40_000));

            let room = worker.session.room("room-1")?;
            let mut room = Syncplay::connect(&worker.session, room)?;
            room.state.syncplay = mpx_core_rs::SyncplayMachine::new(
                "me",
                1,
                true,
                25_000,
                crate::net::now_ms(),
                mpx_protocol::DriftConfig::default(),
            );
            worker.load(&film, Some(&mut room))?;
            assert_eq!(begins_at(worker)?, (25_000, 25_000));
            Ok(())
        })
    }

    #[test]
    fn the_next_title_keeps_the_volume() -> TestResult {
        with_fixture(|worker, _| {
            let [film, _] = films(worker)?;
            let level = |worker: &Worker| {
                let tel = worker.player.as_ref().map(|p| p.telemetry());
                tel.map(|tel| (tel.volume, tel.muted))
            };
            let (volume, muted) = (30, true);
            worker.handle(Command::Audio { volume, muted })?;
            worker.load(&film, None)?;
            assert_eq!(level(worker), Some((30, true)));
            // The slider also moves while nothing plays here, as with a download.
            worker.stop();
            let (volume, muted) = (55, false);
            worker.handle(Command::Audio { volume, muted })?;
            worker.load(&film, None)?;
            assert_eq!(level(worker), Some((55, false)));
            Ok(())
        })
    }
}
