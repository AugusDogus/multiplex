//! Telling Plex how far a title has played, and when it counts as watched.
use super::{Notify, Update, Worker};
use crate::{
    net::{Error, Result, Session, Tuned},
    playback::{PlaybackTelemetry, TransportState, counts_as_watched, reached},
};
use mpx_protocol::MediaKind;
use std::{
    sync::{
        Arc,
        atomic::{AtomicUsize, Ordering},
        mpsc::{self, Sender},
    },
    thread,
    time::{Duration, Instant},
};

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

/// What a report is about.
pub(super) enum About {
    Title(String),
    Channel(Tuned),
}

/// How far something has played, for Plex.
pub(super) struct Report {
    pub(super) session: Session,
    pub(super) about: About,
    pub(super) state: &'static str,
    pub(super) position_ms: u64,
    pub(super) duration_ms: u64,
}

impl Report {
    fn send(&self) -> Result<()> {
        let (state, at, of) = (self.state, self.position_ms, self.duration_ms);
        match &self.about {
            About::Title(key) => self.session.timeline(key, state, at, of),
            About::Channel(tuned) => self.session.live_timeline(tuned, state, at, of),
        }
    }
}

enum Job {
    Send(Box<Report>),
    /// Answers once every report before it was sent.
    Finish(Sender<()>),
}

/// Sends reports in order on a thread of its own, so that a server that does not answer holds up
/// neither the player nor its controls.
pub(super) struct Reports {
    jobs: Sender<Job>,
    waiting: Arc<AtomicUsize>,
}

impl Reports {
    pub(super) fn new(send: Notify) -> Self {
        let (jobs, queue) = mpsc::channel();
        let waiting = Arc::new(AtomicUsize::new(0));
        let left = waiting.clone();
        thread::spawn(move || {
            let mut is_unsaved = false;
            for job in queue {
                let report: Box<Report> = match job {
                    Job::Send(report) => report,
                    Job::Finish(done) => {
                        // Nobody waits any more when the worker is gone.
                        let _ = done.send(());
                        continue;
                    }
                };
                match report.send() {
                    Err(Error::Transport(_)) if is_unsaved => {}
                    Err(Error::Transport(_)) => {
                        is_unsaved = true;
                        send(Update::Unsaved(true));
                    }
                    Err(error) => send(Update::Status(error.to_string())),
                    Ok(()) if is_unsaved => {
                        is_unsaved = false;
                        send(Update::Unsaved(false));
                    }
                    Ok(()) => {}
                }
                left.fetch_sub(1, Ordering::Release);
            }
        });
        Self { jobs, waiting }
    }

    pub(super) fn push(&self, report: Report) {
        self.waiting.fetch_add(1, Ordering::Release);
        if self.jobs.send(Job::Send(Box::new(report))).is_err() {
            self.waiting.fetch_sub(1, Ordering::Release);
        }
    }

    pub(super) fn are_sent(&self) -> bool {
        self.waiting.load(Ordering::Acquire) == 0
    }

    /// Waits until Plex has answered every report.
    pub(super) fn finish(&self) {
        self.finish_within(Duration::MAX);
    }

    pub(super) fn finish_within(&self, limit: Duration) {
        let (done, sent) = mpsc::channel();
        if self.jobs.send(Job::Finish(done)).is_ok() {
            // Reports still on their way go on without anybody waiting.
            let _ = sent.recv_timeout(limit);
        }
    }
}

impl Worker {
    pub(super) fn report(&mut self, stopped: bool) {
        self.reported = Instant::now();
        if let Some(report) = self.due_report(stopped) {
            self.reports.push(report);
        }
    }

    pub(super) fn due_report(&mut self, stopped: bool) -> Option<Report> {
        if !self.played {
            return None;
        }
        let t = if self.has_stopped() {
            self.standing()?
        } else {
            self.player.as_ref()?.telemetry()
        };
        if let Some(tuned) = &self.tuned {
            return (!stopped).then(|| self.channel_report(tuned, t.state));
        }
        if !matches!(
            t.media_kind,
            MediaKind::Movie | MediaKind::Tv | MediaKind::Music
        ) || t.duration_ms == 0
        {
            return None;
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
        Some(Report {
            session: self.session.clone(),
            about: About::Title(self.playing_key.clone()),
            state,
            position_ms: position,
            duration_ms: t.duration_ms,
        })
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
        io::Write,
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
            worker.reports.finish();
            assert_eq!(resume(worker)?, Some(25_200));

            // Once the title plays, its position counts.
            let player = worker.player.as_mut().ok_or("player")?;
            player.seek_ms(40_000)?;
            player.play()?;
            worker.tick()?;
            worker.reports.finish();
            assert!(resume(worker)?.is_some_and(|ms| ms >= 40_000));
            Ok(())
        })
    }

    #[test]
    fn the_next_title_waits_for_the_answer_but_not_for_long() -> TestResult {
        with_fixture(|worker, _| {
            let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
            worker.session.endpoint.connection.uri = format!("http://{}", listener.local_addr()?);
            let player = worker.player.as_mut().ok_or("player")?;
            player.seek_ms(40_000)?;
            worker.played = true;
            worker.report(true);
            let (mut server, _) = listener.accept()?;
            // It heard of the stop, and says nothing.
            let from = Instant::now();
            worker.reports.finish_within(Duration::from_millis(100));
            assert!(from.elapsed() >= Duration::from_millis(100));
            assert!(from.elapsed() < Duration::from_secs(5));
            assert!(!worker.reports.are_sent());
            write!(server, "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n")?;
            worker.reports.finish_within(Duration::from_secs(60));
            assert!(worker.reports.are_sent());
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
