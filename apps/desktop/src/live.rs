//! One worker owns the blocking TLS, WebSocket and player handles. Rune only
//! consumes snapshots and sends intent, including while a PIN is being linked.
use crate::{
    artwork::take_staged,
    catalog::{Catalog, PlaybackDetails, PlaylistType},
    downloads::{Control, DownloadError, Login, Partial, Scope, posters},
    in_window::{LivePlayer, Setting},
    net::{
        Client, Error, LateServers, PinnedSource, Result, Session, Tuned, VerifiedServerCandidate,
    },
    places::Known,
    playback::TransportState,
    playback_defaults::{Picks, PlaybackDefaults},
    quality::Quality,
    servers::Server,
    syncplay_ws::Syncplay,
};
use mpx_core_rs::{SyncplayAction, succession::Why};
use mpx_protocol::MediaItem;
use rune::Waker;
use std::{
    collections::VecDeque,
    sync::{
        Arc, Weak,
        mpsc::{self, Receiver, RecvTimeoutError, Sender},
    },
    thread,
    time::{Duration, Instant},
};

mod account;
mod browse;
mod chase;
mod flow;
mod going_on;
mod live_tv;
mod messages;
mod plan;
mod playing;
mod queue;
mod room;
mod timeline;
mod tracks;
mod watch;
use account::{Opened, Reached, Reacher, reach};
use browse::{or_empty, patiently};
use chase::Chase;
pub(crate) use flow::Flow;
use flow::{Lost, Still};
use going_on::GoingOn;
pub(crate) use going_on::{Card, NextEpisode};
pub(crate) use messages::{
    Command, Installed, LibraryCommand, ListSource, Look, Opening, QueueEnd, SectionContent, Update,
};
use plan::{ServerTrack, ServerTracks, plex_selection};
use timeline::{BEGINS_MS, Finish, Reports};
use watch::Watch;

pub(crate) struct Controller {
    pub commands: Sender<Command>,
    pub updates: Receiver<Update>,
    /// Hears that there is something to draw: a library, or that one is waited for.
    drawable: Receiver<()>,
    worker: Option<thread::JoinHandle<()>>,
}
impl Controller {
    #[cfg(test)]
    pub(crate) fn test_channels() -> (Self, Receiver<Command>, Sender<Update>) {
        let (commands, rx) = mpsc::channel();
        let (tx, updates) = mpsc::channel();
        (
            Self {
                commands,
                updates,
                drawable: mpsc::channel().1,
                worker: None,
            },
            rx,
            tx,
        )
    }

    pub fn start(client: Client, token: Option<String>, wake: Waker) -> Self {
        let (commands, rx) = mpsc::channel();
        let (tx, updates) = mpsc::channel();
        let (draws, drawable) = mpsc::sync_channel(1);
        let worker = thread::spawn(move || {
            let send = std::sync::Arc::new(move |update| {
                let is_drawable = matches!(
                    update,
                    Update::Library(_) | Update::SignIn(_) | Update::SignInFailed(..)
                );
                let is_taken = tx.send(update).is_ok();
                if is_drawable {
                    let _ = draws.try_send(());
                }
                if is_taken {
                    wake()
                }
            });
            if let Err(e) = run(client.clone(), token, &rx, send.clone()) {
                send(Update::SignInFailed(client, e.to_string()));
            }
        });
        Self {
            commands,
            updates,
            drawable,
            worker: Some(worker),
        }
    }

    /// Waits for the library that was kept, or to hear that there is none, but no longer than `limit`.
    pub fn wait_to_draw(&self, limit: Duration) {
        let _ = self.drawable.recv_timeout(limit);
    }
}
impl Drop for Controller {
    fn drop(&mut self) {
        let _ = self.commands.send(Command::Stop);
        if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
    }
}

type Notify = Arc<dyn Fn(Update) + Send + Sync>;

fn downloads(session: &Session, send: &Notify) {
    let scope = Scope::new(session);
    if let Err(e) = session.remember_downloads() {
        send(Update::Status(e.to_string()));
    }
    match scope.list() {
        Ok(rows) => {
            let posters = posters(&rows);
            send(Update::Downloads(scope, rows, posters))
        }
        Err(e) => {
            send(Update::Downloads(scope, vec![], Default::default()));
            send(Update::Status(e.to_string()));
        }
    }
}

/// Where `token` was signed in last, with the downloads from there, which need no server.
fn last_login(client: &Client, token: &str, send: &Notify) -> Option<Login> {
    match Scope::cached(client.origin(), token) {
        Ok(login) => {
            let login = login?;
            match login.scope.list() {
                Ok(rows) => {
                    let posters = posters(&rows);
                    send(Update::Downloads(login.scope.clone(), rows, posters))
                }
                Err(e) => send(Update::Status(e.to_string())),
            }
            Some(login)
        }
        Err(e) => {
            send(Update::Status(e.to_string()));
            None
        }
    }
}

fn run(client: Client, token: Option<String>, rx: &Receiver<Command>, send: Notify) -> Result<()> {
    let persist_profile = token.is_none();
    let cached = if token.is_none() {
        client
            .credentials
            .as_ref()
            .map(|s| s.token())
            .transpose()?
            .flatten()
    } else {
        None
    };
    let mut token = token.or(cached);
    let mut remembered = None;
    if client.credentials.is_some()
        && let Some(t) = &token
    {
        remembered = last_login(&client, t, &send);
    }
    if let Some(cache) = client.cache().cloned() {
        thread::spawn(move || cache.tidy());
    }
    loop {
        let Some(login) = token.clone() else {
            if !persist_profile {
                return Err(Error::Credentials);
            }
            let Some(linked) = crate::sign_in::link(&client, rx, send.as_ref())? else {
                return Ok(());
            };
            // Its PIN cannot be used again, so it is kept before anything else can fail.
            client.persist(&linked)?;
            token = Some(linked);
            continue;
        };
        let remembered = remembered.take();
        let kept = remembered.as_ref().and_then(|remembered| {
            let session = client.open_kept(&login, remembered)?;
            let catalog = session.launch_catalog().ok()?;
            Some((session, catalog))
        });
        let ended = if let Some((session, catalog)) = kept {
            // What was there last time shows at once, and is read again behind that.
            let mut worker = Worker::new(session, catalog, send.clone(), persist_profile);
            let reacher = Reacher::start(&client, &login, remembered);
            worker.watch = Watch::starting(reacher, &worker.session);
            worker.show_library(None, false);
            serve(&mut worker, rx, &send)
        } else {
            match reach(&client, &login, remembered, rx, send.as_ref()) {
                Reached::Open(opened) => {
                    let (session, catalog, late) = *opened;
                    downloads(&session, &send);
                    let mut worker = Worker::new(session, catalog, send.clone(), persist_profile);
                    worker.late = late;
                    worker.show_library(None, false);
                    worker.send_places();
                    serve(&mut worker, rx, &send)
                }
                Reached::Refused => Ended::Refused,
                Reached::SignedOut => {
                    client.forget()?;
                    Ended::SignedOut
                }
                Reached::Switched(profile) => Ended::Switched(profile),
                // Nothing was open before.
                Reached::Same | Reached::Closed => Ended::Closed,
            }
        };
        match ended {
            Ended::Closed => return Ok(()),
            Ended::SignedOut => {
                send(Update::SignedOut(client));
                return Ok(());
            }
            // The saved sign-in is no good any more. Another one replaces it.
            Ended::Refused if persist_profile => {
                client.forget()?;
                send(Update::Refused);
                token = None;
            }
            Ended::Switched(profile) => {
                if persist_profile {
                    client.persist(&profile)?;
                }
                send(Update::Switched);
                // It opens on the first server that answers, as from the account menu.
                if client.credentials.is_some() {
                    last_login(&client, &profile, &send);
                }
                token = Some(profile);
            }
            Ended::Refused => return Err(Error::Status("the sign-in".into(), 401)),
        }
    }
}

/// Why a library is not served any more.
enum Ended {
    /// The app is closing.
    Closed,
    SignedOut,
    /// plex.tv takes the sign-in no more.
    Refused,
    /// Another Plex Home profile is signed in, with this, and no server of it opened.
    Switched(String),
}

/// Does what the viewer asks of the library that is open.
fn serve(worker: &mut Worker, rx: &Receiver<Command>, send: &Notify) -> Ended {
    if worker.session.keeps_files() {
        worker.go_on_downloading();
    }
    let mut retry = Instant::now();
    let mut last = Instant::now();
    // The room list on screen, while someone still wants it.
    let mut rooms: Option<(Weak<()>, Instant)> = None;
    loop {
        if worker.room.is_none()
            && let Some((request, at)) = &mut rooms
            && at.elapsed() >= ROOM_REFRESH
        {
            *at = Instant::now();
            if request.strong_count() > 0
                && let Err(err) = worker.handle(Command::Rooms(request.clone()))
            {
                send(Update::Status(err.to_string()));
            }
        }
        if retry.elapsed() >= Duration::from_secs(20) {
            retry = Instant::now();
            if !worker.watch.is_gone() {
                send(Update::RetrySync);
                worker.send_places();
            }
        }
        let tick = Duration::from_millis(match &worker.player {
            // A loading player starts on the tick that finds it ready.
            Some(player) if !player.ready() => 20,
            // A subtitle line shows on the tick after its time comes, a waiting seek goes out on one.
            Some(player) if player.hurried() => 50,
            _ => 250,
        });
        let delay = if worker.room.is_some() {
            Duration::ZERO
        } else {
            tick
        };
        while let Ok((_, server)) = worker.late.try_recv() {
            worker.add_server(server);
        }
        worker.follow_server();
        if worker.watch.is_refused() {
            worker.pause_download();
            worker.stop();
            return Ended::Refused;
        }
        worker.follow_reports();
        worker.follow_download();
        let mut changed = false;
        match rx.recv_timeout(delay) {
            Ok(Command::Stop) | Err(RecvTimeoutError::Disconnected) => break,
            Ok(Command::SignOut) => match worker.session.sign_out() {
                Ok(()) => {
                    worker.stop();
                    worker.pause_download();
                    return Ended::SignedOut;
                }
                Err(e) => send(Update::Status(e.to_string())),
            },
            Ok(cmd) => {
                changed = true;
                if let Command::Rooms(request) = &cmd {
                    rooms = Some((request.clone(), Instant::now()));
                }
                worker.obey(cmd);
                if let Some(profile) = worker.switched.take() {
                    worker.stop();
                    worker.pause_download();
                    return Ended::Switched(profile);
                }
            }
            Err(RecvTimeoutError::Timeout) => {}
        }
        // Nobody is followed, or told a place, until the picture runs.
        let is_still = worker.is_still();
        if let Some(room) = &mut worker.room {
            let mut player_ms = None;
            match room.poll_newest(|| {
                match worker.player.as_mut().filter(|_| !is_still)?.measured() {
                    Ok(position) => {
                        player_ms = position;
                        position
                    }
                    Err(error) => {
                        send(Update::Status(error.to_string()));
                        None
                    }
                }
            }) {
                Ok(Some(outcome)) => {
                    let now = room.state.clock_ms;
                    if let Some(player) = worker.player.as_mut().filter(|_| !is_still) {
                        match worker
                            .chase
                            .follow(player.as_mut(), &outcome, player_ms, now)
                        {
                            Ok(deadline) => worker.reset_rate = deadline,
                            Err(err) => send(Update::Status(err.to_string())),
                        }
                    }
                    if matches!(outcome.action, SyncplayAction::HardSeek { .. })
                        && !worker.chase.is_holding()
                    {
                        worker.report_readiness(false);
                    }
                    changed = true;
                }
                Ok(None) => {}
                Err(e) => {
                    if worker.room_failed(e) {
                        continue;
                    }
                }
            }
        }
        if !worker.is_still()
            && let (Some(room), Some(player)) = (&worker.room, &mut worker.player)
            && let Err(error) =
                worker
                    .chase
                    .settle(player.as_mut(), &room.state.syncplay, crate::net::now_ms())
        {
            send(Update::Status(error.to_string()));
        }
        if worker.room.is_some() {
            worker.follow_room();
        }
        if changed || last.elapsed() >= tick {
            last = Instant::now();
            let stands = worker.is_still() || worker.flow != Flow::Playing;
            if let Some(room) = &mut worker.room {
                room.state.stands = stands;
                send(Update::Room(Box::new(room.state.clone())));
            }
            if let Some(player) = &mut worker.player {
                if worker
                    .reset_rate
                    .is_some_and(|deadline| Instant::now() >= deadline)
                {
                    worker.reset_rate = None;
                    if let Err(error) = player.nudge(1.0) {
                        send(Update::Status(error.to_string()));
                    }
                }
                if let Err(e) = worker.tick()
                    && !worker.retune()
                {
                    worker.break_off(&e);
                }
            }
        }
    }
    worker.pause_download();
    worker.stop();
    Ended::Closed
}

/// Friends open and close rooms while Home is on screen, and Plex sends nothing to say so.
const ROOM_REFRESH: Duration = Duration::from_secs(10);

struct Worker {
    details: PlaybackDetails,
    // Only the stream selection commits once the player finishes preroll.
    pending_switch: Option<PlaybackDetails>,
    direct: Option<url::Url>,
    fallback: bool,
    transcode: Option<uuid::Uuid>,
    /// When a transcode PMS dropped was last opened again.
    reopened: Option<Instant>,
    missing_audio: Option<u64>,
    /// Whether the file itself failed to play here.
    direct_failed: bool,
    /// What the app was last told by [`Update::Converted`].
    told_converted: bool,
    server_tracks: ServerTracks,
    quality: Quality,
    apply_tracks: bool,
    finish: Finish,
    /// Whether Plex has heard of the title playing from past its start and short of its end. Only
    /// then does a report from the end count a view.
    underway: bool,
    persist_profile: bool,
    /// The sign-in of a profile that was chosen and has no server to open.
    switched: Option<String>,
    syncing: Option<thread::JoinHandle<()>>,
    /// Tells the server the places it has not heard of, and answers whether any of them is settled.
    sending: Option<thread::JoinHandle<bool>>,
    /// Whether Continue Watching is to be read again once the server has heard the last report.
    recent_due: bool,
    /// What the server had of the title playing when it was opened.
    known: Option<Known>,
    download: Option<(Control, thread::JoinHandle<()>)>,
    session: Session,
    catalog: Catalog,
    player: Option<Box<dyn LivePlayer>>,
    reported: Instant,
    reports: Reports,
    flow: Flow,
    /// Set once the stream was lost, until the picture runs again.
    still: Option<Still>,
    /// The frame and position last seen, and since when.
    moved: Option<((u64, u64), Instant)>,
    lost: Option<Lost>,
    /// Whether the server answers.
    watch: Watch,
    /// What was asked for before the server was found.
    pressed: Vec<Command>,
    /// Where the title stood when its stream was lost.
    place_ms: u64,
    /// Whether this title has played at all. A Watch Together lobby holds it paused at 0:00, and
    /// reporting that would erase the viewer's own resume point.
    played: bool,
    room: Option<Syncplay>,
    /// The room's way to its next episode.
    going: GoingOn,
    last_reconnect: Option<Instant>,
    playing: String,
    playing_key: String,
    reset_rate: Option<Instant>,
    chase: Chase,
    last_progress: Option<(u64, Instant)>,
    /// Titles the viewer lined up, ahead of the following episode.
    queue: VecDeque<MediaItem>,
    /// What played before, the last one last, for the way back through an album.
    before: Vec<MediaItem>,
    /// What plays.
    now: Option<MediaItem>,
    auto_play: bool,
    defaults: PlaybackDefaults,
    picks: Picks,
    /// Whether the switch under way is a pick of the viewer's, to remember once it plays.
    picking: bool,
    /// The quality picked in the player. It holds for what follows by itself, and ends when the
    /// viewer opens something else.
    picked_quality: Option<Quality>,
    /// The viewer's level. Every title gets a new player, which starts at full volume.
    volume: u8,
    muted: bool,
    /// The speed to return to when a press and hold ends.
    held_rate: Option<f64>,
    /// Servers the account lists that had not answered yet when it signed in.
    late: LateServers,
    /// The channel playing, whose tuner Plex holds until it hears it stopped.
    tuned: Option<Tuned>,
    /// When a channel that failed was last opened again.
    retuned: Option<Instant>,
    send: Notify,
}
impl Worker {
    fn new(session: Session, catalog: Catalog, send: Notify, persist_profile: bool) -> Self {
        Self {
            session,
            catalog,
            player: None,
            room: None,
            going: GoingOn::default(),
            last_reconnect: None,
            playing: String::new(),
            playing_key: String::new(),
            reset_rate: None,
            chase: Chase::default(),
            last_progress: None,
            reported: Instant::now(),
            reports: Reports::new(send.clone()),
            flow: Flow::default(),
            moved: None,
            lost: None,
            still: None,
            watch: Watch::default(),
            pressed: vec![],
            place_ms: 0,
            played: false,
            send,
            persist_profile,
            switched: None,
            details: PlaybackDetails::default(),
            pending_switch: None,
            direct: None,
            fallback: false,
            transcode: None,
            reopened: None,
            missing_audio: None,
            direct_failed: false,
            told_converted: false,
            server_tracks: ServerTracks {
                audio: ServerTrack::Confirmed(None),
                subtitle: ServerTrack::Confirmed(None),
            },
            quality: Quality::Original,
            apply_tracks: false,
            finish: Finish::default(),
            underway: false,
            download: None,
            syncing: None,
            sending: None,
            recent_due: false,
            known: None,
            queue: VecDeque::new(),
            before: vec![],
            now: None,
            auto_play: true,
            defaults: PlaybackDefaults::default(),
            picks: Picks::default(),
            picking: false,
            picked_quality: None,
            volume: 100,
            muted: false,
            held_rate: None,
            late: mpsc::channel().1,
            tuned: None,
            retuned: None,
        }
    }
    fn add_server(&mut self, server: Option<VerifiedServerCandidate>) {
        if let Some(server) = server {
            let listed = Server::of(&server);
            // Listed first, so the UI's request for its libraries finds it here.
            self.session.servers.push(server);
            (self.send)(Update::Server(listed));
        }
    }

    fn tick(&mut self) -> Result<()> {
        if self.has_stopped() {
            self.tell_stopped();
            if let Some(tel) = self.standing() {
                (self.send)(Update::Player(self.playing.clone(), tel, None));
            }
            return Ok(());
        }
        let mut tel = self.sample_player()?;
        let before = self.moved;
        self.follow_flow(&tel, Instant::now());
        // What was loaded is shown to its end, and the server that would have more is away. Its silence
        // need not be waited for again.
        if matches!(self.flow, Flow::Waiting | Flow::Slow) && self.watch.is_gone() {
            return Err(Error::Transport("stream".into()));
        }
        self.follow_return(&tel, before.map(|(progress, _)| progress));
        if self.room.is_some() {
            let ready = self.local_playback_ready(&tel, Instant::now());
            self.report_readiness(ready);
        }
        if self.finish.due(&tel) {
            // The report is what counts the view. Marking it watched too would count another.
            self.report(false);
            (self.send)(Update::Watched(self.playing_key.clone(), true));
        }
        if self.room.is_none()
            && (!self.queue.is_empty() || (self.auto_play && self.details.next.is_some()))
            && (tel.state == TransportState::Idle
                // Some streams stand at their end without saying so.
                || (tel.state == TransportState::Playing
                    && tel.duration_ms > 0
                    && tel.position_ms >= tel.duration_ms))
        {
            self.play_next()?;
        } else if tel.state == TransportState::Idle
            && (self.room.is_none() || self.details.next.is_none())
        {
            // Nothing follows for a room either.
            self.leave_room()?;
        } else {
            let started = !self.played && tel.state == TransportState::Playing;
            self.played |= started;
            tel.media_key.clone_from(&self.playing_key);
            // The first report from past the start goes out early, for titles that end soon.
            let begins = !self.underway
                && tel.position_ms > 0
                && tel.position_ms >= BEGINS_MS.min(tel.duration_ms / 2);
            let caption = self.player.as_ref().and_then(|p| p.caption());
            let state = tel.state;
            (self.send)(Update::Player(self.playing.clone(), tel, caption));
            if started
                || begins
                || (state != TransportState::Idle
                    && self.reported.elapsed() >= Duration::from_secs(10)
                    && self.reports.are_sent())
            {
                self.report(false);
            }
        }
        Ok(())
    }

    /// Does what a command says, and says so if that did not work.
    fn obey(&mut self, cmd: Command) {
        let is_press = cmd.is_press_for_server();
        // The server is on its way, so what needs it waits.
        if is_press && self.session.is_on_disk() && self.watch.is_quiet() {
            self.pressed.push(cmd);
            return;
        }
        let plays = matches!(cmd, Command::Play(_) | Command::PlaySongs(..));
        if let Err(err) = self.handle(cmd) {
            // The app looks for a server that is lost by itself, and says so.
            if is_press || !err.is_lost() {
                (self.send)(Update::Failed(err));
            }
        }
        if plays {
            (self.send)(Update::PlayAnswered);
        }
    }

    fn install(&mut self, session: Session, profile: bool, open: Option<Opening>) -> Result<()> {
        let (session, catalog) = match session.launch_catalog() {
            // As it was when it was open last.
            Err(error) if error.is_lost() => {
                let kept = session.as_kept().ok_or(error)?;
                let catalog = kept.launch_catalog()?;
                (kept, catalog)
            }
            catalog => (session, catalog?),
        };
        self.adopt(session, catalog, profile, open)
    }

    /// The same server at another address, or one that the viewer chose in its place.
    fn move_to(&mut self, (session, mut catalog, late): Opened) {
        self.late = late;
        if Scope::new(&session) != Scope::new(&self.session) {
            if let Err(error) = self.adopt(session, catalog, false, None) {
                (self.send)(Update::Status(error.to_string()));
            }
            return;
        }
        if self.direct.is_some()
            && let Some(item) = &self.now
        {
            self.direct = session.playback_url(&catalog, item).ok();
        }
        // Commands that are on their way are about the same library.
        catalog.id = self.catalog.id;
        self.pause_download();
        self.session = session;
        self.catalog = catalog;
        self.go_on_downloading();
        if let Err(error) = self.session.remember_downloads() {
            (self.send)(Update::Status(error.to_string()));
        }
        self.show_library(None, true);
    }

    fn show_library(&self, open: Option<Opening>, renews: bool) {
        let installed = Installed::new(&self.session, self.catalog.clone(), open, renews);
        (self.send)(Update::Library(Box::new(installed)));
    }

    fn adopt(
        &mut self,
        session: Session,
        catalog: Catalog,
        profile: bool,
        open: Option<Opening>,
    ) -> Result<()> {
        self.queue.clear();
        self.stop();
        if profile && self.persist_profile {
            session.persist()?;
        }
        self.pause_download();
        downloads(&session, &self.send);
        self.session = session;
        self.watch = if self.session.is_on_disk() {
            Watch::starting(Reacher::again(&self.session), &self.session)
        } else {
            Watch::default()
        };
        (self.send)(Update::Gone(None));
        self.catalog = catalog;
        self.show_library(open, false);
        self.go_on_downloading();
        Ok(())
    }

    /// Reads Continue Watching again once the server has heard the last that it is to hear.
    fn follow_reports(&mut self) {
        if self.sending.as_ref().is_some_and(|t| t.is_finished()) {
            let sent = self.sending.take().map(thread::JoinHandle::join);
            self.recent_due |= matches!(sent, Some(Ok(true)));
        }
        if self.recent_due && self.reports.are_sent() && !self.session.pulse().is_lost() {
            let recent = self.refresh_recent();
            // What was there before stays until the server is back.
            self.recent_due = recent.as_ref().is_err_and(Error::is_lost);
            if let Err(error) = recent
                && !error.is_lost()
            {
                (self.send)(Update::Status(error.to_string()));
            }
        }
    }
    fn refresh_recent(&mut self) -> Result<()> {
        let shelf = self.session.continue_watching()?;
        let tabs = self.catalog.totals.len();
        if let Some(recent) = &shelf {
            crate::artwork::refresh_recent(&self.session, recent, self.catalog.shelves.get(tabs));
        }
        self.catalog.shelves.truncate(tabs);
        self.catalog.shelves.extend(shelf.clone());
        (self.send)(Update::Recent(shelf, take_staged()));
        Ok(())
    }
    fn start_download(&mut self, partial: Partial) {
        let (send, session) = (self.send.clone(), self.session.clone());
        let (scope, wanted) = (Scope::new(&session), partial.wanted());
        let control = Control::default();
        let stop = control.clone();
        let tell = move |step| {
            let control = stop.clone();
            let (scope, wanted) = (Scope::new(&session), wanted.clone());
            (
                session.clone(),
                Update::Progress(scope, wanted, step, control),
            )
        };
        send(tell(partial.step(false)).1);
        let (session, stop) = (self.session.clone(), control.clone());
        let thread = thread::spawn(move || {
            let mut last = None;
            let result = partial.download(&session, &stop, |step| {
                if last != Some(step) {
                    last = Some(step);
                    send(tell(step).1);
                }
            });
            // One that only pauses is started again.
            if !matches!(&result, Err(Error::Download(DownloadError::Paused))) {
                send(Update::Downloaded(scope, result));
            }
        });
        self.download = Some((control, thread));
    }

    /// Goes on with a download that did not finish, of the library that is open.
    fn go_on_downloading(&mut self) {
        if self.download.is_some() {
            return;
        }
        match Partial::left(&Scope::new(&self.session)) {
            Ok(Some(partial)) => self.start_download(partial),
            Ok(None) => {}
            Err(error) => (self.send)(Update::Status(error.to_string())),
        }
    }

    fn follow_download(&mut self) {
        if let Some((_, thread)) = &self.download
            && thread.is_finished()
        {
            self.download = None;
        }
    }

    /// Stops a download for now, once what has arrived is on disk.
    fn pause_download(&mut self) {
        if let Some((control, thread)) = self.download.take() {
            control.pause();
            let _ = thread.join();
        }
    }
    fn library_command(&mut self, command: LibraryCommand) -> Result<()> {
        match command {
            LibraryCommand::ChoosePlaylist(key, kind) => {
                let mut lists = self.session.playlists(kind)?;
                lists.retain(|list| !list.smart);
                (self.send)(Update::ChoosePlaylist(key, lists));
            }
            LibraryCommand::CreatePlaylist(key, kind, title) => {
                let list = self.session.create_playlist(kind, &title, &key)?;
                (self.send)(Update::PlaylistsChanged(format!("Created {}.", list.title)));
            }
            LibraryCommand::AddToPlaylist(list, key) => {
                self.session.add_to_playlist(&list, &key)?;
                (self.send)(Update::PlaylistsChanged("Added to playlist.".into()));
            }
            LibraryCommand::DeletePlaylist(key) => {
                self.session.delete_playlist(&key)?;
                (self.send)(Update::PlaylistsChanged("Playlist deleted.".into()));
            }
            LibraryCommand::RenamePlaylist(key, title) => {
                self.session.rename_playlist(&key, &title)?;
                (self.send)(Update::PlaylistsChanged(format!("Renamed to {title}.")));
            }
            // The page shows the change already, so it is read again when that did not work too.
            LibraryCommand::MovePlaylistItem(key, item, after) => {
                let moved = self
                    .session
                    .move_playlist_item(&key, &item, after.as_deref());
                (self.send)(Update::PlaylistsChanged(String::new()));
                moved?;
            }
            LibraryCommand::RemovePlaylistItem(key, item) => {
                let removed = self.session.remove_playlist_item(&key, &item);
                (self.send)(Update::PlaylistsChanged(String::new()));
                removed?;
            }
            LibraryCommand::SetWatchlist(key, add) => {
                self.session.set_watchlist(&key, add)?;
                (self.send)(Update::WatchlistChanged);
            }
            LibraryCommand::RemoveRecent(key) => {
                self.session.remove_from_continue_watching(&key)?;
                (self.send)(Update::RemovedRecent(key));
                self.refresh_recent()?;
            }
        }
        Ok(())
    }

    fn handle(&mut self, cmd: Command) -> Result<()> {
        if !matches!(
            cmd,
            Command::Sync(_)
                | Command::Rooms(_)
                | Command::RoomPosters(..)
                | Command::Faces
                | Command::Art(..)
                | Command::Grid(..)
                | Command::FilterValues(..)
                | Command::HomeHubs(..)
                | Command::Recent
                | Command::Item(..)
                | Command::Songs(..)
                | Command::Person(..)
                | Command::List(..)
                | Command::Guide(_)
                | Command::Xml(..)
                | Command::Tuners(..)
                | Command::Search(..)
                | Command::Profiles
                | Command::AutoPlay(_)
                | Command::Hold(_)
                | Command::Ready(_)
                | Command::Watching(_)
                | Command::Section(..)
                | Command::ServerLibraries(..)
                | Command::Watchlist(..)
        ) {
            (self.send)(Update::Status(String::new()));
        }
        if cmd.is_press_for_server() {
            self.look_now();
        }
        match cmd {
            Command::SetPinned(source, pinned, account) => {
                // Pins are account-wide, so they survive a server switch. An intent queued before
                // a profile switch belongs to the previous account.
                if self.session.user.id == account {
                    let session = self.session.clone();
                    let send = self.send.clone();
                    thread::spawn(move || {
                        let result = session.toggle_pinned_source(&source, pinned);
                        send(Update::PinnedSources(source, result));
                    });
                }
            }
            Command::ServerLibraries(request, machine) => {
                // Switching the session scopes the request to that server's own URI and token.
                if let Some(index) = self.session.server_index(&machine) {
                    let session = self.session.switched(index)?;
                    let send = self.send.clone();
                    thread::spawn(move || {
                        send(Update::ServerLibraries(
                            request,
                            machine,
                            session.libraries(),
                        ))
                    });
                }
            }
            Command::OpenLibrary(source) => {
                let index = self
                    .session
                    .server_index(&source.machine_identifier)
                    .ok_or(Error::Discovery)?;
                self.install(
                    self.session.switched(index)?,
                    false,
                    Some(Opening::Library(source.directory_id.clone())),
                )?
            }
            Command::OpenElsewhere(machine, open) => {
                let index = self
                    .session
                    .server_index(&machine)
                    .ok_or(Error::Discovery)?;
                self.install(self.session.switched(index)?, false, Some(open))?
            }
            Command::PlaySongs(songs, place) => {
                if self.room.is_some() {
                    return Err(Error::Media);
                }
                self.play_songs(songs, place)?
            }
            Command::Songs(request, artist) => self.ask(request, move |session, request| {
                Update::Songs(request, session.songs(&artist))
            }),
            Command::Person(request, person) => {
                let shelves = &self.catalog.shelves[..self.catalog.totals.len()];
                let libraries: Vec<_> = shelves
                    .iter()
                    .map(|shelf| (shelf.shelf_id.clone(), shelf.kind))
                    .collect();
                let read = move |session: &Session| session.appearances(person, &libraries);
                self.read(request, Look::First, read, Update::Person)
            }
            Command::Previous => self.play_previous()?,
            Command::Next if self.room.is_some() => self.go_on(Why::Asked)?,
            Command::Next => self.play_next()?,
            Command::Watching(watching) => self.watching(watching),
            Command::Dismiss if self.room.is_some() => self.dismiss_next(),
            Command::Dismiss => {
                self.queue.clear();
                self.details.next = None;
                (self.send)(Update::Dismissed);
            }
            // Read ahead for the user menu. Without them it only leaves out the profile list.
            Command::Profiles => {
                let (session, send) = (self.session.clone(), self.send.clone());
                thread::spawn(move || {
                    if let Ok(profiles) = session.profiles() {
                        send(Update::Profiles(profiles));
                    }
                });
            }
            Command::Profile(profile, pin) => {
                let (client, token) = self.session.sign_in();
                let token = client.profile_token(token, &profile, pin.as_deref())?;
                match client.connect(&token, None) {
                    Ok((session, late)) => {
                        self.install(session, true, None)?;
                        self.late = late;
                    }
                    // The card says why, and leads back.
                    Err(Error::Unreached(_)) => self.switched = Some(token),
                    Err(error) => return Err(error),
                }
            }
            // Home refreshes rooms on every visit, so a slow reply must not hold up playback.
            Command::Rooms(request) => {
                let session = self.session.clone();
                let send = self.send.clone();
                thread::spawn(move || send(Update::Rooms(request, session.rooms())));
            }
            Command::Faces => {
                let session = self.session.clone();
                let send = self.send.clone();
                thread::spawn(move || {
                    if let Ok(friends) = session.friends() {
                        send(Update::Faces(friends));
                    }
                });
            }
            Command::RoomPosters(request, rooms) => {
                let session = self.session.clone();
                let send = self.send.clone();
                thread::spawn(move || {
                    let art = crate::artwork::fetch_room_posters(&session, &rooms);
                    send(Update::Artwork(request, art));
                });
            }
            Command::Art(request, wanted) => self.fetch_artwork(request, wanted),
            Command::Grid(request, source, query, held) => {
                if self.owns(&source) {
                    self.grid(request, source, query, held);
                }
            }
            Command::FilterValues(request, key) => self.ask(request, move |session, request| {
                let values = session.filter_values(&key);
                Update::FilterValues(request, key, values)
            }),
            Command::Recent => self.refresh_recent()?,
            Command::HomeHubs(request, look) => {
                self.read(request, look, Session::home_hubs, Update::HomeHubs)
            }
            Command::Item(request, key, look) => {
                let wanted = key.clone();
                self.read(
                    request,
                    look,
                    move |session| session.item_page(&wanted).map(Box::new),
                    move |request, page| Update::Item(request, key.clone(), page),
                )
            }
            Command::Xml(request, key) => {
                self.ask(request, move |session, request| {
                    Update::Xml(request, session.xml(&key))
                });
            }
            Command::List(request, source, held) => self.list(request, source, held),
            Command::Guide(request) => self.ask(request, |session, request| {
                Update::Guide(request, session.live_tv())
            }),
            Command::Tuners(parts, tuners, guide) => {
                self.catalog.set_tuners(parts, tuners, guide);
            }
            Command::Queue(item, end) => self.enqueue(*item, end)?,
            Command::PlayQueued(place, key) => self.play_queued(place, &key)?,
            Command::Unqueue(place, key) => {
                if self.queued(place, &key) {
                    self.queue.remove(place);
                }
                self.show_queue();
            }
            Command::AutoPlay(on) => self.auto_play = on,
            Command::Defaults(defaults, picks) => {
                (self.defaults, self.picks) = (*defaults, *picks);
            }
            Command::Hold(on) => self.hold(on)?,
            Command::Friends => (self.send)(Update::Friends(self.session.friends()?)),
            Command::Invite(id, users) => {
                let room = self.room.as_ref().ok_or(Error::Socket)?;
                if room.state.room_id != id || !room.state.is_host() {
                    return Err(Error::NotHost);
                }
                let ids: Vec<_> = users.iter().map(|u| u.id).collect();
                self.session.invite_users(&id, &ids)?;
                self.room_mut()?.state.invited(&users);
                (self.send)(Update::Status("Invitations sent.".into()));
            }
            Command::Sync(rows) => {
                let is_busy = self.syncing.as_ref().is_some_and(|t| !t.is_finished());
                // Hearing of a stop, the server would break off what plays.
                if is_busy || self.player.is_some() {
                    return Ok(());
                }
                let session = self.session.clone();
                let send = self.send.clone();
                self.syncing = Some(thread::spawn(move || {
                    for saved in rows {
                        match saved.sync(&session) {
                            Ok(known) => send(Update::Synced(saved, known)),
                            // It is saved here, and sent again later.
                            Err(e) if e.is_lost() => break,
                            Err(e) => {
                                send(Update::Status(format!("Progress saved locally. {e}")));
                                break;
                            }
                        }
                    }
                }));
            }
            Command::Download(item) => {
                if self.download.is_some() {
                    (self.send)(Update::Status("A download is already in progress.".into()));
                } else {
                    let partial = Partial::new(&self.session, &item)?;
                    self.start_download(partial);
                }
            }
            Command::DownloadAgain(key) => {
                if self.download.is_some() {
                    (self.send)(Update::Status("A download is already in progress.".into()));
                } else {
                    // Its file may be another one by now.
                    let item = self.session.library_item(&key)?;
                    self.start_download(Partial::new(&self.session, &item)?);
                }
            }
            Command::Section(source, kind, request, look) => {
                if !self.owns(&source) {
                    return Ok(());
                }
                let server = self.session.clone();
                let send = self.send.clone();
                thread::spawn(move || {
                    let session = &server;
                    let key = &source.directory_id;
                    let kept = session.as_kept().filter(|_| look == Look::First);
                    // All that was kept, before the first question to the server.
                    let sessions = kept
                        .iter()
                        .chain((!session.is_on_disk()).then_some(session));
                    for session in sessions {
                        // What was not kept, the server is asked for next.
                        let is_asked_next = session.is_on_disk() && !server.is_on_disk();
                        let publish = |content: SectionContent| {
                            if !is_asked_next || !content.is_lost() {
                                send(Update::Section(request.clone(), content));
                            }
                        };
                        if request.strong_count() > 0 {
                            let hubs = patiently(session, |s| s.section_hubs(key, 12));
                            publish(SectionContent::Hubs(or_empty(hubs)));
                        }
                        if request.strong_count() > 0 {
                            let collections = patiently(session, |s| s.collections(key));
                            publish(SectionContent::Collections(or_empty(collections)));
                        }
                        if request.strong_count() > 0 {
                            let kind = PlaylistType::for_kind(kind);
                            let playlists = kind.map_or(Ok(vec![]), |kind| {
                                or_empty(patiently(session, |s| s.playlists(kind)))
                            });
                            publish(SectionContent::Playlists(playlists));
                        }
                        if request.strong_count() > 0 {
                            let categories = patiently(session, |s| s.categories(key));
                            publish(SectionContent::Categories(or_empty(categories)));
                        }
                    }
                });
            }
            Command::Library(id, command) => {
                // Rating keys can name unrelated items after a profile or server switch.
                if id == self.catalog.id {
                    self.library_command(command)?;
                }
            }
            Command::Watchlist(request, look) => {
                let catalog = &self.catalog;
                let shelves = catalog.shelves.iter();
                let libraries: Vec<_> = shelves
                    .filter_map(|shelf| catalog.sections.get(&shelf.shelf_id).cloned())
                    .collect();
                let read = move |session: &Session| session.matched_watchlist(&libraries);
                self.read(request, look, read, Update::Watchlist);
            }
            Command::Search(request, query) => self.search(request, query),
            Command::Watched(key, watched) => {
                if watched {
                    self.session.scrobble(&key)?;
                } else {
                    self.session.unscrobble(&key)?;
                }
                (self.send)(Update::Watched(key, watched));
                self.refresh_recent()?;
            }
            Command::Switch(index) => self.install(self.session.switched(index)?, false, None)?,
            // Only Leave Room gives up the seat. The UI docks the player instead of closing it.
            Command::Close if self.room.is_some() => {}
            Command::Close | Command::Leave => self.leave_room()?,
            Command::LeaveListed(id) => {
                (self.send)(Update::Status(match self.session.leave(&id) {
                    Ok(()) => "You left the room.".into(),
                    Err(error) => format!("The room was not removed. {error}"),
                }));
                (self.send)(Update::RoomsChanged);
            }
            Command::Play(item) => {
                if self.room.is_some() {
                    if self.playing_key != item.key() {
                        return Err(Error::Media);
                    }
                    return self.handle(Command::Pause(false));
                }
                self.picked_quality = None;
                self.load_from(&item, VecDeque::new())?;
                self.before.clear();
            }
            Command::Create(item, users) => {
                if self.room.is_some() || !matches!(*item, MediaItem::Movie(_) | MediaItem::Tv(_)) {
                    return Err(Error::Media);
                }
                self.session.playback_url(&self.catalog, &item)?;
                if !self.is_playing(&item) {
                    return self.make_room(&item, &users, Self::enter);
                }
                let made = self.make_room(&item, &users, Self::go_on_in);
                return made.map_err(|error| {
                    Error::RoomNotMade(Box::new(match error {
                        // There is no room to leave and join again.
                        Error::Socket => Error::Transport("/ws".into()),
                        error => error,
                    }))
                });
            }
            Command::Join(id) => {
                if self.room.is_none() {
                    // One that does not open now stays in the list, to be tried again.
                    let room = self.session.join(&id)?;
                    self.enter(room)?;
                }
            }
            Command::Ready(value) => self.room_mut()?.ready(value)?,
            Command::Audio { volume, muted } => {
                (self.volume, self.muted) = (volume, muted);
                if let Some(player) = &mut self.player {
                    player.volume(volume, muted)?;
                }
            }
            Command::Configure(setting) => {
                match setting {
                    Setting::Speed(_) if self.room.is_some() => return Err(Error::RoomSpeed),
                    Setting::Quality(q) => {
                        self.change_quality(q, false)?;
                        self.picked_quality = Some(q);
                    }
                    Setting::External(_) | Setting::Audio(_) | Setting::Subtitle(_) => {
                        self.picking = true;
                        let switched = self.switch_track(setting);
                        // One that failed is not a pick.
                        self.picking &= switched.is_ok();
                        return switched;
                    }
                    _ => self
                        .player
                        .as_mut()
                        .ok_or(Error::Media)?
                        .configure(setting)?,
                }
                (self.send)(Update::Setting(setting));
            }
            Command::Toggle | Command::Pause(_) | Command::Seek(_) => {
                let starts = self
                    .room
                    .as_ref()
                    .is_some_and(|room| room.state.can_start())
                    && matches!(cmd, Command::Pause(false));
                if let Some(room) = &self.room
                    && room.state.phase != crate::state::RoomPhase::Started
                    && !matches!(cmd, Command::Pause(true))
                    && !starts
                {
                    return Err(Error::Lobby);
                }
                if let Some(tel) = self.standing().filter(|_| self.has_stopped()) {
                    match cmd {
                        Command::Pause(true) => {
                            self.plays_later(false);
                            return Ok(());
                        }
                        // It would go on by itself, so this is a pause.
                        Command::Toggle if self.room.is_none() && self.plays_again() => {
                            self.plays_later(false);
                            return Ok(());
                        }
                        Command::Seek(target) if self.room.is_none() => {
                            self.place_ms = target.resolve(&tel).unwrap_or(self.place_ms);
                            return Ok(());
                        }
                        _ => self.try_again(),
                    }
                    if !starts || self.has_stopped() {
                        return Ok(());
                    }
                }
                let tel = match self.sample_player() {
                    Ok(tel) => tel,
                    Err(error) => {
                        self.break_off(&error);
                        return Ok(());
                    }
                };
                if matches!(cmd, Command::Seek(_)) {
                    self.report_readiness(false);
                }
                // A jump to the end counts only once Plex has heard of somewhere before it.
                if matches!(cmd, Command::Seek(_)) && !self.underway && tel.position_ms > 0 {
                    self.report(false);
                }
                let player = self.player.as_mut().ok_or(Error::Media)?;
                if self.room.is_some() {
                    self.chase.end(player.as_mut())?;
                    player.nudge(1.0)?;
                }
                let (position, pause) = if let Command::Seek(target) = cmd {
                    let Some(position) = target.resolve(&tel) else {
                        return Ok(());
                    };
                    player.seek_ms(position)?;
                    if self.room.is_some() {
                        self.chase.sent(crate::net::now_ms());
                    }
                    (position, None)
                } else {
                    let pause = if let Command::Pause(value) = cmd {
                        value
                    } else {
                        tel.state == TransportState::Playing
                    };
                    if pause {
                        player.pause()?
                    } else {
                        // One that still opens joins the room once it has, like any late player.
                        if starts && !player.ready() {
                            player.hold(true)?;
                        }
                        player.play()?
                    }
                    // A room starts from its own place, wherever this player got to.
                    let from = match self.room.as_ref().filter(|_| starts) {
                        Some(room) => room.state.syncplay.snapshot().position_ms,
                        None => tel.position_ms,
                    };
                    (from, Some(pause))
                };
                self.report(false);
                if let Some(room) = &mut self.room {
                    room.control(position, pause)?;
                }
            }
            Command::Reopen => self.try_again(),
            Command::TryAgain { .. } | Command::OpenServer(_) => self.reach_out(cmd),
            Command::Stop
            | Command::SignOut
            | Command::SignIn
            | Command::CancelSignIn
            | Command::HoldReaching(_) => {}
        }
        Ok(())
    }
    /// Whether a library belongs to the server now connected, rather than one just left.
    fn owns(&self, source: &Arc<PinnedSource>) -> bool {
        self.catalog
            .sections
            .get(&source.directory_id)
            .is_some_and(|known| Arc::ptr_eq(known, source))
    }
}

#[cfg(test)]
#[path = "../tests/support/mod.rs"]
mod support;

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::playback::{MockVideoSurface, PlaybackBackend, PlaybackError, PlaybackTelemetry};
    use mpx_protocol::MediaKind;

    impl LivePlayer for MockVideoSurface {
        fn sample(&mut self) -> std::result::Result<Option<u64>, PlaybackError> {
            Ok(Some(self.telemetry().position_ms))
        }
        fn prepared_from(&self, ms: u64) -> u64 {
            ms
        }
        fn volume(&mut self, _: u8, _: bool) -> std::result::Result<(), PlaybackError> {
            Ok(())
        }
        fn configure(&mut self, setting: Setting) -> std::result::Result<(), PlaybackError> {
            match setting {
                Setting::Audio(1 | 2) | Setting::Subtitle(None | Some(1)) => Ok(()),
                _ => Err(PlaybackError::MissingTrack),
            }
        }
        fn external(&mut self, session: &Session, key: &str) -> Result<()> {
            session.subtitle_text(key).map(|_| ())
        }
    }

    /// An address where nobody answers. A free port that was only looked up may go to another test, which
    /// then answers there.
    pub(crate) const NOWHERE: &str = "http://127.0.0.1:1";

    pub(crate) type TestResult<T = ()> = std::result::Result<T, Box<dyn std::error::Error>>;

    /// What the fixture PMS saw, how it answers the next part PUTs, and what the worker reported.
    pub(super) struct Fixture {
        pub(super) requests: Receiver<String>,
        pub(super) puts: Sender<support::PutReply>,
        pub(super) updates: Receiver<Update>,
    }

    pub(super) fn with_direct_play(
        test: impl FnOnce(&mut Worker, &Receiver<String>) -> TestResult,
    ) -> TestResult {
        with_fixture(|worker, fixture| test(worker, &fixture.requests))
    }

    pub(super) fn with_fixture(
        test: impl FnOnce(&mut Worker, &Fixture) -> TestResult,
    ) -> TestResult {
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let (tx, requests) = mpsc::channel();
        let (puts, scripted) = mpsc::channel();
        let server = thread::spawn(move || {
            support::serve_with_requests(listener, None, Some(tx), Some(scripted))
        });
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let catalog = session.catalog()?;
        let (notify, updates) = mpsc::channel();
        let send: Notify = Arc::new(move |update| {
            let _ = notify.send(update);
        });
        let mut worker = Worker::new(session, catalog, send, false);
        worker.playing_key = "101".into();
        worker.direct = Some(worker.session.stream("/library/parts/42/video.mp4")?);
        worker.details.part_id = Some(42);
        worker.details.streams = serde_json::from_value(serde_json::json!([
            {"id":5,"streamType":2},{"id":6,"streamType":2,"selected":true},{"id":7,"streamType":2},
            {"id":8,"streamType":3,"codec":"pgs"},{"id":9,"streamType":3,"codec":"srt"},
            {"id":10,"streamType":3,"codec":"srt","key":"/library/streams/10.srt"}
        ]))?;
        worker.server_tracks = ServerTracks::from_details(&worker.details);
        let details = worker.details.clone();
        let direct = worker.plan(&details, Quality::Original, false, 0)?;
        let mut player = MockVideoSurface::new(16, 16)?;
        player.load(direct.as_str(), MediaKind::Movie, 120000)?;
        worker.player = Some(Box::new(player));
        let fixture = Fixture {
            requests,
            puts,
            updates,
        };
        let result = test(&mut worker, &fixture);
        worker.session.leave("room-1")?;
        server
            .join()
            .map_err(|_| "fixture thread")?
            .map_err(|e| e.to_string())?;
        result
    }

    #[test]
    fn a_library_opens_without_waiting_for_its_titles_or_artwork() -> TestResult {
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let server = thread::spawn(move || support::serve(listener));
        let client = Client::new(Some(&origin))?;
        // Puts a title in Continue Watching.
        client
            .connect_with_token("account")?
            .timeline("101", "paused", 25_200, 120_000)?;
        let (commands, rx) = mpsc::channel();
        let (tx, updates) = mpsc::channel();
        let send: Notify = Arc::new(move |update| {
            let _ = tx.send(update);
        });
        let launched = client.clone();
        let worker = thread::spawn(move || run(launched, None, &rx, send));
        let installed = loop {
            if let Update::Library(installed) = updates.recv_timeout(Duration::from_secs(5))? {
                break installed;
            }
        };
        let catalog = &installed.catalog;
        let (libraries, recent) = catalog.shelves.split_at(catalog.totals.len());
        // Every library is there to open, and nothing is listed before one is. That there is a tuner is
        // known, and its guide still to be read.
        assert_eq!(catalog.sections.len(), 4);
        assert!(catalog.shows.is_empty());
        assert!(libraries.iter().all(|library| library.items.is_empty()));
        assert!(catalog.is_live_due && catalog.has_tuner);
        let movie = &recent[0].items[0];
        assert!(crate::artwork::references(movie).thumb.is_some());
        let poster = installed
            .art
            .loaded(movie.key(), crate::artwork::ArtSlot::Tile);
        assert!(poster.is_none());
        commands.send(Command::Stop)?;
        worker.join().map_err(|_| "worker")??;
        client.connect_with_token("account")?.leave("room-1")?;
        server
            .join()
            .map_err(|_| "fixture thread")?
            .map_err(|e| e.to_string())?;
        Ok(())
    }

    /// An account with one empty server, except where `reply` answers a method and path itself.
    /// Serves until the process ends.
    pub(crate) fn plex(
        mut reply: impl FnMut(&str, &str) -> Option<(u16, serde_json::Value)> + Send + 'static,
    ) -> std::io::Result<String> {
        use std::io::{BufRead, BufReader, Read, Write};
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let addr = listener.local_addr()?;
        let origin = format!("http://{addr}");
        let uri = origin.clone();
        thread::spawn(move || -> std::io::Result<()> {
            for stream in listener.incoming() {
                let mut stream = stream?;
                let mut reader = BufReader::new(&stream);
                let mut head = String::new();
                while reader.read_line(&mut head)? > 0 && !head.ends_with("\r\n\r\n") {}
                let length = head.to_ascii_lowercase();
                let length = length
                    .lines()
                    .find_map(|l| l.strip_prefix("content-length:"));
                let length = length.and_then(|l| l.trim().parse().ok()).unwrap_or(0);
                reader.read_exact(&mut vec![0; length])?;
                let mut words = head.split_whitespace();
                let (method, target) = (words.next(), words.next());
                let path = target.and_then(|t| t.split('?').next()).unwrap_or_default();
                let answer = reply(method.unwrap_or_default(), path);
                let (status, body) = answer.unwrap_or_else(|| match path {
                    "/api/v2/user" => (200, serde_json::json!({"id":1,"title":"Viewer"})),
                    "/api/v2/resources" => (
                        200,
                        serde_json::json!([{
                            "name":"Den","provides":"server","clientIdentifier":"den","owned":true,
                            "connections":[{"uri":uri,"protocol":"http","address":"127.0.0.1",
                                "port":addr.port(),"local":true,"relay":false}]
                        }]),
                    ),
                    "/identity" => (
                        200,
                        serde_json::json!({
                            "MediaContainer":{"machineIdentifier":"den"}
                        }),
                    ),
                    "/livetv/dvrs" => (404, serde_json::json!({})),
                    _ => (200, serde_json::json!({"MediaContainer":{}})),
                });
                let body = body.to_string();
                let length = body.len();
                write!(
                    stream,
                    "HTTP/1.1 {status} Reply\r\nContent-Length: {length}\r\nConnection: close\r\n\r\n{body}"
                )?;
            }
            Ok(())
        });
        Ok(origin)
    }

    #[test]
    fn a_download_that_breaks_off_goes_on_where_it_was() -> TestResult {
        use std::io::Read;
        with_fixture(|worker, _| {
            let data: Vec<u8> = (0..1_000_000_u32).map(|i| (i / 7) as u8).collect();
            // From a server that hangs up after this many bytes, every time.
            let mut download = |limit: usize| -> TestResult<std::io::Result<Vec<u8>>> {
                let file = crate::http_source::tests::file(data.clone(), limit)?;
                let origin = url::Url::parse(&file)?.origin().ascii_serialization();
                worker.session.endpoint.connection.uri = origin;
                let key = "/library/parts/42/video.mp4";
                let (size, mut file) = crate::downloads::transfer(&worker.session, key)?;
                assert_eq!(size, 1_000_000);
                let mut all = Vec::new();
                Ok(file.read_to_end(&mut all).map(|_| all))
            };
            assert!(download(90_000)?? == data);
            let gone = download(0)?.err().ok_or("it arrived")?;
            assert_eq!(gone.kind(), std::io::ErrorKind::ConnectionAborted);
            Ok(())
        })
    }

    #[test]
    fn a_download_is_never_continued_with_another_file() -> TestResult {
        use std::io::Read;
        let continues = |labels| -> TestResult<bool> {
            let mut arrived = false;
            with_fixture(|worker, _| {
                let data = vec![7; 100_000];
                let file = crate::http_source::tests::labelled_file(data, 90_000, labels)?;
                let origin = url::Url::parse(&file)?.origin().ascii_serialization();
                worker.session.endpoint.connection.uri = origin;
                let key = "/library/parts/42/video.mp4";
                let (_, mut file) = crate::downloads::transfer(&worker.session, key)?;
                arrived = file.read_to_end(&mut Vec::new()).is_ok();
                Ok(())
            })?;
            Ok(arrived)
        };
        let both = "ETag: \"1\"\r\nLast-Modified: Mon, 28 Dec 2026 10:00:00 GMT\r\n";
        let later = "Last-Modified: Tue, 29 Dec 2026 10:00:00 GMT\r\n";
        assert!(continues([both, both])?);
        // An answer with the same ETag may leave the date out.
        assert!(continues([both, "ETag: \"1\"\r\n"])?);
        assert!(!continues([both, "ETag: \"2\"\r\n"])?);
        assert!(!continues([both, ""])?);
        assert!(!continues([
            both,
            "ETag: \"1\"\r\nLast-Modified: Tue, 29 Dec 2026 10:00:00 GMT\r\n"
        ])?);
        assert!(!continues([
            "Last-Modified: Mon, 28 Dec 2026 10:00:00 GMT\r\n",
            later
        ])?);
        Ok(())
    }

    #[test]
    fn queued_playlist_deletion_cannot_cross_catalogs() -> TestResult {
        with_fixture(|worker, fixture| {
            let old = uuid::Uuid::new_v4();
            worker.handle(Command::Library(
                old,
                LibraryCommand::DeletePlaylist("801".into()),
            ))?;
            assert!(
                !fixture
                    .updates
                    .try_iter()
                    .any(|update| matches!(update, Update::PlaylistsChanged(_)))
            );
            Ok(())
        })
    }

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub(super) enum Preroll {
        Ready,
        Loading,
        Fails,
        FailLoad,
        /// The stream is over, wherever it got to.
        Ends,
    }

    /// Prerolls every load until the test resolves it, like the GStreamer player.
    pub(super) struct AsyncPlayer {
        pub(super) surface: MockVideoSurface,
        pub(super) preroll: std::rc::Rc<std::cell::Cell<Preroll>>,
        pub(super) configured_audio: std::rc::Rc<std::cell::Cell<Option<i32>>>,
    }
    impl PlaybackBackend for AsyncPlayer {
        fn load(
            &mut self,
            key: &str,
            kind: MediaKind,
            duration_ms: u64,
        ) -> std::result::Result<(), PlaybackError> {
            if self.preroll.get() == Preroll::FailLoad {
                return Err(PlaybackError::Pipeline("load this item"));
            }
            self.preroll.set(Preroll::Loading);
            self.surface.load(key, kind, duration_ms)
        }
        fn play(&mut self) -> std::result::Result<(), PlaybackError> {
            self.surface.play()
        }
        fn pause(&mut self) -> std::result::Result<(), PlaybackError> {
            self.surface.pause()
        }
        fn seek_ms(&mut self, ms: u64) -> std::result::Result<(), PlaybackError> {
            self.surface.seek_ms(ms)
        }
        fn set_rate(&mut self, rate: f64) -> std::result::Result<(), PlaybackError> {
            self.surface.set_rate(rate)
        }
        fn hold(&mut self, held: bool) -> std::result::Result<(), PlaybackError> {
            self.surface.hold(held)
        }
        // GStreamer reports a failed manifest fetch or decode on the bus during preroll.
        fn tick(&mut self, delta_ms: u64) -> std::result::Result<(), PlaybackError> {
            if self.preroll.get() == Preroll::Fails {
                return Err(PlaybackError::Pipeline("decode this item"));
            }
            self.surface.tick(delta_ms)
        }
        fn telemetry(&self) -> PlaybackTelemetry {
            let mut tel = self.surface.telemetry();
            if self.preroll.get() == Preroll::Ends {
                tel.state = TransportState::Idle;
            }
            tel
        }
    }
    impl LivePlayer for AsyncPlayer {
        fn sample(&mut self) -> std::result::Result<Option<u64>, PlaybackError> {
            LivePlayer::sample(&mut self.surface)
        }
        fn prepared_from(&self, ms: u64) -> u64 {
            ms
        }
        fn volume(&mut self, _: u8, _: bool) -> std::result::Result<(), PlaybackError> {
            Ok(())
        }
        fn configure(&mut self, setting: Setting) -> std::result::Result<(), PlaybackError> {
            if let Setting::Audio(index @ 0..=2) = setting {
                self.configured_audio.set(Some(index));
                return Ok(());
            }
            LivePlayer::configure(&mut self.surface, setting)
        }
        fn external(&mut self, session: &Session, key: &str) -> Result<()> {
            self.surface.external(session, key)
        }
        fn ready(&self) -> bool {
            matches!(self.preroll.get(), Preroll::Ready | Preroll::Ends)
        }
    }

    pub(super) fn async_transcode(
        worker: &mut Worker,
        fx: &Fixture,
    ) -> std::result::Result<std::rc::Rc<std::cell::Cell<Preroll>>, Box<dyn std::error::Error>>
    {
        let preroll = std::rc::Rc::new(std::cell::Cell::new(Preroll::Ready));
        worker.player = Some(Box::new(AsyncPlayer {
            surface: MockVideoSurface::new(16, 16)?,
            preroll: preroll.clone(),
            configured_audio: Default::default(),
        }));
        worker.change_quality(Quality::P720, false)?;
        preroll.set(Preroll::Ready);
        worker.tick()?;
        assert!(fx.requests.try_recv().is_err());
        Ok(preroll)
    }

    /// The fixture's two films, the first with the only key its timeline accepts.
    pub(super) fn films(worker: &Worker) -> std::result::Result<[MediaItem; 2], &'static str> {
        let shelves = worker.catalog.shelves.iter();
        let films: Vec<_> = shelves.flat_map(|s| s.items.clone()).take(2).collect();
        films
            .try_into()
            .map_err(|_| "the fixture catalog needs two titles")
    }
}
