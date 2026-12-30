//! Whether the picture moves, and what happens when the server stops sending it.
use super::{Update, Worker};
use crate::{
    net::{Error, Result},
    playback::{PlaybackTelemetry, TransportState},
};
use std::time::{Duration, Instant};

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

impl Worker {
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
        if !self.has_stopped() {
            self.place_ms = player.telemetry().position_ms;
        }
        self.report_readiness(false);
        self.set_flow(Flow::Stopped(match error {
            error if error.is_lost() => {
                "Playback stopped because the server no longer answers.".into()
            }
            error => format!("Playback stopped. {error}"),
        }));
    }

    /// What the player shows once its stream is lost.
    pub(super) fn standing(&self) -> Option<PlaybackTelemetry> {
        let mut tel = self.player.as_ref()?.telemetry();
        tel.media_key.clone_from(&self.playing_key);
        tel.position_ms = self.place_ms;
        // A title that had ended still has, so what follows it can start.
        if tel.state != TransportState::Idle || tel.is_cut_short() {
            tel.state = TransportState::Paused;
        }
        Some(tel)
    }

    /// Asks for the stream again because the viewer said so, from the same place, or from where the
    /// room is by now.
    pub(super) fn try_again(&mut self) {
        self.reopened = None;
        self.retuned = None;
        if let Err(error) = self.open_again() {
            self.break_off(&error);
        }
        // Whatever came of it, the button is done.
        (self.send)(Update::Flow(self.flow.clone()));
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
        self.load(&item, None)?;
        if self.tuned.is_none()
            && let Some(player) = &mut self.player
        {
            player.seek_ms(at)?;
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

            // The viewer can still choose another place, and Play asks for the stream there.
            worker.handle(Command::Seek(SeekTarget::Absolute(60_000)))?;
            worker.tick()?;
            assert!(worker.has_stopped());
            worker.handle(Command::Toggle)?;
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
            assert_eq!(
                (tel.position_ms, tel.state),
                (40_000, TransportState::Paused)
            );
            // Asked for again it is the same title, from the same place.
            worker.try_again();
            assert_eq!(preroll.get(), Preroll::Loading);
            assert_ne!(worker.playing, "Second Light");
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(tel.position_ms, 40_000);
            let gone = |u| matches!(u, Update::Stopped | Update::Watched(..));
            assert!(!fx.updates.try_iter().any(gone));

            // At its end the next one follows.
            worker.player.as_mut().ok_or("player")?.seek_ms(119_000)?;
            preroll.set(Preroll::Ends);
            worker.tick()?;
            assert_eq!(worker.playing, "Second Light");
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
