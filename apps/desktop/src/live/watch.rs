//! Whether the connected server answers. One that does is never polled: it is asked only after a
//! request of the app got no answer, or takes long to get one, and then until it answers again.
use super::{Update, Worker};
use crate::{
    net::Session,
    reach::{Why, delay, identity_limit},
};
use std::{
    sync::mpsc::{self, Receiver, TryRecvError},
    thread,
    time::{Duration, Instant},
};

/// How long a server has to stay away before that is more than one lost request.
const DOUBT: Duration = Duration::from_secs(1);
/// How often it is asked while a title stands still for it.
const HURRIED: Duration = Duration::from_secs(4);

struct Gone {
    tries: u32,
    due: Instant,
}

/// The server answers, and whether it was gone before that.
pub(super) struct Answered {
    pub(super) was_gone: bool,
}

#[derive(Default)]
pub(super) struct Watch {
    probe: Option<Receiver<Result<(), Why>>>,
    asked: Option<Instant>,
    gone: Option<Gone>,
}

impl Watch {
    pub(super) fn is_gone(&self) -> bool {
        self.gone.is_some()
    }

    /// Looks after the server once, and says when it answers. With `is_hurried`, somebody is looking at
    /// a picture that stands still.
    pub(super) fn poll(
        &mut self,
        session: &Session,
        is_hurried: bool,
        now: Instant,
    ) -> Option<Answered> {
        if let Some(probe) = &self.probe {
            let answer = match probe.try_recv() {
                Err(TryRecvError::Empty) => return None,
                Err(TryRecvError::Disconnected) => Err(Why::Server),
                Ok(answer) => answer,
            };
            self.probe = None;
            return self.heard(session, answer, now);
        }
        let is_due = match &self.gone {
            Some(gone) => now >= gone.due,
            None => session.pulse().is_in_doubt(now),
        };
        let is_overdue = |at: Instant| now.saturating_duration_since(at) >= HURRIED;
        if is_due || (is_hurried && self.asked.is_none_or(is_overdue)) {
            self.asked = Some(now);
            self.probe = Some(self.ask(session.clone()));
        }
        None
    }

    fn heard(
        &mut self,
        session: &Session,
        answer: Result<(), Why>,
        now: Instant,
    ) -> Option<Answered> {
        session.pulse().found(answer.is_ok());
        if answer.is_ok() {
            let was_gone = self.gone.take().is_some();
            return Some(Answered { was_gone });
        }
        let tries = self.gone.as_ref().map_or(0, |gone| gone.tries + 1);
        let due = now + delay(tries);
        self.gone = Some(Gone { tries, due });
        None
    }

    /// Looks for a server that is gone while the viewer waits for it. It may be back already.
    fn look_now(&mut self, session: &Session) -> Option<Answered> {
        self.is_gone().then_some(())?;
        self.probe = None;
        self.heard(session, session.answers(identity_limit(0)), Instant::now())
    }

    fn ask(&self, session: Session) -> Receiver<Result<(), Why>> {
        let (tx, answer) = mpsc::channel();
        let patience = if self.is_gone() {
            Duration::ZERO
        } else {
            DOUBT
        };
        let limit = identity_limit(self.gone.as_ref().map_or(0, |gone| gone.tries));
        thread::spawn(move || {
            let began = Instant::now();
            let mut answer = session.answers(limit);
            while answer.is_err() && began.elapsed() < patience {
                thread::sleep(DOUBT / 4);
                answer = session.answers(limit);
            }
            let _ = tx.send(answer);
        });
        answer
    }
}

impl Worker {
    /// Does what waited for the server once it answers again.
    pub(super) fn follow_server(&mut self) {
        let stands = self.goes_on();
        let now = Instant::now();
        if let Some(answered) = self.watch.poll(&self.session, stands, now) {
            if stands {
                self.go_on_by_itself(answered.was_gone);
            }
            self.catch_up(&answered);
        }
    }

    /// Looks for a server that is gone because the viewer asks something of it.
    pub(super) fn look_now(&mut self) {
        if let Some(answered) = self.watch.look_now(&self.session) {
            self.catch_up(&answered);
        }
    }

    fn catch_up(&mut self, answered: &Answered) {
        if answered.was_gone {
            (self.send)(Update::RetrySync);
            self.send_places();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        live::tests::{TestResult, plex},
        net::Client,
    };
    use std::sync::{
        Arc,
        atomic::{AtomicU16, AtomicUsize, Ordering},
    };

    /// Polls until the server is said to answer, or `until` holds.
    fn wait(
        watch: &mut Watch,
        session: &Session,
        until: impl Fn(&Watch) -> bool,
    ) -> TestResult<Option<Answered>> {
        let began = Instant::now();
        while began.elapsed() < Duration::from_secs(10) {
            if let Some(answered) = watch.poll(session, false, Instant::now()) {
                return Ok(Some(answered));
            }
            if until(watch) {
                return Ok(None);
            }
            thread::sleep(Duration::from_millis(5));
        }
        Err("nothing happened".into())
    }

    #[test]
    fn only_a_server_that_stays_away_is_gone_and_a_healthy_one_is_left_alone() -> TestResult {
        let status = Arc::new(AtomicU16::new(0));
        let asked = Arc::new(AtomicUsize::new(0));
        let (now, count) = (status.clone(), asked.clone());
        let origin = plex(move |_, path| {
            if path == "/identity" {
                count.fetch_add(1, Ordering::AcqRel);
            }
            let status = now.load(Ordering::Acquire);
            let is_cloud = path.starts_with("/api/");
            (status > 0 && !is_cloud).then(|| (status, serde_json::json!({})))
        })?;
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let mut watch = Watch::default();
        let before = asked.load(Ordering::Acquire);
        session.home_hubs()?;
        for _ in 0..20 {
            assert!(watch.poll(&session, false, Instant::now()).is_none());
        }
        assert_eq!(asked.load(Ordering::Acquire), before);

        // One request is lost, and the next is answered.
        status.store(503, Ordering::Release);
        assert!(session.home_hubs().is_err());
        status.store(0, Ordering::Release);
        let answered = wait(&mut watch, &session, Watch::is_gone)?.ok_or("gone")?;
        assert!(!answered.was_gone && !watch.is_gone());

        status.store(503, Ordering::Release);
        assert!(session.home_hubs().is_err());
        assert!(wait(&mut watch, &session, Watch::is_gone)?.is_none());
        status.store(0, Ordering::Release);
        let answered = wait(&mut watch, &session, |_| false)?.ok_or("gone")?;
        assert!(answered.was_gone && !watch.is_gone());

        // Nothing is asked of one that is gone, until the viewer does.
        status.store(503, Ordering::Release);
        assert!(session.home_hubs().is_err());
        assert!(wait(&mut watch, &session, Watch::is_gone)?.is_none());
        assert!(watch.look_now(&session).is_none());
        status.store(0, Ordering::Release);
        assert!(session.home_hubs().is_err());
        assert!(watch.look_now(&session).is_some());
        session.home_hubs()?;

        // A refusal is an answer.
        status.store(404, Ordering::Release);
        assert!(session.item_page("7").is_err());
        assert!(watch.poll(&session, false, Instant::now()).is_none());
        assert!(watch.probe.is_none());
        Ok(())
    }

    #[test]
    fn a_silent_server_is_doubted_before_the_request_is_given_up() -> TestResult {
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = plex(|_, _| None)?;
        let mut session = Client::new(Some(&origin))?.connect_with_token("account")?;
        session.endpoint.connection.uri = format!("http://{}", listener.local_addr()?);
        let asking = session.clone();
        let request = thread::spawn(move || asking.home_hubs().is_err());
        let mut watch = Watch::default();
        assert!(wait(&mut watch, &session, Watch::is_gone)?.is_none());
        assert!(!request.is_finished());
        drop(listener);
        assert!(request.join().map_err(|_| "request")?);
        Ok(())
    }
}
