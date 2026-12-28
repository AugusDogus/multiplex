//! Telling Plex how far a title has played, and when it counts as watched.
use super::{Update, Worker};
use crate::playback::{PlaybackTelemetry, TransportState, counts_as_watched, reached};
use mpx_protocol::MediaKind;
use std::time::Instant;

/// How far into a title the first report from past its start is due.
pub(super) const BEGINS_MS: u64 = 5_000;

/// Whether the title playing has been shown as watched yet.
#[derive(Default)]
pub(super) struct Finish {
    shown: bool,
}

impl Finish {
    pub(super) fn due(&mut self, t: &PlaybackTelemetry) -> bool {
        if self.shown
            || !matches!(t.media_kind, MediaKind::Movie | MediaKind::Tv)
            || !counts_as_watched(t.media_kind, t.position_ms, t.duration_ms)
        {
            return false;
        }
        self.shown = true;
        true
    }
}

impl Worker {
    pub(super) fn report(&mut self, stopped: bool) {
        self.reported = Instant::now();
        if !self.played {
            return;
        }
        let Some(player) = &self.player else {
            return;
        };
        let t = player.telemetry();
        if let Some(tuned) = &self.tuned {
            if !stopped {
                self.report_channel(tuned, t.state);
            }
            return;
        }
        if !matches!(
            t.media_kind,
            MediaKind::Movie | MediaKind::Tv | MediaKind::Music
        ) || t.duration_ms == 0
        {
            return;
        }
        let state = if stopped {
            "stopped"
        } else if t.state == TransportState::Paused {
            "paused"
        } else {
            "playing"
        };
        let position = reached(&t);
        self.underway |= position > 0 && !counts_as_watched(t.media_kind, position, t.duration_ms);
        if let Err(error) = self
            .session
            .timeline(&self.playing_key, state, position, t.duration_ms)
        {
            (self.send)(Update::Status(error.to_string()));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        catalog::resume_ms,
        live::{
            Notify, support,
            tests::{TestResult, with_fixture},
        },
        net::{Client, Result},
        playback::{MockVideoSurface, PlaybackBackend},
    };
    use std::{
        collections::HashMap,
        sync::{
            Arc,
            mpsc::{self},
        },
        thread,
    };

    #[test]
    fn a_title_that_never_played_keeps_its_resume_point() -> TestResult {
        with_fixture(|worker, _| {
            let resume = |worker: &Worker| -> Result<Option<u64>> {
                let recent = worker.session.continue_watching()?;
                Ok(recent.and_then(|shelf| shelf.items.first().map(resume_ms)))
            };
            worker.session.timeline("101", "paused", 25_200, 120_000)?;
            // A lobby holds the player paused at 0:00, then leaving the room stops it.
            worker.report(false);
            worker.report(true);
            assert_eq!(resume(worker)?, Some(25_200));

            // Once the title plays, its position counts.
            let player = worker.player.as_mut().ok_or("player")?;
            player.seek_ms(40_000)?;
            player.play()?;
            worker.tick()?;
            assert!(resume(worker)?.is_some_and(|ms| ms >= 40_000));
            Ok(())
        })
    }

    #[test]
    fn a_video_is_shown_as_watched_once_across_seeks() -> Result<()> {
        let mut t = crate::playback::MockVideoSurface::new(16, 16)?.telemetry();
        let mut mark = Finish::default();
        t.duration_ms = 0;
        assert!(!mark.due(&t));
        t.duration_ms = 1001;
        t.position_ms = 900;
        assert!(!mark.due(&t));
        t.position_ms = 901;
        t.media_kind = MediaKind::Music;
        assert!(!mark.due(&t));
        t.media_kind = MediaKind::Tv;
        assert!(mark.due(&t));
        t.position_ms = 0;
        assert!(!mark.due(&t));
        t.position_ms = 1001;
        assert!(!mark.due(&t));
        assert!(Finish::default().due(&t));
        Ok(())
    }

    #[test]
    fn a_title_played_to_its_end_counts_one_view() -> TestResult {
        // The second is over before a report on the usual clock is due.
        for (duration, positions) in [
            (120_000, vec![0, 6_000, 60_000, 109_000, 119_500]),
            (4_000, vec![0, 1_000, 2_100, 3_900]),
        ] {
            let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
            let origin = format!("http://{}", listener.local_addr()?);
            let (tx, reports) = mpsc::channel();
            let server = thread::spawn(move || {
                support::serve_all(listener, None, None, None, Some(tx), false)
            });
            let session = Client::new(Some(&origin))?.connect_with_token("account")?;
            let catalog = session.catalog()?;
            let (notify, updates) = mpsc::channel();
            let send: Notify = Arc::new(move |update| {
                let _ = notify.send(update);
            });
            let mut worker = Worker::new(session, catalog, send, false);
            worker.playing_key = "101".into();
            let mut player = MockVideoSurface::new(16, 16)?;
            player.load("mock", MediaKind::Movie, duration)?;
            worker.player = Some(Box::new(player));
            for position in positions {
                worker.player.as_mut().ok_or("player")?.seek_ms(position)?;
                worker.tick()?;
            }
            worker.stop();
            worker.session.delete("room-1")?;
            server
                .join()
                .map_err(|_| "fixture thread")?
                .map_err(|e| e.to_string())?;

            let shown = |u: &Update| matches!(u, Update::Watched(key, true) if key == "101");
            assert_eq!(updates.try_iter().filter(shown).count(), 1);
            // As Plex counts: a mark, or a report past 90% after one from before it.
            let (mut views, mut underway, mut last) = (0, false, String::new());
            for sent in reports.try_iter() {
                let url = url::Url::parse(&format!("http://pms{sent}"))?;
                if url.path() == "/:/scrobble" {
                    views += 1;
                    continue;
                }
                let query: HashMap<_, _> = url.query_pairs().into_owned().collect();
                let time = query["time"].parse::<u64>()?;
                let end = time >= duration - duration / 10;
                views += u32::from(end && underway);
                underway = !end && time > 0;
                last.clone_from(&query["state"]);
            }
            assert_eq!((views, last.as_str()), (1, "stopped"));
        }
        Ok(())
    }

    #[test]
    fn a_stream_that_ends_short_of_the_length_plex_lists_has_ended() -> Result<()> {
        let mut t = crate::playback::MockVideoSurface::new(16, 16)?.telemetry();
        t.duration_ms = 100_000;
        t.position_ms = 98_700;
        t.state = TransportState::Playing;
        assert_eq!(reached(&t), 98_700);
        t.state = TransportState::Idle;
        assert_eq!(reached(&t), 100_000);
        // One that broke off halfway was not watched to the end.
        t.position_ms = 50_000;
        assert_eq!(reached(&t), 50_000);
        Ok(())
    }
}
