//! Opening the account: its server is waited for with the sign-in kept.
use super::{Command, Update};
use crate::{
    catalog::Catalog,
    downloads::Login,
    net::{Client, Error, LateServers, Result, Session},
    reach::{Choice, Next, PATIENCE, Picked, Reaching, Unreached, Why, delay, identity_limit},
    state::SignIn,
};
use std::{
    sync::mpsc::{self, Receiver, RecvTimeoutError, Sender},
    thread,
    time::{Duration, Instant},
};

pub(super) type Opened = (Session, Catalog, LateServers);

/// What waiting for the account's server came to.
pub(super) enum Reached {
    Open(Box<Opened>),
    /// The server that was open answers again, where it was.
    Same,
    /// A 401 from plex.tv. Nothing else gives the sign-in up, not even one from the server.
    Refused,
    SignedOut,
    /// The app is closing.
    Closed,
}

/// Everything the first page needs, from `wanted` or else the first server that answers.
fn open_account(client: &Client, token: &str, wanted: Option<&str>) -> Result<Opened> {
    match try_account(client, token, wanted) {
        // plex.tv may have a newer access token for a server that refuses this one.
        Err(Error::Unreached(u)) if u.why == Why::Refused => try_account(client, token, wanted),
        opened => opened,
    }
}

fn try_account(client: &Client, token: &str, wanted: Option<&str>) -> Result<Opened> {
    let (session, late) = client
        .connect(token, wanted)
        .map_err(Unreached::from_plex)?;
    let catalog = match session.launch_catalog() {
        Ok(catalog) => catalog,
        Err(e) => {
            // It said who it is, but it cannot be opened.
            let endpoint = &session.endpoint;
            let id = endpoint.machine_identifier.clone();
            let late: Vec<_> = late.iter().filter_map(|(_, server)| server).collect();
            let servers = session.servers.iter().chain(&late);
            return Err(Unreached {
                why: match e {
                    Error::Transport(_) => Why::Server,
                    Error::Status(_, 401) => Why::Refused,
                    _ => Why::ServerError,
                },
                server: Some((id.clone(), endpoint.server_name.clone())),
                servers: servers
                    .map(|s| Choice {
                        machine_id: s.endpoint.machine_identifier.clone(),
                        name: s.endpoint.server_name.clone(),
                        reachable: s.endpoint.machine_identifier != id,
                    })
                    .collect(),
            }
            .into());
        }
    };
    Ok((session, catalog, late))
}

/// How often plex.tv is asked where a server that was open is by now.
const ASKS_PLEX_EVERY: Duration = Duration::from_secs(30);
/// How often a server is looked for while a title stands still for it.
const HURRIED: Duration = Duration::from_secs(4);

/// The tries to reach the account's server, further apart each time. Each of them runs on a thread of
/// its own, so the viewer can sign out, choose a server or close the app at any moment.
pub(super) struct Reacher {
    client: Client,
    token: String,
    wanted: Option<String>,
    /// The server as it was open, which is looked for where it was before plex.tv is asked.
    known: Option<Session>,
    tx: Sender<(u32, Result<Reached>)>,
    answers: Receiver<(u32, Result<Reached>)>,
    last_id: u32,
    began: Instant,
    tries: u32,
    current: Option<u32>,
    /// The server picked from the list, tried beside the wanted one.
    picked: Option<u32>,
    due: Instant,
    asked: Instant,
    asked_plex: Option<Instant>,
    ready: Option<Reached>,
    state: Reaching,
    shown: Option<Reaching>,
}

impl Reacher {
    /// Opens the account of `login`, or whichever server answers first without one.
    pub(super) fn start(client: &Client, token: &str, login: Option<Login>) -> Self {
        let (names, wanted) = login.map_or((None, None), |login| {
            let names = (login.server_name, login.user_name);
            (Some(names), Some(login.scope.server))
        });
        let (server, user) = names.unwrap_or_default();
        Self::new(client, token, wanted, None, Reaching::first(server, user))
    }

    /// Looks for a server that was open and does not answer any more.
    pub(super) fn lost(session: &Session, why: Why) -> Self {
        let user = session.user.name().to_owned();
        let name = session.endpoint.server_name.clone();
        let state = Reaching {
            failure: Some(session.unreached(why)),
            ..Reaching::first(Some(name), Some(user))
        };
        let wanted = session.endpoint.machine_identifier.clone();
        let (client, token) = session.sign_in();
        Self::new(client, token, Some(wanted), Some(session.clone()), state)
    }

    /// Looks for a server that shows only as it was when it was open last.
    pub(super) fn again(session: &Session) -> Self {
        let (name, user) = (&session.endpoint.server_name, session.user.name());
        let state = Reaching::first(Some(name.clone()), Some(user.to_owned()));
        let wanted = session.endpoint.machine_identifier.clone();
        let (client, token) = session.sign_in();
        Self::new(client, token, Some(wanted), None, state)
    }

    /// Whether there is nothing to say about it yet.
    pub(super) fn is_quiet(&self) -> bool {
        !self.state.has_card()
    }

    fn new(
        client: &Client,
        token: &str,
        wanted: Option<String>,
        known: Option<Session>,
        state: Reaching,
    ) -> Self {
        let (tx, answers) = mpsc::channel();
        let now = Instant::now();
        let mut reacher = Self {
            client: client.clone(),
            token: token.to_owned(),
            wanted,
            known,
            tx,
            answers,
            last_id: 0,
            began: now,
            tries: 0,
            current: None,
            picked: None,
            due: now,
            asked: now,
            asked_plex: None,
            ready: None,
            state,
            shown: None,
        };
        reacher.ask(now);
        reacher
    }

    fn ask(&mut self, now: Instant) {
        self.asked = now;
        let asks_plex = self
            .asked_plex
            .is_none_or(|at| now.saturating_duration_since(at) >= ASKS_PLEX_EVERY);
        if asks_plex {
            self.asked_plex = Some(now);
        }
        let known = self
            .known
            .clone()
            .map(|session| (session, self.state.failure.clone(), asks_plex));
        self.current = Some(self.spawn(self.tries, self.wanted.clone(), known));
    }

    fn spawn(
        &mut self,
        tries: u32,
        wanted: Option<String>,
        known: Option<(Session, Option<Unreached>, bool)>,
    ) -> u32 {
        self.last_id += 1;
        let (id, tx, token) = (self.last_id, self.tx.clone(), self.token.clone());
        let limit = identity_limit(tries);
        let client = self.client.clone().with_identity_limit(limit);
        thread::spawn(move || {
            let opened = || open_account(&client, &token, wanted.as_deref());
            let opened = || opened().map(|opened| Reached::Open(Box::new(opened)));
            let answer = match known {
                None => opened(),
                Some((session, before, asks_plex)) => match session.answers(limit) {
                    Ok(()) => Ok(Reached::Same),
                    Err(why) => match asks_plex.then(opened) {
                        Some(Ok(moved)) => Ok(moved),
                        // plex.tv lists it, and which others answer.
                        Some(Err(Error::Unreached(u))) if u.server.is_some() => {
                            Err(Error::Unreached(u))
                        }
                        // It is this server that is missed, whatever became of plex.tv.
                        _ => Err(Unreached {
                            why,
                            ..before.unwrap_or_else(|| session.unreached(why))
                        }
                        .into()),
                    },
                },
            };
            let _ = tx.send((id, answer));
        });
        id
    }

    /// Asks again now. `restart` also gives up on a try under way.
    pub(super) fn try_again(&mut self, restart: bool) {
        if restart {
            self.current = None;
        }
        self.due = Instant::now();
    }

    pub(super) fn pick(&mut self, id: String) {
        self.picked = Some(self.spawn(1, Some(id.clone()), None));
        self.state.picked = Some(Picked::Opening(id));
    }

    fn drop_pick(&mut self) {
        self.picked = None;
        self.state.picked = None;
    }

    /// Goes on, and says what came of it once there is something. While `held`, only a server that was
    /// picked opens. With `hurried`, somebody looks at a picture that stands still.
    pub(super) fn poll(&mut self, held: bool, hurried: bool, now: Instant) -> Option<Reached> {
        while let Ok((id, answer)) = self.answers.try_recv() {
            let is_pick = Some(id) == self.picked;
            if !is_pick && Some(id) != self.current {
                continue;
            }
            match answer {
                Ok(reached) if is_pick || !held => return Some(reached),
                Ok(reached) => {
                    self.current = None;
                    self.ready = Some(reached);
                }
                Err(Error::Status(_, 401)) => return Some(Reached::Refused),
                Err(_) if is_pick => {
                    self.picked = None;
                    if let Some(Picked::Opening(id)) = self.state.picked.take() {
                        self.state.picked = Some(Picked::Failed(id));
                    }
                }
                Err(e) => {
                    self.current = None;
                    self.due = now + delay(self.tries);
                    self.tries = self.tries.saturating_add(1);
                    self.state.failure = Some(match e {
                        Error::Unreached(unreached) => *unreached,
                        _ => Unreached::plex(Why::PlexError),
                    });
                }
            }
        }
        if hurried {
            self.due = self.due.min(self.asked + HURRIED);
        }
        if !held {
            if self.ready.is_some() {
                return self.ready.take();
            }
            if self.current.is_none() && now >= self.due {
                self.ask(now);
            }
        }
        self.state.slow |= self.state.failure.is_none() && self.began.elapsed() >= PATIENCE;
        let left = self.due.saturating_duration_since(now);
        self.state.next = if self.current.is_some() || self.ready.is_some() {
            Next::Trying
        } else {
            Next::Waiting(left.as_millis().div_ceil(1000) as u64)
        };
        None
    }

    /// How it stands, if that is not what was said last.
    pub(super) fn news(&mut self) -> Option<Box<Reaching>> {
        (self.shown.as_ref() != Some(&self.state)).then(|| {
            self.shown = Some(self.state.clone());
            Box::new(self.state.clone())
        })
    }
}

/// Tries to open the account until it does.
pub(super) fn reach(
    client: &Client,
    token: &str,
    login: Option<Login>,
    rx: &Receiver<Command>,
    send: &dyn Fn(Update),
) -> Reached {
    let mut reacher = Reacher::start(client, token, login);
    let mut held = false;
    loop {
        match rx.recv_timeout(Duration::from_millis(50)) {
            Ok(Command::Stop) | Err(RecvTimeoutError::Disconnected) => return Reached::Closed,
            Ok(Command::SignOut) => return Reached::SignedOut,
            Ok(Command::TryAgain { restart }) if !held => reacher.try_again(restart),
            Ok(Command::HoldReaching(on)) => {
                held = on;
                reacher.drop_pick();
            }
            Ok(Command::OpenServer(id)) => reacher.pick(id),
            Ok(_) | Err(RecvTimeoutError::Timeout) => {}
        }
        if let Some(reached) = reacher.poll(held, false, Instant::now()) {
            return reached;
        }
        if let Some(state) = reacher.news() {
            send(Update::SignIn(SignIn::Reaching(state)));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::live::{
        Notify, run,
        tests::{TestResult, plex},
    };
    use std::sync::{Arc, Mutex};

    #[test]
    fn sign_in_canceled_while_offline_waits_for_a_retry() -> TestResult {
        // Nothing listens here once the listener is dropped.
        let addr = std::net::TcpListener::bind("127.0.0.1:0")?.local_addr()?;
        let client = Client::new(Some(&format!("http://{addr}")))?;
        let (commands, rx) = mpsc::channel();
        let (tx, updates) = mpsc::channel();
        let send: Notify = Arc::new(move |update| {
            let _ = tx.send(update);
        });
        let worker = thread::spawn(move || run(client, None, &rx, send));
        let delayed = || -> TestResult {
            loop {
                if let Update::SignInDelayed(_) = updates.recv_timeout(Duration::from_secs(5))? {
                    return Ok(());
                }
            }
        };
        delayed()?;
        commands.send(Command::CancelSignIn)?;
        assert!(updates.recv_timeout(Duration::from_millis(300)).is_err());
        commands.send(Command::SignIn)?;
        delayed()?;
        commands.send(Command::Stop)?;
        worker.join().map_err(|_| "worker")??;
        Ok(())
    }

    #[test]
    fn an_approved_pin_survives_a_server_that_cannot_be_reached() -> TestResult {
        use serde_json::json;
        // plex.tv drops one check of the PIN. Then no server is listed, then the one that is
        // cannot list its libraries, then all is well.
        let (mut checks, mut servers, mut libraries) = (0, 0, 0);
        let nth = |count: &mut i32| {
            *count += 1;
            *count
        };
        let pins = Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let created = pins.clone();
        let origin = plex(move |method, path| match (method, path) {
            ("POST", "/api/v2/pins") => {
                created.fetch_add(1, std::sync::atomic::Ordering::AcqRel);
                Some((200, json!({"id":7,"code":"ABCD"})))
            }
            ("GET", "/api/v2/pins/7") if nth(&mut checks) == 1 => Some((503, json!({}))),
            ("GET", "/api/v2/pins/7") => {
                Some((200, json!({"id":7,"code":"ABCD","authToken":"account"})))
            }
            (_, "/api/v2/resources") if nth(&mut servers) == 1 => Some((200, json!([]))),
            (_, "/library/sections") if nth(&mut libraries) == 1 => Some((503, json!({}))),
            _ => None,
        })?;
        let client = Client::new(Some(&origin))?;
        let (commands, rx) = mpsc::channel();
        let (tx, updates) = mpsc::channel();
        let send: Notify = Arc::new(move |update| {
            let _ = tx.send(update);
        });
        let worker = thread::spawn(move || run(client, None, &rx, send));
        loop {
            match updates.recv_timeout(Duration::from_secs(8))? {
                // No need to sit out the wait.
                Update::SignIn(SignIn::Reaching(state)) if is_waiting(&state) => {
                    commands.send(Command::TryAgain { restart: false })?
                }
                Update::Library(_) => break,
                _ => {}
            }
        }
        let pins = pins.load(std::sync::atomic::Ordering::Acquire);
        assert_eq!(pins, 1, "asked for another PIN");
        commands.send(Command::Stop)?;
        worker.join().map_err(|_| "worker")??;
        Ok(())
    }

    fn is_waiting(state: &Reaching) -> bool {
        matches!(state.next, Next::Waiting(_))
    }

    /// The worker, signed in with a token, and what it says.
    struct Start {
        commands: mpsc::Sender<Command>,
        updates: Receiver<Update>,
        worker: thread::JoinHandle<Result<()>>,
    }

    impl Start {
        fn on(origin: &str) -> Result<Self> {
            let client = Client::new(Some(origin))?;
            let (commands, rx) = mpsc::channel();
            let (tx, updates) = mpsc::channel();
            let send: Notify = Arc::new(move |update| {
                let _ = tx.send(update);
            });
            let worker = thread::spawn(move || run(client, Some("account".into()), &rx, send));
            Ok(Self {
                commands,
                updates,
                worker,
            })
        }
        /// The next state that `wanted` picks; signing in again or a library before it is an error.
        fn until(&self, wanted: impl Fn(&Reaching) -> bool) -> TestResult<Reaching> {
            loop {
                match self.updates.recv_timeout(Duration::from_secs(9))? {
                    Update::SignIn(SignIn::Reaching(state)) if wanted(&state) => return Ok(*state),
                    Update::SignIn(SignIn::Reaching(_)) => {}
                    Update::SignIn(other) => return Err(format!("{other:?}").into()),
                    Update::Library(_) => return Err("the library opened".into()),
                    _ => {}
                }
            }
        }
        fn opens(&self) -> TestResult {
            loop {
                match self.updates.recv_timeout(Duration::from_secs(9))? {
                    Update::Library(_) => return Ok(()),
                    Update::SignIn(SignIn::Reaching(_)) => {}
                    Update::SignIn(other) => return Err(format!("{other:?}").into()),
                    _ => {}
                }
            }
        }
        fn end(self) -> TestResult {
            let _ = self.commands.send(Command::Stop);
            self.worker.join().map_err(|_| "worker")??;
            Ok(())
        }
    }

    #[test]
    fn a_server_that_fails_is_waited_for_with_the_sign_in_kept() -> TestResult {
        use std::sync::atomic::{AtomicU16, Ordering};
        // What answers, and with which status.
        for (path, status, why) in [
            ("/library/sections", 500, Why::ServerError),
            ("/identity", 503, Why::ServerError),
            ("/identity", 401, Why::ServerError),
            ("/api/v2/user", 502, Why::PlexError),
            ("/api/v2/resources", 403, Why::PlexError),
        ] {
            let mode = Arc::new(AtomicU16::new(status));
            let current = mode.clone();
            let origin = plex(move |_, asked| {
                let status = current.load(Ordering::Acquire);
                (asked == path && status != 0).then(|| (status, serde_json::json!({})))
            })?;
            let start = Start::on(&origin)?;
            let state = start.until(is_waiting)?;
            assert_eq!(state.failure.map(|f| f.why), Some(why), "{path} {status}");
            assert_eq!(state.next, Next::Waiting(3));
            // Back while the card shows: the library opens by itself.
            mode.store(0, Ordering::Release);
            start.opens()?;
            start.end()?;
        }
        Ok(())
    }

    #[test]
    fn only_plex_tv_refusing_the_sign_in_ends_the_wait() -> TestResult {
        // Whatever the server says of it.
        for refusing in [
            &["/api/v2/user"][..],
            &["/api/v2/user", "/library/sections"],
        ] {
            let origin = plex(move |_, asked| {
                refusing
                    .contains(&asked)
                    .then(|| (401, serde_json::json!({})))
            })?;
            let start = Start::on(&origin)?;
            let ended = start.worker.join().map_err(|_| "worker")?;
            assert!(matches!(ended, Err(Error::Status(_, 401))), "{refusing:?}");
        }
        Ok(())
    }

    #[test]
    fn a_server_that_refuses_is_asked_again_with_what_plex_tv_says_now() -> TestResult {
        let mut asked = 0;
        // Its access token was renewed since plex.tv listed it.
        let origin = plex(move |_, path| {
            asked += i32::from(path == "/library/sections");
            (path == "/library/sections" && asked == 1).then(|| (401, serde_json::json!({})))
        })?;
        let start = Start::on(&origin)?;
        loop {
            match start.updates.recv_timeout(Duration::from_secs(9))? {
                Update::Library(_) => return start.end(),
                Update::SignIn(SignIn::Reaching(state)) => assert_eq!(state.failure, None),
                Update::SignIn(other) => return Err(format!("{other:?}").into()),
                _ => {}
            }
        }
    }

    #[test]
    fn a_server_that_goes_on_refusing_keeps_the_sign_in() -> TestResult {
        use std::sync::atomic::{AtomicBool, Ordering};
        for (plex_fails, why) in [(false, Why::Refused), (true, Why::PlexError)] {
            let refuses = Arc::new(AtomicBool::new(true));
            let (refusing, mut refused) = (refuses.clone(), false);
            let origin = plex(move |_, path| {
                let on = refusing.load(Ordering::Acquire);
                refused |= path == "/library/sections";
                match path {
                    "/library/sections" if on => Some((401, serde_json::json!({}))),
                    // plex.tv fails from the server's refusal on.
                    "/api/v2/resources" if on && plex_fails && refused => {
                        Some((502, serde_json::json!({})))
                    }
                    _ => None,
                }
            })?;
            let start = Start::on(&origin)?;
            let state = start.until(is_waiting)?;
            assert_eq!(state.failure.map(|f| f.why), Some(why));
            refuses.store(false, Ordering::Release);
            start.opens()?;
            start.end()?;
        }
        Ok(())
    }

    #[test]
    fn a_slow_server_is_called_slow_and_can_be_signed_out_of() -> TestResult {
        let origin = plex(|_, path| {
            if path == "/api/v2/user" {
                thread::sleep(Duration::from_secs(8));
            }
            None
        })?;
        let start = Start::on(&origin)?;
        let state = start.until(|state| state.slow)?;
        assert_eq!((state.failure, state.next), (None, Next::Trying));
        start.commands.send(Command::SignOut)?;
        let asked = Instant::now();
        while !matches!(
            start.updates.recv_timeout(Duration::from_secs(2))?,
            Update::SignedOut(_)
        ) {}
        assert!(asked.elapsed() < Duration::from_secs(1));
        start.end()
    }

    #[test]
    fn nothing_opens_under_a_viewer_who_is_busy() -> TestResult {
        use std::sync::atomic::{AtomicBool, Ordering};
        let down = Arc::new(AtomicBool::new(true));
        let is_down = down.clone();
        let origin = plex(move |_, path| {
            let failing = path == "/library/sections" && is_down.load(Ordering::Acquire);
            failing.then(|| (503, serde_json::json!({})))
        })?;
        let start = Start::on(&origin)?;
        start.until(is_waiting)?;
        start.commands.send(Command::HoldReaching(true))?;
        start.commands.send(Command::OpenServer("den".into()))?;
        let failed = Some(Picked::Failed("den".into()));
        start.until(|state| state.picked == failed)?;
        down.store(false, Ordering::Release);
        thread::sleep(Duration::from_secs(4));
        let opened = |update| matches!(update, Update::Library(_));
        assert!(!start.updates.try_iter().any(opened));
        start.commands.send(Command::HoldReaching(false))?;
        start.opens()?;
        start.end()
    }

    #[test]
    fn a_wanted_server_that_is_off_is_not_swapped_for_another() -> TestResult {
        let uri = Arc::new(Mutex::new(String::new()));
        let listed = uri.clone();
        let origin = plex(move |_, path| {
            let uri = listed.lock().ok()?.clone();
            let server = |id: &str, name: &str, owned: bool| {
                serde_json::json!({"name":name,"provides":"server","clientIdentifier":id,"owned":owned,
                    "connections":[{"uri":uri,"protocol":"http","address":"127.0.0.1",
                        "port":1,"local":true,"relay":false}]})
            };
            // Only Den says it is who it should be.
            let servers = [server("den", "Den", true), server("cabin", "Cabin", false)];
            (path == "/api/v2/resources").then(|| (200, serde_json::json!(servers)))
        })?;
        uri.lock().map_err(|_| "uri")?.clone_from(&origin);
        let client = Client::new(Some(&origin))?;
        let Err(Error::Unreached(unreached)) = client.connect("account", Some("cabin")) else {
            return Err("another server opened".into());
        };
        assert_eq!(unreached.why, Why::Server);
        assert_eq!(unreached.server, Some(("cabin".into(), "Cabin".into())));
        assert_eq!(unreached.other().map(|s| s.name.as_str()), Some("Den"));
        // One that has left the account gives way.
        let (session, _) = client.connect("account", Some("gone"))?;
        assert_eq!(session.endpoint.machine_identifier, "den");
        Ok(())
    }

    #[test]
    fn a_server_opens_without_live_tv_or_continue_watching() -> TestResult {
        let origin = plex(|_, path| match path {
            "/livetv/dvrs" => Some((503, serde_json::json!({}))),
            "/hubs/continueWatching" => Some((500, serde_json::json!({}))),
            _ => None,
        })?;
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let catalog = session.catalog()?;
        // Neither looks like a server that has none.
        assert!(
            catalog
                .live_error
                .is_some_and(|e| e.contains("a problem right now"))
        );
        assert!(
            catalog
                .recent_error
                .is_some_and(|e| e.contains("a problem right now"))
        );
        Ok(())
    }
}
