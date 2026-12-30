//! Telling Plex how far a title has played, and when it counts as watched.
use super::{Notify, Update, Worker};
use crate::{
    metadata::keeps_place,
    net::{Error, Result, Session, Tuned, now_ms},
    places::{Known, Place},
    playback::{PlaybackTelemetry, TransportState, counts_as_watched, reached},
};
use mpx_protocol::MediaKind;
use std::{
    sync::{
        Arc, Mutex, PoisonError,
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
    /// Its key, its kind, and what the server had of it when it was opened.
    Title(String, MediaKind, Option<Known>),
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
            About::Title(key, ..) => self.session.timeline(key, state, at, of),
            About::Channel(tuned) => self.session.live_timeline(tuned, state, at, of),
        }
    }

    /// What to keep of it for a server that does not hear it. `heard` is the last that it did.
    fn place(&self, at_ms: u64, heard: Option<&(String, u64)>) -> Option<Place> {
        let About::Title(key, kind, known) = &self.about else {
            return None;
        };
        let watched = counts_as_watched(*kind, self.position_ms, self.duration_ms);
        if !watched && !keeps_place(*kind, self.duration_ms) {
            return None;
        }
        // A place from before is still not known there.
        let known = self.session.places().get(key).map_or(*known, |p| p.known);
        let heard = heard.filter(|(heard, _)| heard == key);
        Some(Place {
            key: key.clone(),
            offset_ms: self.position_ms,
            duration_ms: self.duration_ms,
            watched,
            at_ms,
            known: match (known, heard) {
                (Some(known), Some((_, offset_ms))) => Some(Known {
                    offset_ms: *offset_ms,
                    ..known
                }),
                _ => known,
            },
        })
    }
}

enum Job {
    Send(Box<Report>, u64),
    /// Tells the server to let go of what it held for a stream that is closed.
    Release(Box<dyn FnOnce() -> Result<()> + Send>),
    /// Answers once every report before it was sent.
    Finish(Sender<()>),
}

/// Sends reports in order on a thread of its own, so that a server that does not answer holds up
/// neither the player nor its controls.
pub(super) struct Reports {
    jobs: Sender<Job>,
    waiting: Arc<AtomicUsize>,
    /// The title and place that Plex took last.
    heard: Arc<Mutex<Option<(String, u64)>>>,
    send: Notify,
}

impl Reports {
    pub(super) fn new(send: Notify) -> Self {
        let (jobs, queue) = mpsc::channel();
        let waiting = Arc::new(AtomicUsize::new(0));
        let left = waiting.clone();
        let heard = Arc::new(Mutex::new(None));
        let (last, notify) = (heard.clone(), send.clone());
        thread::spawn(move || {
            let mut is_unsaved = false;
            for job in queue {
                let (report, at_ms) = match job {
                    Job::Send(report, at_ms) => (report, at_ms),
                    Job::Release(release) => {
                        // One that is gone holds nothing.
                        if let Err(error) = release()
                            && !error.is_lost()
                        {
                            send(Update::Status(error.to_string()));
                        }
                        left.fetch_sub(1, Ordering::Release);
                        continue;
                    }
                    Job::Finish(done) => {
                        // Nobody waits any more when the worker is gone.
                        let _ = done.send(());
                        continue;
                    }
                };
                let answer = report.send();
                let places = report.session.places();
                let mut last = last.lock().unwrap_or_else(PoisonError::into_inner);
                let kept = match (&answer, &report.about) {
                    (Ok(()), About::Title(key, ..)) => {
                        *last = Some((key.clone(), report.position_ms));
                        places.forget(key, at_ms)
                    }
                    (Err(error), _) if is_unheard(error) => report
                        .place(at_ms, last.as_ref())
                        .map_or(Ok(()), |place| places.keep(place)),
                    _ => Ok(()),
                };
                drop(last);
                if let Err(error) = kept {
                    send(Update::Status(error.to_string()));
                }
                match answer {
                    Err(error) if !is_unheard(&error) => send(Update::Status(error.to_string())),
                    answer if answer.is_err() != is_unsaved => {
                        is_unsaved = answer.is_err();
                        send(Update::Unsaved(is_unsaved));
                    }
                    _ => {}
                }
                left.fetch_sub(1, Ordering::Release);
            }
        });
        Self {
            jobs,
            waiting,
            heard,
            send: notify,
        }
    }

    pub(super) fn push(&self, report: Report) {
        let at_ms = now_ms();
        // Kept before it is sent: the app may close before there is an answer.
        if report.state == "stopped" {
            let heard = self.heard.lock().unwrap_or_else(PoisonError::into_inner);
            if let Some(place) = report.place(at_ms, heard.as_ref())
                && let Err(error) = report.session.places().keep(place)
            {
                (self.send)(Update::Status(error.to_string()));
            }
        }
        self.add(Job::Send(Box::new(report), at_ms));
    }

    /// Has `release` run after everything before it.
    pub(super) fn release(&self, release: impl FnOnce() -> Result<()> + Send + 'static) {
        self.add(Job::Release(Box::new(release)));
    }

    fn add(&self, job: Job) {
        self.waiting.fetch_add(1, Ordering::Release);
        if self.jobs.send(job).is_err() {
            self.waiting.fetch_sub(1, Ordering::Release);
        }
    }

    pub(super) fn are_sent(&self) -> bool {
        self.waiting.load(Ordering::Acquire) == 0
    }

    /// Waits until Plex has answered every report.
    #[cfg(test)]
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

/// Whether a report did not get to where it is kept, so that it has to be sent again.
fn is_unheard(error: &Error) -> bool {
    error.is_lost() || matches!(error, Error::Status(_, 500..))
}

impl Worker {
    /// Tells the server the places it has not heard of, once nothing plays: hearing of a stop, it
    /// breaks off whatever it sends to the viewer.
    pub(super) fn send_places(&mut self) {
        let is_busy = self.sending.as_ref().is_some_and(|t| !t.is_finished());
        let places = self.session.places().clone();
        // A report on its way may bring one of them there, and both would count two views.
        let is_told = self.reports.are_sent();
        if self.player.is_some() || is_busy || !is_told || places.is_empty() {
            return;
        }
        let (session, send) = (self.session.clone(), self.send.clone());
        self.sending = Some(thread::spawn(move || {
            let mut is_changed = false;
            for place in places.all() {
                match place.settle(&session) {
                    Ok(_) => {
                        is_changed = true;
                        if let Err(error) = places.forget(&place.key, place.at_ms) {
                            send(Update::Status(error.to_string()));
                        }
                    }
                    Err(error) if error.is_lost() => break,
                    // Another title may fare better, and this one the next time.
                    Err(_) => {}
                }
            }
            is_changed
        }));
    }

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
        let key = self.playing_key.clone();
        Some(Report {
            session: self.session.clone(),
            about: About::Title(key, t.media_kind, self.known),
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
            tests::{TestResult, films, with_fixture},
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

    /// An address where nobody answers.
    fn nowhere() -> std::io::Result<String> {
        let address = std::net::TcpListener::bind("127.0.0.1:0")?.local_addr()?;
        Ok(format!("http://{address}"))
    }

    #[test]
    fn a_title_left_while_the_server_is_gone_keeps_its_place() -> TestResult {
        with_fixture(|worker, fixture| {
            let there = |worker: &Worker| -> Result<Option<u64>> {
                Ok(worker.session.title_there("101")?.view_offset)
            };
            worker.session.timeline("101", "paused", 25_200, 120_000)?;
            let [film, _] = films(worker)?;
            worker.load(&film, None)?;
            let uri = worker.session.endpoint.connection.uri.clone();
            worker.session.endpoint.connection.uri = nowhere()?;
            worker.player.as_mut().ok_or("player")?.seek_ms(60_000)?;
            worker.stop();
            worker.reports.finish();
            let left = |update| matches!(update, Update::Left(key, 60_000) if key == "101");
            assert!(fixture.updates.try_iter().any(left));
            // Nobody answers yet, so it is kept for later.
            worker.send_places();
            worker
                .sending
                .take()
                .ok_or("idle")?
                .join()
                .map_err(|_| "sending")?;
            let kept = worker.session.places().get("101").ok_or("lost")?;
            assert_eq!((kept.offset_ms, kept.watched), (60_000, false));

            worker.session.endpoint.connection.uri = uri;
            assert_ne!(there(worker)?, Some(60_000));
            worker.send_places();
            let sent = worker.sending.take().ok_or("idle")?;
            assert!(sent.join().map_err(|_| "sending")?);
            assert_eq!(there(worker)?, Some(60_000));
            assert!(worker.session.places().is_empty());
            Ok(())
        })
    }

    #[test]
    fn a_title_goes_on_from_a_place_the_server_never_heard_of() -> TestResult {
        with_fixture(|worker, _| {
            let [film, _] = films(worker)?;
            worker.load(&film, None)?;
            let uri = worker.session.endpoint.connection.uri.clone();
            worker.session.endpoint.connection.uri = nowhere()?;
            worker.player.as_mut().ok_or("player")?.seek_ms(60_000)?;
            worker.stop();
            worker.session.endpoint.connection.uri = uri;
            // The tile it is played from can be older than that.
            worker.load(&film, None)?;
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(tel.position_ms, 60_000);
            // The first report from there is news to the server.
            worker.reports.finish();
            assert!(worker.session.places().is_empty());
            Ok(())
        })
    }

    #[test]
    fn what_the_server_has_to_hear_shows_already() -> TestResult {
        with_fixture(|worker, _| {
            worker.session.timeline("101", "paused", 25_200, 120_000)?;
            let places = worker.session.places();
            places.keep(Place {
                key: "101".into(),
                offset_ms: 60_000,
                duration_ms: 120_000,
                watched: false,
                at_ms: now_ms(),
                known: None,
            })?;
            let page = worker.session.item_page("101")?;
            assert_eq!(page.item.view_offset, Some(60_000));
            let recent = worker.session.continue_watching()?.ok_or("nothing")?;
            assert_eq!(resume_ms(&recent.items[0]), 60_000);
            // The server is asked for what it has itself.
            let there = worker.session.title_there("101")?;
            assert_eq!(there.view_offset, Some(25_200));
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
            worker.session.leave("room-1")?;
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
