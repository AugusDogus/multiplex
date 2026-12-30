//! Whether the connected server answers. One that does is never polled: it is asked only after a
//! request of the app got no answer, or takes long to get one, and then until it answers again.
use super::{
    Command, Update, Worker,
    account::{Opened, Reached, Reacher},
};
use crate::{
    net::Session,
    reach::{Why, identity_limit},
};
use std::{
    sync::mpsc::{self, Receiver, TryRecvError},
    thread,
    time::{Duration, Instant},
};

/// How long a server has to stay away before that is more than one lost request.
const DOUBT: Duration = Duration::from_secs(1);
/// How often it is asked while a title stands still although it answers.
const HURRIED: Duration = Duration::from_secs(4);

/// The server answers.
pub(super) enum Answered {
    /// It was never away.
    Fine,
    Back,
    /// It is somewhere else by now, or the viewer chose another one.
    Moved(Box<Opened>),
}

#[derive(Default)]
pub(super) struct Watch {
    probe: Option<Receiver<Result<(), Why>>>,
    asked: Option<Instant>,
    gone: Option<Box<Reacher>>,
    is_refused: bool,
}

impl Watch {
    /// Before the server was found, while what was there last time shows.
    pub(super) fn starting(reacher: Reacher, session: &Session) -> Self {
        session.pulse().found(false);
        Self {
            gone: Some(Box::new(reacher)),
            ..Self::default()
        }
    }

    pub(super) fn is_gone(&self) -> bool {
        self.gone.is_some()
    }

    /// Whether the server is only looked for, and may be there any moment.
    pub(super) fn is_quiet(&self) -> bool {
        self.gone.as_ref().is_some_and(|gone| gone.is_quiet())
    }

    /// Whether plex.tv takes the sign-in no more.
    pub(super) fn is_refused(&self) -> bool {
        self.is_refused
    }

    /// Looks after the server once, and says when it answers. With `is_hurried`, somebody is looking at
    /// a picture that stands still.
    pub(super) fn poll(
        &mut self,
        session: &Session,
        is_hurried: bool,
        now: Instant,
    ) -> Option<Answered> {
        if let Some(reacher) = &mut self.gone {
            return match reacher.poll(false, is_hurried, now)? {
                Reached::Same => Some(self.back(session)),
                Reached::Open(opened) => {
                    self.gone = None;
                    Some(Answered::Moved(opened))
                }
                Reached::Refused => {
                    self.is_refused = true;
                    None
                }
                // Only the viewer does any of these.
                Reached::SignedOut | Reached::Closed => None,
            };
        }
        if let Some(probe) = &self.probe {
            let answer = match probe.try_recv() {
                Err(TryRecvError::Empty) => return None,
                Err(TryRecvError::Disconnected) => Err(Why::Server),
                Ok(answer) => answer,
            };
            self.probe = None;
            session.pulse().found(answer.is_ok());
            return match answer {
                Ok(()) => Some(Answered::Fine),
                Err(why) => {
                    self.gone = Some(Box::new(Reacher::lost(session, why)));
                    None
                }
            };
        }
        let is_overdue = |at: Instant| now.saturating_duration_since(at) >= HURRIED;
        if session.pulse().is_in_doubt(now) || (is_hurried && self.asked.is_none_or(is_overdue)) {
            self.asked = Some(now);
            self.probe = Some(ask(session.clone()));
        }
        None
    }

    fn back(&mut self, session: &Session) -> Answered {
        session.pulse().found(true);
        self.gone = None;
        Answered::Back
    }

    /// Looks for a server that is gone while the viewer waits for it. It may be back already.
    fn look_now(&mut self, session: &Session) -> Option<Answered> {
        let reacher = self.gone.as_mut()?;
        if !session.is_on_disk() && session.answers(identity_limit(0)).is_ok() {
            return Some(self.back(session));
        }
        reacher.try_again(false);
        None
    }
}

fn ask(session: Session) -> Receiver<Result<(), Why>> {
    let (tx, answer) = mpsc::channel();
    thread::spawn(move || {
        let began = Instant::now();
        let mut answer = session.answers(identity_limit(0));
        while answer.is_err() && began.elapsed() < DOUBT {
            thread::sleep(DOUBT / 4);
            answer = session.answers(identity_limit(0));
        }
        let _ = tx.send(answer);
    });
    answer
}

impl Worker {
    /// Does what waited for the server once it answers again, and says how it stands until then.
    pub(super) fn follow_server(&mut self) {
        let stands = self.goes_on();
        let now = Instant::now();
        if let Some(answered) = self.watch.poll(&self.session, stands, now) {
            self.answered(answered, stands);
        }
        // Once there is something to say, or the server is there.
        if !self.watch.is_quiet() {
            for pressed in std::mem::take(&mut self.pressed) {
                self.obey(pressed);
            }
        }
        if let Some(state) = self.watch.gone.as_mut().and_then(|gone| gone.news()) {
            (self.send)(Update::Gone(Some(state)));
        }
    }

    /// Looks for a server that is gone because the viewer asks something of it.
    pub(super) fn look_now(&mut self) {
        if let Some(answered) = self.watch.look_now(&self.session) {
            self.answered(answered, false);
        }
    }

    fn answered(&mut self, answered: Answered, stands: bool) {
        let was_gone = !matches!(answered, Answered::Fine);
        if let Answered::Moved(opened) = answered {
            self.move_to(*opened);
        }
        if stands && self.has_stopped() {
            self.go_on_by_itself(was_gone);
        }
        if was_gone {
            (self.send)(Update::Gone(None));
            (self.send)(Update::RetrySync);
            self.send_places();
        }
    }

    /// What the viewer does about a server that does not answer.
    pub(super) fn reach_out(&mut self, command: Command) {
        let Some(reacher) = &mut self.watch.gone else {
            return;
        };
        match command {
            Command::TryAgain { restart } => reacher.try_again(restart),
            Command::OpenServer(id) => reacher.pick(id),
            _ => {}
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
        assert!(matches!(answered, Answered::Fine) && !watch.is_gone());

        status.store(503, Ordering::Release);
        assert!(session.home_hubs().is_err());
        assert!(wait(&mut watch, &session, Watch::is_gone)?.is_none());
        status.store(0, Ordering::Release);
        let answered = wait(&mut watch, &session, |_| false)?.ok_or("gone")?;
        assert!(matches!(answered, Answered::Back) && !watch.is_gone());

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
    fn a_server_at_another_address_is_found_through_plex_tv() -> TestResult {
        let origin = plex(|_, _| None)?;
        let mut session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let address = std::net::TcpListener::bind("127.0.0.1:0")?.local_addr()?;
        session.endpoint.connection.uri = format!("http://{address}");
        assert!(session.home_hubs().is_err());
        let mut watch = Watch::default();
        let answered = wait(&mut watch, &session, |_| false)?.ok_or("gone")?;
        let Answered::Moved(opened) = answered else {
            return Err("it is not there".into());
        };
        assert_eq!(opened.0.endpoint.connection.uri, origin);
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
