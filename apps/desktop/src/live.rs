//! One worker owns the blocking TLS, WebSocket and player handles. Rune only
//! consumes snapshots and sends intent, including while a PIN is being linked.
use crate::{
    artwork::{ArtRequest, ArtworkCache, take_staged},
    catalog::{
        Catalog, Category, Collection, FilterValue, Hub, ItemPage, LiveTv, Page, PlaybackDetails,
        Playlist, PlaylistType, SearchPage, Watchlist, resume_ms,
    },
    downloads::{Login, Saved, Scope},
    in_window::{InWindowPlayer, LivePlayer, Setting},
    metadata::Metadata,
    net::{
        Account, Client, Error, LateServers, PinnedSource, PlexTracks, Result, Room, Session,
        TrackPlayback, Tuned, VerifiedServerCandidate, room_rating_key,
    },
    playback::{
        MpvIpcBackend, PlaybackBackend, PlaybackTelemetry, SeekTarget, TransportState,
        counts_as_watched, reached,
    },
    playback_defaults::{Language, Pick, Picks, PlaybackDefaults},
    quality::{Quality, Subtitles},
    reach::{Choice, Next, PATIENCE, Picked, Reaching, Unreached, Why, delay, identity_limit},
    servers::{Server, ServerLibrary},
    state::{SignIn, WatchTogetherState, media_item_duration_ms, media_item_title},
    syncplay_ws::Syncplay,
};
use mpx_core_rs::{LibraryMeta, LibraryQuery, SyncplayAction};
use mpx_protocol::{EpgAiring, LibraryShelf, MediaItem, MediaKind};
use rune::Waker;
use std::{
    collections::{HashMap, VecDeque},
    sync::{
        Arc, Mutex, Weak,
        mpsc::{self, Receiver, RecvTimeoutError, Sender},
    },
    thread,
    time::{Duration, Instant},
};

pub(crate) enum SectionContent {
    Hubs(Result<Vec<Hub>>),
    Collections(Result<Vec<Collection>>),
    Playlists(Result<Vec<Playlist>>),
    Categories(Result<Vec<Category>>),
}

/// Where a full-page grid's titles come from.
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) enum ListSource {
    /// A hub or person, by the path the server gave for it.
    Path(String),
    Collection(String),
    Playlist(String),
}

/// Where a queued title goes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum QueueEnd {
    Next,
    Last,
}

/// What to open on a server once it connects.
pub(crate) enum Opening {
    /// A library section's key.
    Library(String),
    Item(Box<Metadata>),
    List(String, ListSource),
}

/// The speed a press and hold plays at.
const HOLD_RATE: f64 = 2.0;

/// Servers without a feature answer 403 or 404 for it, which means there is nothing to list.
fn or_empty<T>(result: Result<Vec<T>>) -> Result<Vec<T>> {
    match result {
        Err(Error::Status(_, 403 | 404)) => Ok(vec![]),
        result => result,
    }
}

pub(crate) enum LibraryCommand {
    ChoosePlaylist(String, PlaylistType),
    CreatePlaylist(String, PlaylistType, String),
    AddToPlaylist(String, String),
    DeletePlaylist(String),
    RenamePlaylist(String, String),
    /// Moves an item of a playlist to follow another, or to the top.
    MovePlaylistItem(String, String, Option<String>),
    SetWatchlist(String, bool),
    RemoveRecent(String),
}

pub(crate) enum Command {
    Play(Box<MediaItem>),
    Next,
    Dismiss,
    Profiles,
    Profile(String, Option<String>),
    /// Open Plex's sign-in page as soon as there is one.
    SignIn,
    /// Stop waiting for the sign-in page that is open.
    CancelSignIn,
    /// Try the server again now. `restart` also gives up on a try under way, such as one from before
    /// the network was back.
    TryAgain {
        restart: bool,
    },
    /// Whether the viewer is choosing a server or using a download while the wanted server does not
    /// answer. Nothing may move away under them.
    HoldReaching(bool),
    /// Open the account on the server with this machine identifier instead.
    OpenServer(String),
    Rooms(Weak<()>),
    /// Images a view drew without.
    Art(Weak<()>, Vec<ArtRequest>),
    /// Posters for rooms whose title is not on a loaded shelf, as `(room id, rating key)`.
    RoomPosters(Weak<()>, Vec<(String, String)>),
    Friends,
    Invite(String, Vec<crate::net::User>),
    Download(Box<MediaItem>),
    Sync(Vec<Saved>),
    Create(Box<MediaItem>, Vec<u64>),
    /// Searches every connected server.
    Search(Weak<()>, String),
    Section(Arc<PinnedSource>, MediaKind, Weak<()>),
    /// A library's grid. Without a query, the server's own types and sorts decide it.
    Grid(Weak<()>, Arc<PinnedSource>, Option<LibraryQuery>),
    FilterValues(Weak<()>, String),
    HomeHubs(Weak<()>),
    /// Reads Continue Watching again.
    Recent,
    /// One title with its credits and what is inside it.
    Item(Weak<()>, String),
    List(Weak<()>, ListSource),
    /// The raw Plex XML of a title, for Get Info.
    Xml(Weak<()>, String),
    Guide(Weak<()>),
    /// Streams and tuners for the channels a refreshed guide lists.
    Tuners(
        HashMap<String, String>,
        HashMap<String, String>,
        Vec<EpgAiring>,
    ),
    Queue(Box<MediaItem>, QueueEnd),
    /// Plays the title this many places into the queue, passing over the ones before it. Its key
    /// says which title was pressed: the list on screen can be a step behind the queue.
    PlayQueued(usize, String),
    /// Takes the title this many places into the queue out of it, if it is still there.
    Unqueue(usize, String),
    AutoPlay(bool),
    /// What titles start with, and the videos whose tracks were picked in the player.
    Defaults(Box<PlaybackDefaults>, Box<Picks>),
    /// Plays at double speed while the video is pressed.
    Hold(bool),
    Library(uuid::Uuid, LibraryCommand),
    Watchlist(Weak<()>),
    Switch(usize),
    /// Connect to the library's server, then open it.
    OpenLibrary(Arc<PinnedSource>),
    /// Connect to the server with this machine identifier, then open something on it.
    OpenElsewhere(String, Opening),
    /// List the libraries of the server with this machine identifier.
    ServerLibraries(Weak<()>, String),
    /// Pin or unpin a library on any server, for the account that asked.
    SetPinned(Arc<PinnedSource>, bool, u64),
    SignOut,
    Close,
    Watched(String, bool),
    Configure(Setting),
    Pause(bool),
    Join(String),
    Leave,
    Toggle,
    Seek(SeekTarget),
    Audio {
        volume: u8,
        muted: bool,
    },
    Ready(bool),
    Stop,
}

/// One server's catalog, now the one being browsed.
pub(crate) struct Installed {
    pub catalog: Catalog,
    pub art: ArtworkCache,
    pub servers: Vec<Server>,
    /// Index in `servers` of the server the catalog came from.
    pub active: Option<usize>,
    /// Plex account the servers and pins belong to.
    pub account: Account,
    /// What to open first, when it was chosen while another server was connected.
    pub open: Option<Opening>,
}
impl Installed {
    fn new(session: &Session, catalog: Catalog, open: Option<Opening>) -> Self {
        Self {
            catalog,
            // Views ask for the images they draw, so the library never waits for artwork.
            art: ArtworkCache::default(),
            servers: session
                .servers
                .iter()
                .map(|s| Server::new(&s.endpoint.server_name, &s.endpoint.machine_identifier))
                .collect(),
            active: session.server_index(&session.endpoint.machine_identifier),
            account: session.user.clone(),
            open,
        }
    }
}

pub(crate) enum Update {
    Status(String),
    /// Tracks the viewer picked now play.
    Picked(Pick),
    Downloads(Scope, Vec<Saved>),
    Progress(Scope, String, u8, Arc<std::sync::atomic::AtomicBool>),
    Downloaded(Scope, Result<Saved>),
    Synced(Saved),
    RetrySync,
    SignIn(SignIn),
    /// The address to sign in on, for the press that asked for it.
    SignInPage(String),
    /// Plex cannot start a sign-in right now, and why. It is asked again without a press.
    SignInDelayed(String),
    /// Sign-in ended on an error that retrying the same request cannot fix.
    SignInFailed(Client, String),
    Rooms(Weak<()>, Result<Vec<Room>>),
    /// Images for a request that may since have been replaced.
    Artwork(Weak<()>, ArtworkCache),
    Profiles(Vec<crate::net::Profile>),
    Friends(Vec<crate::net::User>),
    Dismissed,
    Library(Box<Installed>),
    /// A server verified after the library was already on screen.
    Server(Server),
    /// Libraries of the server with this machine identifier.
    ServerLibraries(Weak<()>, String, Result<Vec<ServerLibrary>>),
    PinnedSources(Arc<PinnedSource>, Result<Vec<PinnedSource>>),
    SignedOut(Client),
    Section(Weak<()>, SectionContent),
    /// The types, filters and sorts of the library being browsed.
    Meta(Weak<()>, LibraryMeta),
    /// The next titles of the grid that was asked for.
    Grid(Weak<()>, Result<Page>),
    FilterValues(Weak<()>, String, Result<Vec<FilterValue>>),
    HomeHubs(Weak<()>, Result<Vec<Hub>>),
    Item(Weak<()>, String, Result<Box<ItemPage>>),
    /// The next titles of a full-page grid.
    List(Weak<()>, Result<Page>),
    /// One server's answer to a search, by machine identifier.
    Found(Weak<()>, String, Result<SearchPage>),
    /// Every server has answered.
    SearchDone(Weak<()>),
    Xml(Weak<()>, tempfile::NamedTempFile),
    Guide(Weak<()>, Result<LiveTv>),
    /// What the viewer queued, in order.
    Queue(Vec<MediaItem>),
    ChoosePlaylist(String, Vec<Playlist>),
    PlaylistsChanged(String),
    Watchlist(Weak<()>, Result<Watchlist>),
    WatchlistChanged,
    RemovedRecent(String),
    Recent(Option<LibraryShelf>, ArtworkCache),
    Watched(String, bool),
    Details(PlaybackDetails, rune::NativeSurface),
    Setting(Setting),
    Room(Box<WatchTogetherState>),
    Player(String, PlaybackTelemetry, Option<String>),
    Stopped,
}

pub(crate) struct Controller {
    pub commands: Sender<Command>,
    pub updates: Receiver<Update>,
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
                worker: None,
            },
            rx,
            tx,
        )
    }

    pub fn start(client: Client, token: Option<String>, wake: Waker) -> Self {
        let (commands, rx) = mpsc::channel();
        let (tx, updates) = mpsc::channel();
        let worker = thread::spawn(move || {
            let send = std::sync::Arc::new(move |update| {
                if tx.send(update).is_ok() {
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
            worker: Some(worker),
        }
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

/// How long typing must pause before a search is sent.
const SEARCH_DELAY: Duration = Duration::from_millis(300);

type Notify = std::sync::Arc<dyn Fn(Update) + Send + Sync>;

type Opened = (Session, Catalog, LateServers);

/// What waiting for the account's server came to.
enum Reached {
    Open(Box<Opened>),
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

/// Tries to open the account until it does, further apart each time. Every try runs on a thread of
/// its own, so the viewer can sign out, choose a server or close the app at any moment.
fn reach(
    client: &Client,
    token: &str,
    login: Option<Login>,
    rx: &Receiver<Command>,
    send: &dyn Fn(Update),
) -> Reached {
    let (names, wanted) = login.map_or((None, None), |login| {
        let names = (login.server_name, login.user_name);
        (Some(names), Some(login.scope.server))
    });
    let (server, user) = names.unwrap_or_default();
    let mut state = Reaching::first(server, user);
    let mut shown = None;
    let (tx, answers) = mpsc::channel();
    let mut last_id = 0_u32;
    let mut start = |tries: u32, wanted: Option<String>| {
        last_id += 1;
        let (id, tx, token) = (last_id, tx.clone(), token.to_owned());
        let client = client.clone().with_identity_limit(identity_limit(tries));
        thread::spawn(move || {
            let _ = tx.send((id, open_account(&client, &token, wanted.as_deref())));
        });
        id
    };
    let began = Instant::now();
    let mut tries = 0;
    let mut current = Some(start(tries, wanted.clone()));
    // The server picked from the list, tried beside the wanted one.
    let mut picked = None;
    let mut due = Instant::now();
    let (mut held, mut ready) = (false, None);
    loop {
        match rx.recv_timeout(Duration::from_millis(50)) {
            Ok(Command::Stop) | Err(RecvTimeoutError::Disconnected) => return Reached::Closed,
            Ok(Command::SignOut) => return Reached::SignedOut,
            Ok(Command::TryAgain { restart }) if !held => {
                if restart {
                    current = None;
                }
                due = Instant::now();
            }
            Ok(Command::HoldReaching(on)) => {
                held = on;
                picked = None;
                state.picked = None;
            }
            Ok(Command::OpenServer(id)) => {
                picked = Some(start(1, Some(id.clone())));
                state.picked = Some(Picked::Opening(id));
            }
            Ok(_) | Err(RecvTimeoutError::Timeout) => {}
        }
        while let Ok((id, answer)) = answers.try_recv() {
            let is_pick = Some(id) == picked;
            if !is_pick && Some(id) != current {
                continue;
            }
            match answer {
                Ok(opened) if is_pick || !held => return Reached::Open(Box::new(opened)),
                Ok(opened) => {
                    current = None;
                    ready = Some(opened);
                }
                Err(Error::Status(_, 401)) => return Reached::Refused,
                Err(_) if is_pick => {
                    picked = None;
                    if let Some(Picked::Opening(id)) = state.picked.take() {
                        state.picked = Some(Picked::Failed(id));
                    }
                }
                Err(e) => {
                    current = None;
                    due = Instant::now() + delay(tries);
                    tries = tries.saturating_add(1);
                    state.failure = Some(match e {
                        Error::Unreached(unreached) => *unreached,
                        _ => Unreached::plex(Why::PlexError),
                    });
                }
            }
        }
        if !held {
            if let Some(opened) = ready.take() {
                return Reached::Open(Box::new(opened));
            }
            if current.is_none() && Instant::now() >= due {
                current = Some(start(tries, wanted.clone()));
            }
        }
        state.slow |= state.failure.is_none() && began.elapsed() >= PATIENCE;
        let left = due.saturating_duration_since(Instant::now());
        state.next = if current.is_some() || ready.is_some() {
            Next::Trying
        } else {
            Next::Waiting(left.as_millis().div_ceil(1000) as u64)
        };
        if shown.as_ref() != Some(&state) {
            send(Update::SignIn(SignIn::Reaching(Box::new(state.clone()))));
            shown = Some(state.clone());
        }
    }
}

fn downloads(session: &Session, send: &Notify) {
    let scope = Scope::new(session);
    if let Err(e) = session.remember_downloads() {
        send(Update::Status(e.to_string()));
    }
    match scope.list() {
        Ok(rows) => send(Update::Downloads(scope, rows)),
        Err(e) => {
            send(Update::Downloads(scope, vec![]));
            send(Update::Status(e.to_string()));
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
        match Scope::cached(client.origin(), t) {
            Ok(Some(login)) => {
                match login.scope.list() {
                    Ok(rows) => send(Update::Downloads(login.scope.clone(), rows)),
                    Err(e) => send(Update::Status(e.to_string())),
                }
                remembered = Some(login);
            }
            Ok(None) => {}
            Err(e) => send(Update::Status(e.to_string())),
        }
    }
    let (session, catalog, late) = loop {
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
        match reach(&client, &login, remembered.take(), rx, send.as_ref()) {
            Reached::Open(opened) => break *opened,
            // The saved sign-in is no good any more. A code replaces it.
            Reached::Refused if persist_profile => token = None,
            Reached::Refused => return Err(Error::Status("the sign-in".into(), 401)),
            Reached::SignedOut => {
                if let Some(store) = &client.credentials {
                    store.update(None)?;
                }
                send(Update::SignedOut(client));
                return Ok(());
            }
            Reached::Closed => return Ok(()),
        }
    };
    downloads(&session, &send);
    send(Update::Library(Box::new(Installed::new(
        &session,
        catalog.clone(),
        None,
    ))));
    let mut worker = Worker::new(session, catalog, send.clone(), persist_profile);
    worker.late = late;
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
            send(Update::RetrySync);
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
        let mut changed = false;
        match rx.recv_timeout(delay) {
            Ok(Command::Stop) | Err(RecvTimeoutError::Disconnected) => break,
            Ok(Command::SignOut) => match worker.session.sign_out() {
                Ok(()) => {
                    worker.stop();
                    worker.cancel_download();
                    send(Update::SignedOut(client));
                    return Ok(());
                }
                Err(e) => send(Update::Status(e.to_string())),
            },
            Ok(cmd) => {
                changed = true;
                if let Command::Rooms(request) = &cmd {
                    rooms = Some((request.clone(), Instant::now()));
                }
                if let Err(err) = worker.handle(cmd) {
                    send(Update::Status(err.to_string()));
                }
            }
            Err(RecvTimeoutError::Timeout) => {}
        }
        if let Some(room) = &mut worker.room {
            match room.poll_with_position(|| match worker.player.as_mut()?.sample() {
                Ok(position) => position,
                Err(error) => {
                    send(Update::Status(error.to_string()));
                    None
                }
            }) {
                Ok(Some(outcome)) => {
                    if matches!(outcome.action, SyncplayAction::HardSeek { .. }) {
                        worker.report_readiness(false);
                    }
                    if let Some(player) = &mut worker.player {
                        match correct(player.as_mut(), &outcome.action) {
                            Ok(deadline) => worker.reset_rate = deadline,
                            Err(err) => send(Update::Status(err.to_string())),
                        }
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
        if changed || last.elapsed() >= tick {
            last = Instant::now();
            if let Some(room) = &worker.room {
                send(Update::Room(Box::new(room.state.clone())));
            }
            if let Some(player) = &mut worker.player {
                if worker
                    .reset_rate
                    .is_some_and(|deadline| Instant::now() >= deadline)
                {
                    worker.reset_rate = None;
                    if let Err(error) = player.set_rate(1.0) {
                        send(Update::Status(error.to_string()));
                    }
                }
                if let Err(e) = worker.tick()
                    && !worker.retune()
                {
                    worker.stop();
                    send(Update::Status(e.to_string()));
                }
            }
        }
    }
    worker.cancel_download();
    worker.stop();
    Ok(())
}

fn nudge_deadline(now: Instant, drift_ms: i64, playback_rate: f64) -> Option<Instant> {
    let delta = (playback_rate - 1.0).abs();
    if !playback_rate.is_finite() || playback_rate <= 0.0 || delta <= 1e-6 {
        return None;
    }
    let seconds = drift_ms.unsigned_abs() as f64 / 1000.0 / delta;
    now.checked_add(Duration::try_from_secs_f64(seconds).ok()?)
}

fn correct(player: &mut dyn PlaybackBackend, action: &SyncplayAction) -> Result<Option<Instant>> {
    match action {
        SyncplayAction::HardSeek {
            target_position_ms,
            paused,
        } => {
            // The room's clock runs on past the end; a finished video stays finished.
            let now = player.telemetry();
            let end = now.duration_ms.saturating_sub(500);
            if !*paused && end > 0 && *target_position_ms >= end && now.position_ms >= end {
                return Ok(None);
            }
            player.set_rate(1.0)?;
            player.seek_ms(*target_position_ms)?;
            if *paused {
                player.pause()?
            } else {
                player.play()?
            }
        }
        SyncplayAction::SoftNudge {
            playback_rate,
            drift_ms,
        } => {
            let rate = if playback_rate.is_finite() && *playback_rate > 0. {
                playback_rate.clamp(0.97, 1.03)
            } else {
                1.
            };
            let deadline = nudge_deadline(Instant::now(), *drift_ms, rate);
            player.set_rate(if deadline.is_some() { rate } else { 1.0 })?;
            return Ok(deadline);
        }
        SyncplayAction::None => player.set_rate(1.0)?,
        SyncplayAction::Broadcast { .. } => {}
    }
    Ok(None)
}

/// How far into a title the first report from past its start is due.
const BEGINS_MS: u64 = 5_000;

/// Whether the title playing has been shown as watched yet.
#[derive(Default)]
struct Finish {
    shown: bool,
}
impl Finish {
    fn due(&mut self, t: &PlaybackTelemetry) -> bool {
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

/// A failed PUT may have reached PMS. Only the tracks it included need recovery.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum ServerTrack {
    Confirmed(Option<u64>),
    Unknown,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct ServerTracks {
    audio: ServerTrack,
    /// Only burned subtitles. A saved text sidecar needs no PMS change.
    subtitle: ServerTrack,
}

/// The audio and burned subtitle PMS must hold to transcode `details`.
fn plex_selection(details: &PlaybackDetails) -> (Option<u64>, Option<u64>) {
    let burned = details
        .selected(3)
        .filter(|_| Subtitles::for_details(details) == Subtitles::Burn);
    (
        details.effective_audio().map(|stream| stream.id),
        burned.map(|stream| stream.id),
    )
}

impl ServerTracks {
    fn from_details(details: &PlaybackDetails) -> Self {
        let (audio, subtitle) = plex_selection(details);
        Self {
            audio: ServerTrack::Confirmed(audio),
            subtitle: ServerTrack::Confirmed(subtitle),
        }
    }
}

fn select(details: &mut PlaybackDetails, kind: u8, id: u64) {
    for s in &mut details.streams {
        if s.stream_type == kind {
            s.selected = s.id == id;
        }
    }
}

/// Friends open and close rooms while Home is on screen, and Plex sends nothing to say so.
const ROOM_REFRESH: Duration = Duration::from_secs(10);

/// A stream lost again within this long of being reopened is not coming back.
const REOPEN_INTERVAL: Duration = Duration::from_secs(30);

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
    server_tracks: ServerTracks,
    quality: Quality,
    apply_tracks: bool,
    finish: Finish,
    /// Whether Plex has heard of the title playing from past its start and short of its end. Only
    /// then does a report from the end count a view.
    underway: bool,
    persist_profile: bool,
    syncing: Option<thread::JoinHandle<()>>,
    download: Option<Arc<std::sync::atomic::AtomicBool>>,
    session: Session,
    catalog: Catalog,
    player: Option<Box<dyn LivePlayer>>,
    reported: Instant,
    /// Whether this title has played at all. A Watch Together lobby holds it paused at 0:00, and
    /// reporting that would erase the viewer's own resume point.
    played: bool,
    room: Option<Syncplay>,
    last_reconnect: Option<Instant>,
    playing: String,
    playing_key: String,
    reset_rate: Option<Instant>,
    last_progress: Option<(u64, Instant)>,
    /// Titles the viewer lined up, ahead of the following episode.
    queue: VecDeque<MediaItem>,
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
            last_reconnect: None,
            playing: String::new(),
            playing_key: String::new(),
            reset_rate: None,
            last_progress: None,
            reported: Instant::now(),
            played: false,
            send,
            persist_profile,
            details: PlaybackDetails::default(),
            pending_switch: None,
            direct: None,
            fallback: false,
            transcode: None,
            reopened: None,
            missing_audio: None,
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
            queue: VecDeque::new(),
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
            let endpoint = &server.endpoint;
            let listed = Server::new(&endpoint.server_name, &endpoint.machine_identifier);
            // Listed first, so the UI's request for its libraries finds it here.
            self.session.servers.push(server);
            (self.send)(Update::Server(listed));
        }
    }
    fn sample_player(&mut self) -> Result<PlaybackTelemetry> {
        let player = self.player.as_mut().ok_or(Error::Media)?;
        if let Err(error) = player.tick(0) {
            if self.pending_switch.take().is_some() {
                // The old stream is gone, so the committed tracks cannot resume.
                self.stop();
                return Err(self.abandon_switch(error.into()));
            }
            if self.fallback {
                self.change_quality(crate::quality::Quality::Original, true)?;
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
    fn report_readiness(&mut self, ready: bool) {
        if self
            .room
            .as_ref()
            .is_some_and(|room| room.needs_ready(ready))
            && let Err(error) = self.handle(Command::Ready(ready))
        {
            // The next socket poll handles reconnection. A failed write must not close the room.
            (self.send)(Update::Status(error.to_string()));
        }
    }

    fn local_playback_ready(&mut self, tel: &PlaybackTelemetry, now: Instant) -> bool {
        let buffered = self.room.as_ref().is_some_and(Syncplay::connected)
            && self
                .player
                .as_ref()
                .is_some_and(|player| player.playback_ready());
        if !buffered || tel.state != TransportState::Playing {
            self.last_progress = None;
            return buffered && tel.state == TransportState::Paused;
        }
        // A stalled decoder can stop delivering frames without a buffering event.
        // External mpv exposes the playhead instead of a frame counter.
        let progress = if tel.presented_frames > 0 {
            tel.presented_frames
        } else {
            tel.position_ms
        };
        if let Some((previous, since)) = self.last_progress
            && previous == progress
        {
            return now.duration_since(since) < Duration::from_secs(1);
        }
        self.last_progress = Some((progress, now));
        true
    }

    fn tick(&mut self) -> Result<()> {
        let mut tel = self.sample_player()?;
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
                || (tel.state == TransportState::Playing
                    && self.details.countdown(&tel) == Some(0)))
        {
            self.play_next()?;
        } else if tel.state == TransportState::Idle {
            self.queue.clear();
            self.stop();
            self.refresh_recent()?;
        } else {
            let started = !self.played && tel.state == TransportState::Playing;
            self.played |= started;
            tel.media_key.clone_from(&self.playing_key);
            // The first report from past the start goes out early, for titles that end soon.
            let begins = !self.underway
                && tel.position_ms > 0
                && tel.position_ms >= BEGINS_MS.min(tel.duration_ms / 2);
            let caption = self.player.as_ref().and_then(|p| p.caption());
            (self.send)(Update::Player(self.playing.clone(), tel, caption));
            if started || begins || self.reported.elapsed() >= Duration::from_secs(10) {
                self.report(false);
            }
        }
        Ok(())
    }
    fn play_next(&mut self) -> Result<()> {
        if self.room.is_some() {
            return Err(Error::Media);
        }
        if self.queue.is_empty() {
            let next = self.details.next.clone().ok_or(Error::Media)?;
            self.load(&next, false)
        } else {
            self.load_queued(0)
        }
    }
    /// Loads a queued title, passing over the ones before it. If it cannot start, the queue stays
    /// as it was.
    fn load_queued(&mut self, place: usize) -> Result<()> {
        let item = self.queue.get(place).cloned().ok_or(Error::Media)?;
        let mut rest = self.queue.clone();
        rest.drain(..=place);
        self.load_from(&item, rest)
    }
    /// Loads a title with `queue` behind it.
    fn load_from(&mut self, item: &MediaItem, queue: VecDeque<MediaItem>) -> Result<()> {
        let before = std::mem::replace(&mut self.queue, queue);
        let result = self.load(item, false);
        if result.is_err() {
            self.queue = before;
        }
        result
    }
    fn enqueue(&mut self, item: MediaItem, end: QueueEnd) -> Result<()> {
        if self.player.is_none() || self.room.is_some() {
            return Err(Error::Media);
        }
        match end {
            QueueEnd::Next => self.queue.push_front(item),
            QueueEnd::Last => self.queue.push_back(item),
        }
        self.show_queue();
        (self.send)(Update::Status(
            match end {
                QueueEnd::Next => "Will play next",
                QueueEnd::Last => "Added to queue",
            }
            .into(),
        ));
        Ok(())
    }
    fn show_queue(&self) {
        (self.send)(Update::Queue(self.queue.iter().cloned().collect()));
    }
    /// Whether the title at this place in the queue is the one with this key.
    fn queued(&self, place: usize, key: &str) -> bool {
        self.queue.get(place).is_some_and(|item| item.key() == key)
    }
    fn play_queued(&mut self, place: usize, key: &str) -> Result<()> {
        if self.room.is_some() || !self.queued(place, key) {
            return Err(Error::Media);
        }
        self.load_queued(place)
    }
    fn hold(&mut self, on: bool) -> Result<()> {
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
    fn stop_transcode(&mut self) {
        if let Some(id) = self.transcode.take()
            && let Err(e) = self.session.stop_transcode(id)
        {
            (self.send)(Update::Status(e.to_string()));
        }
    }

    // Direct Play changes tracks locally. PMS transcodes the selections saved on the part.
    // Subtitle 0 turns subtitles off. Never clear a saved sidecar on audio-only recovery.
    fn persist_streams(&mut self, audio: Option<u64>, subtitle: Option<u64>) -> Result<()> {
        let send_subtitle = (self.server_tracks.subtitle != ServerTrack::Confirmed(subtitle))
            .then_some(subtitle.unwrap_or(0));
        // Include a prerolling audio change in the replacement subtitle selection.
        let pending_audio = send_subtitle.is_some()
            && self.pending_switch.is_some()
            && self.details.effective_audio().map(|s| s.id) != audio;
        let send_audio = audio
            .filter(|_| pending_audio || self.server_tracks.audio != ServerTrack::Confirmed(audio));
        if send_audio.is_none() && send_subtitle.is_none() {
            return Ok(());
        }
        let part = self.details.part_id.ok_or(Error::Media)?;
        let result = self.session.select_streams(part, send_audio, send_subtitle);
        let after_put = |id| {
            if result.is_ok() {
                ServerTrack::Confirmed(id)
            } else {
                ServerTrack::Unknown
            }
        };
        if send_audio.is_some() {
            self.server_tracks.audio = after_put(audio);
        }
        if send_subtitle.is_some() {
            self.server_tracks.subtitle = after_put(subtitle);
        }
        result
    }

    // Plans `details`, which a track switch commits only after its stream loads.
    fn plan(
        &mut self,
        details: &PlaybackDetails,
        quality: Quality,
        force_hls: bool,
    ) -> Result<url::Url> {
        let direct = self.direct.as_ref().ok_or(Error::Media)?;
        let subtitles = Subtitles::for_details(details);
        let use_hls = force_hls
            || quality != Quality::Original
            || details.selected(3).is_some_and(|stream| stream.bitmap())
            || direct.path() == "/video/:/transcode/universal/start.m3u8";
        let id = uuid::Uuid::new_v4();
        let url = if use_hls {
            // Also reconciles a pick left on PMS by a failed restore. A refusal
            // aborts here, before the current stream stops.
            let (audio, subtitle) = plex_selection(details);
            self.persist_streams(audio, subtitle)?;
            let hls = self
                .session
                .hls(&self.playing_key, quality, id, subtitles)?;
            self.session.prime_transcode(&hls)?;
            hls
        } else {
            direct.clone()
        };
        self.stop_transcode();
        self.transcode = use_hls.then_some(id);
        self.quality = quality;
        self.apply_tracks = true;
        self.fallback = !use_hls && !url.path().ends_with(".m3u8");
        Ok(url)
    }

    fn change_quality(&mut self, quality: Quality, force_hls: bool) -> Result<()> {
        let switching = self.pending_switch.is_some();
        let details = self.active_details().clone();
        self.replan(&details, quality, force_hls).map_err(|error| {
            // A failed reload stops the pending pipeline. Planning errors leave it intact.
            if switching && self.player.is_none() {
                self.abandon_switch(error)
            } else {
                error
            }
        })
    }

    // Playback continues if planning fails. A failed load stops it, because the
    // player has already dropped the old stream.
    fn replan(
        &mut self,
        details: &PlaybackDetails,
        quality: Quality,
        force_hls: bool,
    ) -> Result<()> {
        let player = self.player.as_mut().ok_or(Error::Media)?;
        let mut tel = player.telemetry();
        if let Some(ms) = player.sample()? {
            tel.position_ms = ms;
        }
        let url = self.plan(details, quality, force_hls)?;
        self.report_readiness(false);
        let player = self.player.as_mut().ok_or(Error::Media)?;
        let mut reload = || -> Result<()> {
            player.configure(Setting::Subtitle(None))?;
            player.load(url.as_str(), tel.media_kind, tel.duration_ms)?;
            if tel.state == TransportState::Paused {
                player.pause()?;
            }
            if tel.position_ms > 0 {
                player.seek_ms(tel.position_ms)?;
            }
            player.set_rate(tel.playback_rate)?;
            Ok(())
        };
        if let Err(error) = reload() {
            self.stop();
            return Err(error);
        }
        Ok(())
    }

    fn local_track(&mut self, setting: Setting) -> Result<()> {
        let player = self.player.as_mut().ok_or(Error::Media)?;
        if let Setting::External(id) = setting {
            let key = self
                .details
                .streams
                .iter()
                .find(|s| s.stream_type == 3 && s.id == id)
                .and_then(|s| s.key.as_deref())
                .ok_or(Error::Media)?;
            player.external(&self.session, key)
        } else {
            Ok(player.configure(setting)?)
        }
    }

    // A ready HLS stream already contains the new audio, but a text sidecar
    // still has to load. On failure the unburned video can keep playing.
    fn commit_reload(&mut self, mut candidate: PlaybackDetails) -> Result<()> {
        let mut result = Ok(());
        if self.transcode.is_some() {
            self.apply_tracks = false;
            if let Some(stream) = candidate.selected(3)
                && stream.key.is_some()
                && !stream.bitmap()
            {
                result = self.local_track(Setting::External(stream.id));
                if result.is_err() {
                    self.picking = false;
                    select(&mut candidate, 3, 0);
                }
            }
        }
        self.commit_streams(candidate);
        result
    }

    fn commit_streams(&mut self, candidate: PlaybackDetails) {
        let audio = self.details.selected_index(2);
        let subtitle = self.details.selected(3).map(|s| s.id);
        self.details.streams = candidate.streams;
        if let Some(index) = self.details.selected_index(2)
            && Some(index) != audio
        {
            (self.send)(Update::Setting(Setting::Audio(index)));
        }
        let selected = self.details.selected(3);
        if selected.map(|s| s.id) != subtitle {
            let setting = match selected {
                Some(stream) if stream.key.is_some() => Setting::External(stream.id),
                _ => Setting::Subtitle(self.details.selected_index(3)),
            };
            (self.send)(Update::Setting(setting));
        }
        if std::mem::take(&mut self.picking)
            && let Some(video) = self.video()
        {
            let pick = Pick {
                video,
                audio: self.details.effective_audio().map(|s| s.id),
                subtitle: self.details.selected(3).map(|s| s.id),
            };
            self.picks.remember(pick.clone());
            (self.send)(Update::Picked(pick));
        }
    }

    /// The video playing, by the name picks go under.
    fn video(&self) -> Option<String> {
        let part = self.details.part_id?;
        let machine = &self.session.endpoint.machine_identifier;
        Some(format!("{machine}/{part}"))
    }

    /// Selects what the video in `self.details` starts with: the tracks picked for it before, else
    /// the viewer's defaults. Returns whether they differ from what Plex has selected.
    fn select_starting_tracks(&mut self) -> bool {
        let chosen = |details: &PlaybackDetails| {
            let audio = details.effective_audio().map(|s| s.id);
            (audio, details.selected(3).map(|s| s.id))
        };
        let plex = chosen(&self.details);
        let picked = self.video().and_then(|video| {
            let pick = self.picks.get(&video)?;
            // The file may have been replaced since.
            let known = |id: Option<u64>| {
                id.is_none_or(|id| self.details.streams.iter().any(|s| s.id == id))
            };
            (known(pick.audio) && known(pick.subtitle)).then_some((pick.audio, pick.subtitle))
        });
        let (audio, subtitle) = picked.unwrap_or_else(|| {
            let device = Language::of_device().map(|language| language.tag.as_str());
            self.defaults.tracks(&self.details, device)
        });
        if (audio, subtitle) == plex {
            return false;
        }
        if let Some(audio) = audio {
            select(&mut self.details, 2, audio);
        }
        select(&mut self.details, 3, subtitle.unwrap_or(0));
        true
    }

    fn restore_tracks(&mut self) -> Result<()> {
        if self.transcode.is_none()
            && let Some(index) = self.details.selected_index(2)
        {
            self.switch_track(Setting::Audio(index))?;
            if self.transcode.is_some() {
                // A missing local audio track triggered a new HLS load.
                return Ok(());
            }
        }
        if let Some(stream) = self.details.selected(3)
            && !stream.bitmap()
        {
            if stream.key.is_some() {
                if let Err(error) = self.local_track(Setting::External(stream.id)) {
                    select(&mut self.details, 3, 0);
                    (self.send)(Update::Setting(Setting::Subtitle(None)));
                    return Err(error);
                }
            } else if self.transcode.is_none()
                && let Some(index) = self.details.selected_index(3)
            {
                self.switch_track(Setting::Subtitle(Some(index)))?;
            }
        }
        Ok(())
    }

    fn switch_track(&mut self, setting: Setting) -> Result<()> {
        let (kind, id) = match setting {
            Setting::Subtitle(None) => (3, 0),
            Setting::External(id)
                if self
                    .details
                    .streams
                    .iter()
                    .any(|s| s.id == id && s.stream_type == 3 && s.key.is_some()) =>
            {
                (3, id)
            }
            Setting::Audio(i) | Setting::Subtitle(Some(i)) => {
                let kind = if matches!(setting, Setting::Audio(_)) {
                    2
                } else {
                    3
                };
                let stream = self
                    .details
                    .embedded(kind)
                    .nth(usize::try_from(i).map_err(|_| Error::Media)?)
                    .ok_or(Error::Media)?;
                (kind, stream.id)
            }
            _ => return Err(Error::Media),
        };
        let bitmap = self
            .details
            .streams
            .iter()
            .any(|s| s.id == id && s.bitmap());
        let hls = self.transcode.is_some()
            || self
                .direct
                .as_ref()
                .is_some_and(|url| url.path().ends_with(".m3u8"));
        let replan = hls
            || bitmap
            || match self.local_track(setting) {
                Ok(()) => false,
                Err(Error::Playback(crate::playback::PlaybackError::MissingTrack))
                    if !matches!(setting, Setting::External(_)) =>
                {
                    true
                }
                Err(error) => return Err(error),
            };
        let mut next = self.active_details().clone();
        let restore_direct = matches!(setting, Setting::Subtitle(None))
            && self.quality == Quality::Original
            && self.transcode.is_some()
            && Subtitles::for_details(&next) == Subtitles::Burn
            && next
                .effective_audio()
                .is_none_or(|s| self.missing_audio != Some(s.id));
        select(&mut next, kind, id);
        if replan {
            let (audio, subtitle) = plex_selection(&next);
            if let Err(cause) = self
                .persist_streams(audio, subtitle)
                .and_then(|()| self.replan(&next, self.quality, !restore_direct))
            {
                return Err(self.abandon_switch(cause));
            }
        }
        if kind == 2 && !hls {
            self.missing_audio = replan.then_some(id);
        }
        if !replan && self.pending_switch.is_none() {
            self.commit_streams(next);
        } else if self.player.as_ref().is_some_and(|p| p.ready()) {
            self.pending_switch = None;
            self.commit_reload(next)?;
        } else {
            // Keep the previous selection until the replacement stream plays.
            self.pending_switch = Some(next);
        }
        Ok(())
    }

    fn active_details(&self) -> &PlaybackDetails {
        self.pending_switch.as_ref().unwrap_or(&self.details)
    }

    // Restore the tracks of the surviving pipeline, even if still prerolling. A refusal leaves
    // the affected tracks unknown, so the next HLS plan reasserts them before it loads.
    fn abandon_switch(&mut self, cause: Error) -> Error {
        self.picking = false;
        let (audio, subtitle) = plex_selection(self.active_details());
        let plex = match self.persist_streams(audio, subtitle) {
            Ok(()) => PlexTracks::Committed,
            Err(_) => PlexTracks::Drifted,
        };
        let playback = if self.player.is_some() {
            TrackPlayback::Kept
        } else {
            TrackPlayback::Stopped
        };
        Error::TrackSwitch {
            cause: Box::new(cause),
            playback,
            plex,
        }
    }
    fn install(&mut self, session: Session, profile: bool, open: Option<Opening>) -> Result<()> {
        let catalog = session.launch_catalog()?;
        self.queue.clear();
        self.stop();
        if profile && self.persist_profile {
            session.persist()?;
        }
        self.cancel_download();
        downloads(&session, &self.send);
        (self.send)(Update::Library(Box::new(Installed::new(
            &session,
            catalog.clone(),
            open,
        ))));
        self.session = session;
        self.catalog = catalog;
        Ok(())
    }

    fn report(&mut self, stopped: bool) {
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
    /// Keeps Plex told that the channel is being watched, paused or not.
    fn report_channel(&self, tuned: &Tuned, state: TransportState) {
        let now = crate::net::now_ms();
        let program = crate::state::airing(&self.catalog.guide, &self.playing_key, now);
        let (time, duration) = program.map_or((0, 1), |program| {
            (
                now - program.starts_at_ms,
                program.ends_at_ms - program.starts_at_ms,
            )
        });
        let state = if state == TransportState::Paused {
            "paused"
        } else {
            "playing"
        };
        if let Err(error) = self.session.live_timeline(tuned, state, time, duration) {
            (self.send)(Update::Status(error.to_string()));
        }
    }
    /// Opens a channel that failed once more: one often plays the second time, once its tuner is
    /// ready. One lost again straight away is not coming back.
    fn retune(&mut self) -> bool {
        const AGAIN: Duration = Duration::from_secs(30);
        if self.tuned.is_none() || self.retuned.is_some_and(|at| at.elapsed() < AGAIN) {
            return false;
        }
        self.retuned = Some(Instant::now());
        let mut items = self.catalog.shelves.iter().flat_map(|shelf| &shelf.items);
        let channel = items.find(|item| item.key() == self.playing_key).cloned();
        channel.is_some_and(|channel| self.load(&channel, false).is_ok())
    }
    fn release_tuner(&mut self) {
        if let Some(tuned) = self.tuned.take()
            && let Err(error) = self.session.release(&tuned)
        {
            (self.send)(Update::Status(error.to_string()));
        }
    }
    fn stop(&mut self) {
        if let Err(error) = self.leave() {
            (self.send)(Update::Status(error.to_string()));
        }
        self.pending_switch = None;
        self.stop_transcode();
        if self.player.is_some() {
            self.report(true);
            self.player = None;
            (self.send)(Update::Stopped);
        }
        self.release_tuner();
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
    fn load(&mut self, item: &MediaItem, paused: bool) -> Result<()> {
        let result = self.open(item, paused);
        // A failure before the old player stopped leaves it, and its tuner, as they were.
        if result.is_err() && self.player.is_none() {
            self.release_tuner();
        }
        result
    }
    fn open(&mut self, item: &MediaItem, paused: bool) -> Result<()> {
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
        self.picking = false;
        self.server_tracks = ServerTracks::from_details(&details);
        self.details = details.clone();
        self.playing_key = item.key().to_owned();
        self.direct = video.then(|| url.clone());
        let url = if video {
            let local = self.session.endpoint.connection.local;
            let quality = self
                .picked_quality
                .unwrap_or_else(|| self.defaults.quality(local));
            let changed = self.select_starting_tracks();
            let wanted = self.details.clone();
            match self.plan(&wanted, quality, false) {
                Err(_) if changed || quality != Quality::Original => {
                    // The server cannot make it that way, so it plays as Plex has it.
                    self.details = details;
                    let plex = self.details.clone();
                    self.plan(&plex, Quality::Original, false)?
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
        let duration = media_item_duration_ms(item);
        let mut start = || -> Result<()> {
            if let Err(error) = player.load(url.as_str(), item.media_kind(), duration) {
                if !self.fallback {
                    return Err(error.into());
                }
                let hls = self.plan(&details, quality, true)?;
                player.load(hls.as_str(), item.media_kind(), duration)?;
            }
            if paused {
                player.pause()?;
            } else if self.room.is_none() && resume_ms(item) > 0 && resume_ms(item) < duration {
                player.seek_ms(resume_ms(item))?;
            }
            Ok(())
        };
        if let Err(error) = start() {
            self.stop_transcode();
            return Err(error);
        }
        self.finish = Finish::default();
        self.underway = false;
        (self.send)(Update::Details(details, surface));
        if video {
            (self.send)(Update::Setting(Setting::Quality(self.quality)));
        }
        self.show_queue();
        self.reset_rate = None;
        self.player = Some(player);
        self.playing = media_item_title(item);
        self.played = !paused;
        self.report(false);
        Ok(())
    }
    fn enter(&mut self, room: Room) -> Result<()> {
        // The room may be on a server that has not answered yet.
        while self.session.room_source(&room.source_uri).is_err()
            && let Ok((_, server)) = self.late.recv()
        {
            self.add_server(server);
        }
        let (index, key) = self.session.room_source(&room.source_uri)?;
        if self.session.servers[index].endpoint.machine_identifier
            != self.session.endpoint.machine_identifier
        {
            self.install(self.session.switched(index)?, false, None)?;
        }
        let item = self
            .catalog
            .shelves
            .iter()
            .flat_map(|s| &s.items)
            .find(|item| item.key() == key)
            .cloned()
            .map_or_else(|| self.session.library_item(key), Ok)?;
        if !matches!(item, MediaItem::Movie(_) | MediaItem::Tv(_)) {
            return Err(Error::Media);
        }
        let room = Syncplay::connect(&self.session, room)?;
        self.picked_quality = None;
        self.load(&item, true)?;
        self.room = Some(room);
        Ok(())
    }
    /// Handles an error from the room's socket. Returns whether the room is connecting again.
    fn room_failed(&mut self, error: Error) -> bool {
        // The socket is fine. One message is lost, not the room.
        if matches!(error, Error::Frame) {
            (self.send)(Update::Status(error.to_string()));
            return false;
        }
        // Try once on transport loss. A peer that repeatedly closes
        // during the handshake must not trap the worker in a retry loop.
        let error = if matches!(error, Error::Socket)
            && self
                .last_reconnect
                .is_none_or(|at| at.elapsed() >= Duration::from_secs(30))
        {
            self.last_reconnect = Some(Instant::now());
            match self.reconnect_room() {
                Ok(()) => return true,
                Err(error) => error,
            }
        } else {
            error
        };
        // Losing the transport is not a host request to delete the room.
        self.detach_room();
        self.stop();
        (self.send)(Update::Status(error.to_string()));
        false
    }
    fn reconnect_room(&mut self) -> Result<()> {
        let previous = self.room.as_ref().ok_or(Error::Socket)?;
        let mut connecting = previous.state.clone();
        // A room that is already playing keeps its player on screen, not its lobby.
        connecting.phase = if connecting.phase == crate::state::RoomPhase::Started {
            crate::state::RoomPhase::Reconnecting
        } else {
            crate::state::RoomPhase::Connecting
        };
        (self.send)(Update::Room(Box::new(connecting)));
        let room = self.session.join(&previous.state.room_id)?;
        if room_rating_key(&room.source_uri, &self.session.endpoint.machine_identifier)?
            != self.playing_key
        {
            return Err(Error::Media);
        }
        let mut fresh = Syncplay::connect(&self.session, room)?;
        if previous.state.phase == crate::state::RoomPhase::Started {
            fresh.state.phase = crate::state::RoomPhase::Reconnecting;
        }
        // Match the fresh machine's paused state until the first room replay.
        if let Some(player) = &mut self.player {
            player.pause()?;
            player.set_rate(1.0)?;
        }
        self.reset_rate = None;
        self.last_progress = None;
        self.room = Some(fresh);
        Ok(())
    }
    /// Runs one request off the worker, so a slow server never holds up playback or SyncPlay.
    /// Its answer is dropped if the view that asked has moved on.
    fn ask(
        &self,
        request: Weak<()>,
        ask: impl FnOnce(&Session, Weak<()>) -> Update + Send + 'static,
    ) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            if request.strong_count() > 0 {
                send(ask(&session, request));
            }
        });
    }
    /// Reads a list page by page until it ends, fails, or nobody is looking at it.
    fn page_through(
        send: &Notify,
        request: &Weak<()>,
        wrap: fn(Weak<()>, Result<Page>) -> Update,
        read: impl Fn(usize) -> Result<Page>,
    ) {
        let mut start = 0;
        while request.strong_count() > 0 {
            let page = read(start);
            let more = page.as_ref().is_ok_and(|page| {
                start += page.items.len();
                !page.items.is_empty() && start < page.total
            });
            send(wrap(request.clone(), page));
            if !more {
                break;
            }
        }
    }
    fn list(&self, request: Weak<()>, source: ListSource) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            let path = match source {
                ListSource::Path(path) => path,
                ListSource::Collection(key) => format!("/library/collections/{key}/children"),
                ListSource::Playlist(key) => format!("/playlists/{key}/items"),
            };
            Self::page_through(&send, &request, Update::List, |start| {
                session.list(&path, start)
            });
        });
    }
    fn grid(&self, request: Weak<()>, source: Arc<PinnedSource>, query: Option<LibraryQuery>) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            let section = &source.directory_id;
            let query = match query {
                Some(query) => query,
                None => {
                    // A server without `Meta` still lists its titles by name.
                    let meta = session.library_meta(section).unwrap_or_default();
                    let query = meta.default_query().unwrap_or_else(|| {
                        let number = crate::catalog::item_type(&source).unwrap_or(1);
                        LibraryQuery::new(number, None)
                    });
                    send(Update::Meta(request.clone(), meta));
                    query
                }
            };
            Self::page_through(&send, &request, Update::Grid, |start| {
                session.library_page(section, &query, start)
            });
        });
    }
    /// Asks every connected server at once. Each answers in its own time, and one that fails does
    /// not hide the others.
    fn search(&self, request: Weak<()>, query: String) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            thread::sleep(SEARCH_DELAY);
            if request.strong_count() == 0 {
                return;
            }
            thread::scope(|scope| {
                for (index, server) in session.servers.iter().enumerate() {
                    let (session, send, request, query) = (&session, &send, &request, &query);
                    scope.spawn(move || {
                        let found = session.switched(index).and_then(|s| s.search(query));
                        let machine = server.endpoint.machine_identifier.clone();
                        send(Update::Found(request.clone(), machine, found));
                    });
                }
            });
            send(Update::SearchDone(request));
        });
    }
    /// Loads images off the worker, a few at a time, until the server they are for is left. Each is
    /// shown as it arrives, so a slow one holds up no other.
    fn fetch_artwork(&self, request: Weak<()>, wanted: Vec<ArtRequest>) {
        let lanes = crate::net::PARALLEL_REQUESTS.min(wanted.len());
        let wanted = Arc::new(Mutex::new(wanted.into_iter()));
        for _ in 0..lanes {
            let (session, send) = (self.session.clone(), self.send.clone());
            let (request, wanted) = (request.clone(), wanted.clone());
            thread::spawn(move || {
                while request.strong_count() > 0 {
                    let Some(image) = wanted.lock().ok().and_then(|mut left| left.next()) else {
                        break;
                    };
                    let art = crate::artwork::fetch(&session, &[image]);
                    send(Update::Artwork(request.clone(), art));
                }
            });
        }
    }
    fn cancel_download(&mut self) {
        if let Some(cancel) = self.download.take() {
            cancel.store(true, std::sync::atomic::Ordering::Release);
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
            LibraryCommand::MovePlaylistItem(key, item, after) => {
                self.session
                    .move_playlist_item(&key, &item, after.as_deref())?;
                (self.send)(Update::PlaylistsChanged(String::new()));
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
                | Command::Art(..)
                | Command::Grid(..)
                | Command::FilterValues(..)
                | Command::HomeHubs(_)
                | Command::Recent
                | Command::Item(..)
                | Command::List(..)
                | Command::Guide(_)
                | Command::Xml(..)
                | Command::Tuners(..)
                | Command::Search(..)
                | Command::Profiles
                | Command::AutoPlay(_)
                | Command::Hold(_)
                | Command::Ready(_)
                | Command::Section(..)
                | Command::ServerLibraries(..)
                | Command::Watchlist(_)
        ) {
            (self.send)(Update::Status(String::new()));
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
            Command::Next => self.play_next()?,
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
            Command::Profile(id, pin) => {
                let (session, late) = self.session.connect_profile(&id, pin.as_deref())?;
                self.install(session, true, None)?;
                self.late = late;
            }
            // Home refreshes rooms on every visit, so a slow reply must not hold up playback.
            Command::Rooms(request) => {
                let session = self.session.clone();
                let send = self.send.clone();
                thread::spawn(move || send(Update::Rooms(request, session.rooms())));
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
            Command::Grid(request, source, query) => {
                if self.owns(&source) {
                    self.grid(request, source, query);
                }
            }
            Command::FilterValues(request, key) => self.ask(request, move |session, request| {
                let values = session.filter_values(&key);
                Update::FilterValues(request, key, values)
            }),
            Command::Recent => self.refresh_recent()?,
            Command::HomeHubs(request) => self.ask(request, |session, request| {
                Update::HomeHubs(request, session.home_hubs())
            }),
            Command::Item(request, key) => self.ask(request, move |session, request| {
                let page = session.item_page(&key).map(Box::new);
                Update::Item(request, key, page)
            }),
            // Get Info is complete without it, so a failure only leaves View XML out.
            Command::Xml(request, key) => {
                let (session, send) = (self.session.clone(), self.send.clone());
                thread::spawn(move || {
                    if let Ok(file) = session.xml(&key) {
                        send(Update::Xml(request, file));
                    }
                });
            }
            Command::List(request, source) => self.list(request, source),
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
                if self.syncing.as_ref().is_some_and(|t| !t.is_finished()) {
                    return Ok(());
                }
                let session = self.session.clone();
                let send = self.send.clone();
                self.syncing = Some(thread::spawn(move || {
                    for saved in rows {
                        if let Err(e) = saved.sync(&session) {
                            send(Update::Status(format!("Progress saved locally. {e}")));
                            break;
                        }
                        send(Update::Synced(saved));
                    }
                }));
            }
            Command::Download(item) => {
                use std::sync::atomic::{AtomicBool, Ordering};
                if self
                    .download
                    .as_ref()
                    .is_some_and(|cancel| !cancel.load(Ordering::Acquire))
                {
                    (self.send)(Update::Status("A download is already in progress.".into()));
                } else {
                    let send = self.send.clone();
                    let session = self.session.clone();
                    let scope = Scope::new(&session);
                    let cancel = Arc::new(AtomicBool::new(false));
                    self.download = Some(cancel.clone());
                    let title = media_item_title(&item);
                    send(Update::Progress(
                        scope.clone(),
                        title.clone(),
                        0,
                        cancel.clone(),
                    ));
                    thread::spawn(move || {
                        let mut last = 0;
                        let result =
                            crate::downloads::download_with_progress(&session, &item, |percent| {
                                if percent != last {
                                    last = percent;
                                    send(Update::Progress(
                                        scope.clone(),
                                        title.clone(),
                                        percent,
                                        cancel.clone(),
                                    ));
                                }
                                !cancel.load(Ordering::Acquire)
                            });
                        cancel.store(true, Ordering::Release);
                        send(Update::Downloaded(scope, result));
                    });
                }
            }
            Command::Section(source, kind, request) => {
                if !self.owns(&source) {
                    return Ok(());
                }
                let session = self.session.clone();
                let send = self.send.clone();
                thread::spawn(move || {
                    let key = &source.directory_id;
                    let publish = |content| send(Update::Section(request.clone(), content));
                    if request.strong_count() > 0 {
                        let hubs = or_empty(session.section_hubs(key, 12));
                        publish(SectionContent::Hubs(hubs));
                    }
                    if request.strong_count() > 0 {
                        let collections = or_empty(session.collections(key));
                        publish(SectionContent::Collections(collections));
                    }
                    if request.strong_count() > 0 {
                        let playlists = PlaylistType::for_kind(kind)
                            .map_or(Ok(vec![]), |kind| or_empty(session.playlists(kind)));
                        publish(SectionContent::Playlists(playlists));
                    }
                    if request.strong_count() > 0 {
                        let categories = or_empty(session.categories(key));
                        publish(SectionContent::Categories(categories));
                    }
                });
            }
            Command::Library(id, command) => {
                // Rating keys can name unrelated items after a profile or server switch.
                if id == self.catalog.id {
                    self.library_command(command)?;
                }
            }
            Command::Watchlist(request) => {
                let session = self.session.clone();
                let send = self.send.clone();
                let catalog = &self.catalog;
                let shelves = catalog.shelves.iter();
                let libraries: Vec<_> = shelves
                    .filter_map(|shelf| catalog.sections.get(&shelf.shelf_id).cloned())
                    .collect();
                thread::spawn(move || {
                    let watchlist = session.matched_watchlist(&libraries);
                    send(Update::Watchlist(request, watchlist));
                });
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
            // Only Leave Room ends a room. The UI docks the player instead of closing it.
            Command::Close if self.room.is_some() => {}
            Command::Close | Command::Leave => {
                self.queue.clear();
                self.stop();
                self.refresh_recent()?;
            }
            Command::Play(item) => {
                if self.room.is_some() {
                    if self.playing_key != item.key() {
                        return Err(Error::Media);
                    }
                    return self.handle(Command::Pause(false));
                }
                self.picked_quality = None;
                self.load_from(&item, VecDeque::new())?
            }
            Command::Create(item, users) => {
                if self.room.is_some() || !matches!(*item, MediaItem::Movie(_) | MediaItem::Tv(_)) {
                    return Err(Error::Media);
                }
                self.session.playback_url(&self.catalog, &item)?;
                let room = self
                    .session
                    .create(&media_item_title(&item), item.key(), &users)?;
                let id = room.id.clone();
                if let Err(error) = self.enter(room) {
                    if let Err(cleanup) = self.session.delete(&id) {
                        (self.send)(Update::Status(format!(
                            "Could not close the new room. {cleanup}"
                        )));
                    }
                    return Err(error);
                }
            }
            Command::Join(id) => {
                if self.room.is_none() {
                    let room = self.session.join(&id)?;
                    if let Err(error) = self.enter(room) {
                        self.session.leave(&id)?;
                        return Err(error);
                    }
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
                if let Some(room) = &self.room
                    && room.state.phase != crate::state::RoomPhase::Started
                    && !matches!(cmd, Command::Pause(true))
                    && (!matches!(cmd, Command::Pause(false)) || !room.state.can_start())
                {
                    return Err(Error::Lobby);
                }
                let tel = self.sample_player()?;
                if matches!(cmd, Command::Seek(_)) {
                    self.report_readiness(false);
                }
                // A jump to the end counts only once Plex has heard of somewhere before it.
                if matches!(cmd, Command::Seek(_)) && !self.underway && tel.position_ms > 0 {
                    self.report(false);
                }
                let player = self.player.as_mut().ok_or(Error::Media)?;
                if self.room.is_some() {
                    player.set_rate(1.0)?;
                }
                let (position, pause) = if let Command::Seek(target) = cmd {
                    let Some(position) = target.resolve(&tel) else {
                        return Ok(());
                    };
                    player.seek_ms(position)?;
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
                        player.play()?
                    }
                    (tel.position_ms, Some(pause))
                };
                self.report(false);
                if let Some(room) = &mut self.room {
                    room.control(position, pause)?;
                }
            }
            Command::Stop
            | Command::SignOut
            | Command::SignIn
            | Command::CancelSignIn
            | Command::TryAgain { .. }
            | Command::HoldReaching(_)
            | Command::OpenServer(_) => {}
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
    fn detach_room(&mut self) -> Option<WatchTogetherState> {
        let room = self.room.take()?;
        self.last_progress = None;
        (self.send)(Update::Room(Box::new(WatchTogetherState::empty("", &[]))));
        Some(room.state.clone())
    }

    fn leave(&mut self) -> Result<()> {
        let Some(room) = self.detach_room() else {
            return Ok(());
        };
        if room.is_host() && self.session.emulator_origin().is_none() {
            self.session.delete(&room.room_id)
        } else {
            self.session.leave(&room.room_id)
        }
    }
    fn room_mut(&mut self) -> Result<&mut Syncplay> {
        self.room.as_mut().ok_or(Error::Socket)
    }
}

#[cfg(test)]
#[path = "../tests/support/mod.rs"]
mod support;

#[cfg(test)]
mod tests {
    use super::*;

    use crate::playback::{MockVideoSurface, PlaybackError};
    impl LivePlayer for MockVideoSurface {
        fn sample(&mut self) -> std::result::Result<Option<u64>, PlaybackError> {
            Ok(Some(self.telemetry().position_ms))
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

    type TestResult<T = ()> = std::result::Result<T, Box<dyn std::error::Error>>;

    /// What the fixture PMS saw, how it answers the next part PUTs, and what the worker reported.
    struct Fixture {
        requests: Receiver<String>,
        puts: Sender<support::PutReply>,
        updates: Receiver<Update>,
    }

    fn with_direct_play(
        test: impl FnOnce(&mut Worker, &Receiver<String>) -> TestResult,
    ) -> TestResult {
        with_fixture(|worker, fixture| test(worker, &fixture.requests))
    }

    fn with_fixture(test: impl FnOnce(&mut Worker, &Fixture) -> TestResult) -> TestResult {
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
        let direct = worker.plan(&details, Quality::Original, false)?;
        let mut player = MockVideoSurface::new(16, 16)?;
        player.load(direct.as_str(), MediaKind::Movie, 120000)?;
        worker.player = Some(Box::new(player));
        let fixture = Fixture {
            requests,
            puts,
            updates,
        };
        let result = test(&mut worker, &fixture);
        worker.session.delete("room-1")?;
        server
            .join()
            .map_err(|_| "fixture thread")?
            .map_err(|e| e.to_string())?;
        result
    }

    #[test]
    fn titles_start_with_the_viewers_defaults_until_they_pick_tracks() -> TestResult {
        with_fixture(|worker, fx| {
            for (id, code) in [(5, "eng"), (6, "jpn"), (10, "eng")] {
                let stream = worker.details.streams.iter_mut().find(|s| s.id == id);
                stream.ok_or("missing stream")?.language_code = Some(code.into());
            }
            let plex = worker.details.clone();
            let playing = |worker: &Worker| {
                let subtitle = worker.details.selected(3).map(|s| s.id);
                (worker.details.effective_audio().map(|s| s.id), subtitle)
            };
            assert!(!worker.select_starting_tracks());
            worker.handle(Command::Defaults(
                Box::new(PlaybackDefaults {
                    audio: Some("en".into()),
                    ..Default::default()
                }),
                Box::default(),
            ))?;
            assert!(worker.select_starting_tracks());
            assert_eq!(playing(worker), (Some(5), None));
            // Direct play picks them out of the file, so Plex is not told.
            assert!(fx.requests.try_recv().is_err());

            // A pick is remembered, and wins from then on.
            while fx.updates.try_recv().is_ok() {}
            worker.handle(Command::Configure(Setting::Audio(2)))?;
            let picked = fx.updates.try_iter().find_map(|update| match update {
                Update::Picked(pick) => Some(pick),
                _ => None,
            });
            let picked = picked.ok_or("the pick was not remembered")?;
            assert!(picked.video.ends_with("/42"));
            assert_eq!((picked.audio, picked.subtitle), (Some(7), None));
            worker.details = plex.clone();
            assert!(worker.select_starting_tracks());
            assert_eq!(playing(worker), (Some(7), None));

            // Unless the file was replaced by one without that track.
            worker.details = plex;
            worker.details.streams.retain(|s| s.id != 7);
            assert!(worker.select_starting_tracks());
            assert_eq!(playing(worker), (Some(5), None));
            Ok(())
        })
    }

    #[test]
    fn a_pick_that_fails_is_not_remembered_and_a_picked_quality_is_kept() -> TestResult {
        with_fixture(|worker, fx| {
            assert!(
                worker
                    .handle(Command::Configure(Setting::Audio(9)))
                    .is_err()
            );
            assert!(!worker.picking);
            let mut updates = fx.updates.try_iter();
            assert!(!updates.any(|update| matches!(update, Update::Picked(_))));
            worker.handle(Command::Configure(Setting::Quality(Quality::P720)))?;
            assert_eq!(worker.picked_quality, Some(Quality::P720));
            Ok(())
        })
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
        // Every library is there to open, and only channels are listed before one is.
        assert_eq!(catalog.sections.len(), 4);
        assert!(catalog.shows.is_empty());
        for library in libraries {
            assert_eq!(library.items.is_empty(), library.kind != MediaKind::LiveTv);
        }
        let movie = &recent[0].items[0];
        assert!(crate::artwork::references(movie).thumb.is_some());
        let poster = installed
            .art
            .loaded(movie.key(), crate::artwork::ArtSlot::Tile);
        assert!(poster.is_none());
        commands.send(Command::Stop)?;
        worker.join().map_err(|_| "worker")??;
        client.connect_with_token("account")?.delete("room-1")?;
        server
            .join()
            .map_err(|_| "fixture thread")?
            .map_err(|e| e.to_string())?;
        Ok(())
    }

    #[test]
    fn a_channel_that_stops_hands_its_tuner_back() -> TestResult {
        with_fixture(|worker, fixture| {
            let mut items = worker.catalog.shelves.iter().flat_map(|shelf| &shelf.items);
            let channel = items.find(|item| item.key() == "305").cloned();
            let channel = channel.ok_or("no channel")?;
            let id = uuid::Uuid::new_v4();
            worker.tuned = worker.session.tune_channel(&worker.catalog, &channel, id)?;
            // The stream answers only to the name the channel was tuned with.
            let named = format!("X-Plex-Session-Identifier={id}");
            let stream = worker.tuned.as_ref().ok_or("not tuned")?.url.clone();
            assert!(stream.query().is_some_and(|query| query.contains(&named)));
            fixture.requests.try_iter().for_each(drop);
            worker.stop();
            let reports: Vec<_> = fixture
                .requests
                .try_iter()
                .filter(|request| request.starts_with("/:/timeline"))
                .collect();
            assert_eq!(reports.len(), 1, "{reports:?}");
            assert!(reports[0].contains("state=stopped") && reports[0].contains(&named));
            worker.stop();
            assert!(fixture.requests.try_iter().next().is_none());
            Ok(())
        })
    }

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

    /// An account with one empty server, except where `reply` answers a method and path itself.
    /// Serves until the process ends.
    fn plex(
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
        assert!(catalog.live_error.is_some_and(|e| e.contains("503")));
        assert!(catalog.recent_error.is_some_and(|e| e.contains("500")));
        Ok(())
    }

    #[test]
    fn a_frame_nobody_can_read_does_not_end_the_room() -> TestResult {
        with_fixture(|worker, fixture| {
            let room = worker.session.room("room-1")?;
            worker.room = Some(Syncplay::connect(&worker.session, room)?);
            assert!(!worker.room_failed(Error::Frame));
            assert!(worker.room.is_some());
            assert!(worker.player.is_some());
            let told = Error::Frame.to_string();
            let mut updates = fixture.updates.try_iter();
            assert!(updates.any(|u| matches!(u, Update::Status(status) if status == told)));
            Ok(())
        })
    }

    #[test]
    fn a_stuck_image_holds_up_no_other() -> TestResult {
        use std::io::{BufRead, BufReader, Write};
        with_fixture(|worker, fixture| {
            // Answers every image but the first one asked for, which stays open until the end.
            let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
            worker.session.endpoint.connection.uri = format!("http://{}", listener.local_addr()?);
            let mut png = std::io::Cursor::new(vec![]);
            image::DynamicImage::new_rgb8(2, 3).write_to(&mut png, image::ImageFormat::Png)?;
            let server = thread::spawn(move || -> std::io::Result<()> {
                let mut stuck = vec![];
                for _ in 0..9 {
                    let (mut stream, _) = listener.accept()?;
                    let mut lines = BufReader::new(stream.try_clone()?).lines();
                    let request = lines.next().transpose()?.unwrap_or_default();
                    while lines
                        .next()
                        .transpose()?
                        .is_some_and(|line| !line.is_empty())
                    {}
                    if request.contains("stuck") {
                        stuck.push(stream);
                        continue;
                    }
                    let body = png.get_ref();
                    write!(
                        stream,
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        body.len()
                    )?;
                    stream.write_all(body)?;
                }
                Ok(())
            });
            let image = |key: String| ArtRequest {
                path: format!("/{key}"),
                key,
                kind: MediaKind::Movie,
                slot: crate::artwork::ArtSlot::Tile,
                source: crate::artwork::ArtSource::Server,
            };
            let mut wanted = vec![image("stuck".into())];
            wanted.extend((0..8).map(|i| image(format!("poster-{i}"))));
            let request = Arc::new(());
            worker.fetch_artwork(Arc::downgrade(&request), wanted);
            // The server hangs up on the stuck one only after it has answered all the others.
            server.join().map_err(|_| "image server")??;
            let shown = ArtworkCache::default();
            let arrived = |i: i32| {
                let poster = shown.loaded(&format!("poster-{i}"), crate::artwork::ArtSlot::Tile);
                poster.is_some()
            };
            // The stuck one ends as an update without an image, in no particular place.
            while !(0..8).all(arrived) {
                if let Update::Artwork(_, art) =
                    fixture.updates.recv_timeout(Duration::from_secs(5))?
                {
                    shown.extend(art);
                }
            }
            Ok(())
        })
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

    #[test]
    fn a_room_waits_for_its_server_and_the_ui_hears_of_every_late_one() -> TestResult {
        with_fixture(|worker, fixture| {
            let late = |id: &str| {
                let mut server = worker.session.servers[0].clone();
                server.endpoint.machine_identifier = id.into();
                // Nothing listens here, so entering the room stops once its server is chosen.
                server.endpoint.connection.uri = "http://127.0.0.1:1".into();
                Some(server)
            };
            let (found, servers) = mpsc::channel();
            for answer in [(1, None), (2, late("cabin")), (3, late("lodge"))] {
                found.send(answer)?;
            }
            worker.late = servers;
            let room = |uri: &str| {
                serde_json::from_value::<Room>(serde_json::json!({
                    "id":"r", "title":"Late", "users":[], "sourceUri":uri
                }))
            };
            let error = worker.enter(room("server://cabin/library/metadata/9")?);
            assert!(matches!(error, Err(Error::Transport(_))));
            assert!(worker.session.server_index("cabin").is_some());
            assert!(worker.session.server_index("lodge").is_none());
            drop(found);
            let error = worker.enter(room("server://nowhere/library/metadata/9")?);
            assert!(matches!(error, Err(Error::Media)));
            let listed: Vec<_> = fixture
                .updates
                .try_iter()
                .filter_map(|update| match update {
                    Update::Server(server) => Some(server.machine_id),
                    _ => None,
                })
                .collect();
            assert_eq!(listed, ["cabin", "lodge"]);
            Ok(())
        })
    }

    #[test]
    fn room_reports_player_buffering_once_per_transition_and_connection() -> TestResult {
        use gstreamer::prelude::ElementExt;
        use serde_json::{Value, json};

        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let http = listener.try_clone()?;
        let server = thread::spawn(move || support::serve(http));
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let catalog = session.catalog()?;
        let rooms = [session.room("room-1")?, session.room("room-1")?];
        session.delete("room-1")?;
        server
            .join()
            .map_err(|_| "HTTP peer panicked")?
            .map_err(|e| e.to_string())?;

        let mut worker = Worker::new(session, catalog, Arc::new(|_| {}), false);
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("room.mp4");
        assert!(
            std::process::Command::new("ffmpeg")
                .args([
                    "-loglevel",
                    "error",
                    "-f",
                    "lavfi",
                    "-i",
                    "testsrc2=size=96x64",
                    "-c:v",
                    "libx264",
                    "-t",
                    "2"
                ])
                .arg(&path)
                .status()?
                .success()
        );
        let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
        let mut player = InWindowPlayer::new(rune::NativeSurface::new())?;
        let bus = player.playbin().bus().ok_or("missing playbin bus")?;
        player.load(url.as_str(), MediaKind::Movie, 2000)?;
        player.pause()?;
        let start = Instant::now();
        while !player.playback_ready() {
            assert!(
                start.elapsed() < Duration::from_secs(5),
                "preroll timed out"
            );
            player.tick(0)?;
            thread::sleep(Duration::from_millis(10));
        }
        worker.player = Some(Box::new(player));
        for room in rooms {
            let socket = listener.try_clone()?;
            let server = thread::spawn(move || {
                let (tcp, _) = socket.accept()?;
                tcp.set_read_timeout(Some(Duration::from_secs(3)))?;
                tungstenite::accept(tcp).map_err(std::io::Error::other)
            });
            worker.room = Some(Syncplay::connect(&worker.session, room)?);
            let mut peer = server.join().map_err(|_| "WebSocket peer panicked")??;
            worker.tick()?; // No readiness before Hello.
            let tel = worker.sample_player()?;
            assert!(!worker.local_playback_ready(&tel, Instant::now()));
            let hello = peer.read()?;
            peer.send(hello)?;
            worker.room_mut()?.poll()?;
            let mut read = || -> std::result::Result<Value, Box<dyn std::error::Error>> {
                Ok(serde_json::from_str(peer.read()?.to_text()?)?)
            };
            assert!(read()?["List"].is_object());
            assert!(read()?["Set"]["file"].is_object());
            assert!(read()?["Ping"].is_number());
            for (percent, ready) in [(100, true), (15, false), (100, true)] {
                bus.post(gstreamer::message::Buffering::new(percent))?;
                worker.tick()?;
                worker.tick()?;
                assert_eq!(read()?, json!({"Set":{"ready":{"isReady":ready}}}));
            }
            let mut playing = tel;
            playing.state = TransportState::Playing;
            let now = Instant::now();
            assert!(worker.local_playback_ready(&playing, now));
            let later = now + Duration::from_secs(2);
            assert!(!worker.local_playback_ready(&playing, later));
            playing.presented_frames += 1;
            assert!(worker.local_playback_ready(&playing, later));
        }
        Ok(())
    }

    #[test]
    fn invitation_selects_the_verified_source_server() -> TestResult {
        with_direct_play(|worker, _| {
            let mut other = worker.session.servers[0].clone();
            other.endpoint.machine_identifier = "other".into();
            worker.session.servers.push(other);
            let (index, key) = worker
                .session
                .room_source("server://other/library/metadata/101")?;
            assert_eq!(
                worker.session.switched(index)?.endpoint.machine_identifier,
                "other"
            );
            assert_eq!(key, "101");
            assert!(matches!(
                worker
                    .session
                    .room_source("server://unknown/library/metadata/101"),
                Err(Error::Media)
            ));
            Ok(())
        })
    }

    #[test]
    fn lowering_quality_persists_local_audio_and_subtitles_before_hls() -> TestResult {
        for (subtitle, query) in [
            (None, "audioStreamID=7"),
            (Some(1), "audioStreamID=7&subtitleStreamID=9"),
        ] {
            with_direct_play(|worker, requests| {
                worker.switch_track(Setting::Audio(2))?;
                if let Some(index) = subtitle {
                    worker.switch_track(Setting::Subtitle(Some(index)))?;
                }
                assert!(worker.transcode.is_none());
                assert!(requests.try_recv().is_err());

                worker.change_quality(Quality::P720, false)?;
                assert_eq!(
                    requests.try_recv()?,
                    format!("/library/parts/42?{query}&allParts=1")
                );
                let tel = worker.player.as_ref().ok_or("player")?.telemetry();
                let url = url::Url::parse(&tel.media_key)?;
                assert_eq!(url.path(), "/video/:/transcode/universal/start.m3u8");

                let session = worker.transcode.ok_or("missing HLS session")?;
                worker.change_quality(Quality::P480, false)?;
                assert_eq!(
                    requests.try_recv()?,
                    format!("/video/:/transcode/universal/stop?session={session}")
                );
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn disabling_burned_subtitles_at_original_stops_hls_and_restores_direct_play() -> TestResult {
        with_direct_play(|worker, requests| {
            worker.switch_track(Setting::Subtitle(Some(0)))?;
            let burn = worker.transcode.ok_or("missing burn session")?;
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=8&allParts=1"
            );

            worker.switch_track(Setting::Subtitle(None))?;
            worker.restore_tracks()?;
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(
                url::Url::parse(&tel.media_key)?.path(),
                "/library/parts/42/video.mp4"
            );
            assert!(worker.transcode.is_none());
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=0&allParts=1"
            );
            assert_eq!(
                requests.try_recv()?,
                format!("/video/:/transcode/universal/stop?session={burn}")
            );
            Ok(())
        })
    }

    #[test]
    fn failed_hls_track_switch_keeps_committed_tracks_and_reconciles_pms() -> TestResult {
        with_direct_play(|worker, requests| {
            worker.change_quality(Quality::P720, false)?;
            assert!(worker.transcode.is_some());
            assert!(requests.try_recv().is_err());

            let saved_direct = worker.direct.take();
            let Err(err) = worker.switch_track(Setting::Audio(2)) else {
                return Err("plan without direct stream should fail".into());
            };
            assert!(matches!(
                err,
                Error::TrackSwitch {
                    playback: TrackPlayback::Kept,
                    plex: PlexTracks::Committed,
                    ..
                }
            ));
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(audio(worker), Some(6));
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert!(worker.player.is_some());

            // Simulate a refused restore leaving PMS drifted, then verify the
            // next quality change reconciles PMS back to committed audio 6.
            worker.direct = saved_direct;
            worker.server_tracks = confirmed(7, None);
            let old_session = worker.transcode.ok_or("missing HLS session")?;
            worker.change_quality(Quality::P480, false)?;
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(
                requests.try_recv()?,
                format!("/video/:/transcode/universal/stop?session={old_session}")
            );
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert_eq!(audio(worker), Some(6));
            Ok(())
        })
    }

    fn confirmed(audio: u64, subtitle: Option<u64>) -> ServerTracks {
        ServerTracks {
            audio: ServerTrack::Confirmed(Some(audio)),
            subtitle: ServerTrack::Confirmed(subtitle),
        }
    }

    fn audio(worker: &Worker) -> Option<u64> {
        worker.details.effective_audio().map(|stream| stream.id)
    }

    fn stop_request(worker: &Worker) -> std::result::Result<String, &'static str> {
        let session = worker.transcode.ok_or("missing HLS session")?;
        Ok(format!(
            "/video/:/transcode/universal/stop?session={session}"
        ))
    }

    fn default_french_audio() -> serde_json::Value {
        serde_json::json!([
            {"id":5,"streamType":2,"language":"English"},
            {"id":6,"streamType":2,"language":"French","default":true}
        ])
    }

    #[test]
    fn direct_play_restores_default_french_audio_on_playbin() -> TestResult {
        use gstreamer::prelude::ObjectExt;

        let dir = tempfile::tempdir()?;
        let path = dir.path().join("bilingual.mp4");
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64"])
                .args(["-f", "lavfi", "-i", "sine=frequency=440"])
                .args(["-f", "lavfi", "-i", "sine=frequency=880"])
                .args(["-map", "0:v", "-map", "1:a", "-map", "2:a"])
                .args([
                    "-metadata:s:a:0",
                    "language=eng",
                    "-metadata:s:a:1",
                    "language=fra"
                ])
                .args(["-disposition:a:0", "0", "-disposition:a:1", "default"])
                .args(["-c:v", "libx264", "-c:a", "aac", "-t", "2"])
                .arg(&path)
                .status()?
                .success()
        );
        with_direct_play(|worker, requests| {
            worker.details.streams = serde_json::from_value(default_french_audio())?;
            worker.server_tracks = ServerTracks::from_details(&worker.details);
            let mut player = InWindowPlayer::new(rune::NativeSurface::new())?;
            let playbin = player.playbin();
            let sink = gstreamer::ElementFactory::make("fakesink")
                .property("sync", true)
                .build()?;
            playbin.set_property("audio-sink", &sink);
            let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
            player.load(url.as_str(), MediaKind::Movie, 2000)?;
            let start = Instant::now();
            while !player.ready() {
                assert!(
                    start.elapsed() < Duration::from_secs(6),
                    "audio preroll timed out"
                );
                thread::sleep(Duration::from_millis(10));
                player.tick(0)?;
            }
            assert_eq!(playbin.property::<i32>("n-audio"), 2);
            let wait_for_audio = |index| {
                let start = Instant::now();
                while playbin.property::<i32>("current-audio") != index
                    && start.elapsed() < Duration::from_secs(3)
                {
                    thread::sleep(Duration::from_millis(10));
                }
                assert_eq!(playbin.property::<i32>("current-audio"), index);
            };
            // Force a real switch even if the demuxer already honored the container default.
            player.configure(Setting::Audio(0))?;
            wait_for_audio(0);
            player.pause()?;
            worker.player = Some(Box::new(player));
            worker.restore_tracks()?;
            // playbin reports the new track once audio buffers flow again.
            worker.player.as_mut().ok_or("player")?.play()?;
            wait_for_audio(1);
            assert!(worker.transcode.is_none());
            assert!(requests.try_recv().is_err());
            Ok(())
        })
    }

    #[test]
    fn picker_direct_play_and_pms_recovery_use_the_same_audio() -> TestResult {
        let selected = serde_json::json!([
            {"id":5,"streamType":2,"default":true},{"id":6,"streamType":2,"selected":true}
        ]);
        let unflagged = serde_json::json!([{"id":5,"streamType":2},{"id":7,"streamType":2}]);
        for (streams, index, id, other) in [
            (selected, 1, 6, 5),
            (default_french_audio(), 1, 6, 5),
            (unflagged, 0, 5, 7),
        ] {
            with_fixture(|worker, fx| {
                worker.details.streams = serde_json::from_value(streams)?;
                worker.server_tracks = ServerTracks::from_details(&worker.details);
                let picker =
                    crate::state::Cinema::new(rune::NativeSurface::new(), worker.details.clone());
                assert_eq!(picker.audio, index);
                let configured = std::rc::Rc::new(std::cell::Cell::new(None));
                worker.player = Some(Box::new(AsyncPlayer {
                    surface: MockVideoSurface::new(16, 16)?,
                    preroll: std::rc::Rc::new(std::cell::Cell::new(Preroll::Ready)),
                    configured_audio: configured.clone(),
                }));
                worker.restore_tracks()?;
                assert_eq!(configured.get(), Some(index));
                assert!(worker.transcode.is_none());
                assert!(fx.requests.try_recv().is_err());

                worker.change_quality(Quality::P720, false)?;
                fx.puts.send(support::PutReply::Drop)?;
                assert!(matches!(
                    worker.switch_track(Setting::Audio(1 - index)),
                    Err(Error::TrackSwitch {
                        plex: PlexTracks::Committed,
                        ..
                    })
                ));
                assert_eq!(
                    fx.requests.try_recv()?,
                    format!("/library/parts/42?audioStreamID={other}&allParts=1")
                );
                assert_eq!(
                    fx.requests.try_recv()?,
                    format!("/library/parts/42?audioStreamID={id}&allParts=1")
                );
                assert_eq!(worker.server_tracks, confirmed(id, None));
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn default_audio_flag_wins_over_first_track_for_picker_and_recovery() -> TestResult {
        with_fixture(|worker, fx| {
            worker.details.streams = serde_json::from_value(serde_json::json!([
                {"id":5,"streamType":2},{"id":6,"streamType":2,"default":true},{"id":7,"streamType":2}
            ]))?;
            worker.server_tracks = ServerTracks::from_details(&worker.details);
            assert_eq!(worker.details.selected_index(2), Some(1));
            assert_eq!(worker.server_tracks, confirmed(6, None));
            worker.change_quality(Quality::P720, false)?;
            fx.puts.send(support::PutReply::Drop)?;
            assert!(matches!(
                worker.switch_track(Setting::Audio(2)),
                Err(Error::TrackSwitch {
                    plex: PlexTracks::Committed,
                    ..
                })
            ));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(worker.details.selected_index(2), Some(1));
            worker.switch_track(Setting::Audio(2))?;
            assert_eq!(worker.details.selected_index(2), Some(2));
            Ok(())
        })
    }

    #[test]
    fn ambiguous_audio_put_preserves_saved_external_subtitle_on_recovery() -> TestResult {
        with_fixture(|worker, fx| {
            select(&mut worker.details, 3, 10);
            worker.server_tracks = ServerTracks::from_details(&worker.details);
            worker.change_quality(Quality::P720, false)?;
            fx.puts.send(support::PutReply::Drop)?;
            assert!(matches!(
                worker.switch_track(Setting::Audio(2)),
                Err(Error::TrackSwitch {
                    plex: PlexTracks::Committed,
                    ..
                })
            ));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert!(fx.requests.try_recv().is_err());
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert_eq!(worker.details.selected(3).map(|s| s.id), Some(10));
            Ok(())
        })
    }

    #[test]
    fn dropped_audio_put_restores_the_first_track_without_selected_flags() -> TestResult {
        for refused in [false, true] {
            with_fixture(|worker, fx| {
                select(&mut worker.details, 2, 0);
                worker.server_tracks = ServerTracks::from_details(&worker.details);
                assert_eq!(worker.server_tracks, confirmed(5, None));
                assert_eq!(worker.details.selected_index(2), Some(0));
                worker.change_quality(Quality::P720, false)?;
                assert!(fx.requests.try_recv().is_err());
                fx.puts.send(support::PutReply::Drop)?;
                if refused {
                    fx.puts.send(support::PutReply::Refuse(503))?;
                }
                assert!(matches!(
                    worker.switch_track(Setting::Audio(2)),
                    Err(Error::TrackSwitch { .. })
                ));
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=7&allParts=1"
                );
                let restore = "/library/parts/42?audioStreamID=5&allParts=1";
                assert_eq!(fx.requests.try_recv()?, restore);
                assert_eq!(
                    worker.server_tracks,
                    if refused {
                        ServerTracks {
                            audio: ServerTrack::Unknown,
                            subtitle: ServerTrack::Confirmed(None),
                        }
                    } else {
                        confirmed(5, None)
                    }
                );

                let stop = stop_request(worker)?;
                worker.change_quality(Quality::P480, false)?;
                if refused {
                    assert_eq!(fx.requests.try_recv()?, restore);
                }
                assert_eq!(fx.requests.try_recv()?, stop);
                assert_eq!(worker.server_tracks, confirmed(5, None));
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn ambiguous_put_failure_reasserts_committed_tracks_before_next_transcode() -> TestResult {
        with_fixture(|worker, fx| {
            worker.change_quality(Quality::P1080, false)?;
            assert!(fx.requests.try_recv().is_err());

            // PMS applies audio 7 but the response is lost, then refuses the restore.
            fx.puts.send(support::PutReply::Drop)?;
            fx.puts.send(support::PutReply::Refuse(503))?;
            let Err(Error::TrackSwitch {
                cause,
                playback,
                plex,
            }) = worker.switch_track(Setting::Audio(2))
            else {
                return Err("an unacknowledged PUT should fail the switch".into());
            };
            assert!(matches!(*cause, Error::Transport(_)));
            assert_eq!((playback, plex), (TrackPlayback::Kept, PlexTracks::Drifted));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(
                worker.server_tracks,
                ServerTracks {
                    audio: ServerTrack::Unknown,
                    subtitle: ServerTrack::Confirmed(None)
                }
            );
            assert_eq!(audio(worker), Some(6));

            let stop = stop_request(worker)?;
            worker.change_quality(Quality::P720, false)?;
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(fx.requests.try_recv()?, stop);
            assert_eq!(worker.server_tracks, confirmed(6, None));

            let stop = stop_request(worker)?;
            worker.change_quality(Quality::P480, false)?;
            assert_eq!(fx.requests.try_recv()?, stop);
            assert!(fx.requests.try_recv().is_err());
            Ok(())
        })
    }

    #[test]
    fn refused_subtitle_restore_clears_the_burned_pick_before_next_transcode() -> TestResult {
        with_fixture(|worker, fx| {
            let saved_direct = worker.direct.take();
            fx.puts.send(support::PutReply::Apply)?;
            fx.puts.send(support::PutReply::Refuse(503))?;
            let Err(Error::TrackSwitch { playback, plex, .. }) =
                worker.switch_track(Setting::Subtitle(Some(0)))
            else {
                return Err("plan without direct stream should fail".into());
            };
            assert_eq!((playback, plex), (TrackPlayback::Kept, PlexTracks::Drifted));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=8&allParts=1"
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=0&allParts=1"
            );
            assert_eq!(
                worker.server_tracks,
                ServerTracks {
                    audio: ServerTrack::Confirmed(Some(6)),
                    subtitle: ServerTrack::Unknown
                }
            );
            assert!(worker.details.selected(3).is_none());

            worker.direct = saved_direct;
            worker.change_quality(Quality::P720, false)?;
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=0&allParts=1"
            );
            assert_eq!(worker.server_tracks, confirmed(6, None));

            let stop = stop_request(worker)?;
            worker.change_quality(Quality::P480, false)?;
            assert_eq!(fx.requests.try_recv()?, stop);
            assert!(fx.requests.try_recv().is_err());
            Ok(())
        })
    }

    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    enum Preroll {
        Ready,
        Loading,
        Fails,
        FailLoad,
    }

    /// Prerolls every load until the test resolves it, like the GStreamer player.
    struct AsyncPlayer {
        surface: MockVideoSurface,
        preroll: std::rc::Rc<std::cell::Cell<Preroll>>,
        configured_audio: std::rc::Rc<std::cell::Cell<Option<i32>>>,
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
        // GStreamer reports a failed manifest fetch or decode on the bus during preroll.
        fn tick(&mut self, delta_ms: u64) -> std::result::Result<(), PlaybackError> {
            if self.preroll.get() == Preroll::Fails {
                return Err(PlaybackError::Pipeline("decode this item"));
            }
            self.surface.tick(delta_ms)
        }
        fn telemetry(&self) -> PlaybackTelemetry {
            self.surface.telemetry()
        }
    }
    impl LivePlayer for AsyncPlayer {
        fn sample(&mut self) -> std::result::Result<Option<u64>, PlaybackError> {
            LivePlayer::sample(&mut self.surface)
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
            self.preroll.get() == Preroll::Ready
        }
    }

    fn async_transcode(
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

    /// Moves playback to a prerolled 720p transcode on an [`AsyncPlayer`], then
    /// switches to audio 7, which stays pending until the test resolves its preroll.
    fn pending_audio_switch(
        worker: &mut Worker,
        fx: &Fixture,
    ) -> std::result::Result<std::rc::Rc<std::cell::Cell<Preroll>>, Box<dyn std::error::Error>>
    {
        let preroll = async_transcode(worker, fx)?;
        let stop = stop_request(worker)?;
        worker.handle(Command::Configure(Setting::Audio(2)))?;
        assert_eq!(
            fx.requests.try_recv()?,
            "/library/parts/42?audioStreamID=7&allParts=1"
        );
        assert_eq!(fx.requests.try_recv()?, stop);
        worker.tick()?;
        assert_eq!(preroll.get(), Preroll::Loading);
        assert_eq!(audio(worker), Some(6));
        assert!(worker.pending_switch.is_some());
        assert!(
            !fx.updates
                .try_iter()
                .any(|update| matches!(update, Update::Setting(_)))
        );
        Ok(preroll)
    }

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

    #[test]
    fn subtitle_switch_during_audio_preroll_preserves_pending_audio_and_emits_both_settings()
    -> TestResult {
        for refused in [false, true] {
            with_fixture(|worker, fx| {
                let preroll = pending_audio_switch(worker, fx)?;
                let stop = stop_request(worker)?;
                if refused {
                    fx.puts.send(support::PutReply::Refuse(503))?;
                }
                let result = worker.handle(Command::Configure(Setting::Subtitle(Some(0))));
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=7&subtitleStreamID=8&allParts=1"
                );
                if refused {
                    assert!(matches!(
                        result,
                        Err(Error::TrackSwitch {
                            playback: TrackPlayback::Kept,
                            plex: PlexTracks::Committed,
                            ..
                        })
                    ));
                    assert_eq!(
                        fx.requests.try_recv()?,
                        "/library/parts/42?audioStreamID=7&subtitleStreamID=0&allParts=1"
                    );
                } else {
                    result?;
                    assert_eq!(fx.requests.try_recv()?, stop);
                }
                assert_eq!(audio(worker), Some(6));
                assert!(worker.details.selected(3).is_none());
                assert!(
                    !fx.updates
                        .try_iter()
                        .any(|u| matches!(u, Update::Setting(_)))
                );
                preroll.set(Preroll::Ready);
                worker.tick()?;
                let subtitle = (!refused).then_some(8);
                assert_eq!(audio(worker), Some(7));
                assert_eq!(worker.details.selected(3).map(|s| s.id), subtitle);
                assert_eq!(worker.server_tracks, confirmed(7, subtitle));
                let mut settings = fx
                    .updates
                    .try_iter()
                    .filter(|u| matches!(u, Update::Setting(_)));
                assert!(matches!(
                    settings.next(),
                    Some(Update::Setting(Setting::Audio(2)))
                ));
                if !refused {
                    assert!(matches!(
                        settings.next(),
                        Some(Update::Setting(Setting::Subtitle(Some(0))))
                    ));
                }
                assert!(settings.next().is_none());
                Ok(())
            })?;
        }
        Ok(())
    }

    /// The fixture's two films, the first with the only key its timeline accepts.
    fn films(worker: &Worker) -> std::result::Result<[MediaItem; 2], &'static str> {
        let shelves = worker.catalog.shelves.iter();
        let films: Vec<_> = shelves.flat_map(|s| s.items.clone()).take(2).collect();
        films
            .try_into()
            .map_err(|_| "the fixture catalog needs two titles")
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
            worker.load(&film, false)?;
            assert_eq!(level(worker), Some((30, true)));
            // The slider also moves while nothing plays here, as with a download.
            worker.stop();
            let (volume, muted) = (55, false);
            worker.handle(Command::Audio { volume, muted })?;
            worker.load(&film, false)?;
            assert_eq!(level(worker), Some((55, false)));
            Ok(())
        })
    }

    #[test]
    fn a_title_that_cannot_start_leaves_the_queue_alone() -> TestResult {
        with_fixture(|worker, _| {
            let [first, mut broken] = films(worker)?;
            if let MediaItem::Movie(movie) = &mut broken {
                movie.server_machine_id = "a server that is not connected".into();
            }
            worker.queue = [first.clone(), broken.clone()].into();
            let waiting = |worker: &Worker| -> Vec<String> {
                worker.queue.iter().map(|i| i.key().to_owned()).collect()
            };
            let before = waiting(worker);
            assert!(
                worker
                    .handle(Command::PlayQueued(1, before[1].clone()))
                    .is_err()
            );
            assert_eq!(waiting(worker), before);
            let play = Command::Play(Box::new(broken.clone()));
            assert!(worker.handle(play).is_err());
            assert_eq!(waiting(worker), before);
            worker.queue = [broken.clone(), first].into();
            assert!(worker.handle(Command::Next).is_err());
            assert_eq!(worker.queue.len(), 2);
            worker.queue.clear();
            worker.details.next = Some(Box::new(broken));
            assert!(worker.handle(Command::Next).is_err());
            assert!(worker.details.next.is_some());
            assert!(worker.player.is_some());
            Ok(())
        })
    }

    #[test]
    fn removing_a_queued_title_twice_keeps_the_one_after_it() -> TestResult {
        with_fixture(|worker, _| {
            let [first, second] = films(worker)?;
            worker.queue = [first.clone(), second.clone()].into();
            // Both clicks land before the first answer redraws the list.
            worker.handle(Command::Unqueue(0, first.key().into()))?;
            worker.handle(Command::Unqueue(0, first.key().into()))?;
            assert_eq!(worker.queue.len(), 1);
            assert_eq!(worker.queue[0].key(), second.key());
            // Nor does a late press play the title that moved up into its place.
            let late = Command::PlayQueued(0, first.key().into());
            assert!(worker.handle(late).is_err());
            assert_eq!(worker.queue.len(), 1);
            Ok(())
        })
    }

    #[test]
    fn a_poster_that_failed_is_asked_for_again_later() -> TestResult {
        use crate::artwork::{ArtSlot, ArtSource, RETRY_AFTER, fetch};
        with_fixture(|worker, _| {
            // The fixture refuses this one.
            let poster = ArtRequest {
                key: "102".into(),
                kind: MediaKind::Movie,
                slot: ArtSlot::Tile,
                path: "/thumb/1".into(),
                source: ArtSource::Server,
            };
            let cache = ArtworkCache::default();
            let now = Instant::now();
            assert!(cache.want_at(poster.clone(), now).is_none());
            cache.extend(fetch(&worker.session, &cache.take_wanted()));
            cache.want_at(poster.clone(), now + RETRY_AFTER / 2);
            assert_eq!(cache.take_wanted(), []);
            cache.want_at(poster.clone(), now + RETRY_AFTER * 2);
            assert_eq!(cache.take_wanted(), [poster]);
            Ok(())
        })
    }

    #[test]
    fn the_queue_keeps_its_order_and_gives_way_to_the_following_episode() -> TestResult {
        with_fixture(|worker, _fx| {
            let shelves = &worker.catalog.shelves;
            let titles: Vec<_> = shelves.iter().flat_map(|s| s.items.clone()).collect();
            let [first, second, ..] = &titles[..] else {
                return Err("the fixture catalog needs two titles".into());
            };
            let keys = |worker: &Worker| -> Vec<String> {
                worker.queue.iter().map(|i| i.key().to_owned()).collect()
            };
            let queue = |item: &MediaItem, end| Command::Queue(Box::new(item.clone()), end);
            worker.details.next = Some(Box::new(first.clone()));
            worker.handle(queue(first, QueueEnd::Last))?;
            worker.handle(queue(second, QueueEnd::Next))?;
            assert_eq!(keys(worker), [second.key(), first.key()]);
            assert!(
                worker
                    .handle(Command::PlayQueued(2, first.key().into()))
                    .is_err()
            );
            worker.handle(Command::Unqueue(0, second.key().into()))?;
            assert_eq!(keys(worker), [first.key()]);
            worker.handle(Command::Unqueue(0, first.key().into()))?;
            assert!(keys(worker).is_empty() && worker.details.next.is_some());
            Ok(())
        })
    }

    #[test]
    fn preroll_commit_preserves_up_next_dismissal() -> TestResult {
        with_fixture(|worker, fx| {
            let episode = worker.session.children("205")?.pop();
            let episode = episode.and_then(|item| item.playable("multiplex-local-pms"));
            worker.details.next = Some(Box::new(episode.ok_or("missing fixture episode")?));
            let preroll = pending_audio_switch(worker, fx)?;
            worker.handle(Command::Dismiss)?;
            assert!(worker.details.next.is_none());
            preroll.set(Preroll::Ready);
            worker.tick()?;
            assert_eq!(audio(worker), Some(7));
            assert!(worker.details.next.is_none());
            Ok(())
        })
    }

    #[test]
    fn refused_second_pick_restores_the_prerolling_audio_until_it_resolves() -> TestResult {
        for outcome in [Preroll::Ready, Preroll::Fails] {
            with_fixture(|worker, fx| {
                let preroll = pending_audio_switch(worker, fx)?;
                fx.puts.send(support::PutReply::Refuse(503))?;
                let Err(Error::TrackSwitch {
                    cause,
                    playback: TrackPlayback::Kept,
                    ..
                }) = worker.handle(Command::Configure(Setting::Audio(0)))
                else {
                    return Err("the second pick should fail without replacing audio 7".into());
                };
                assert!(matches!(*cause, Error::Status(_, 503)));
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=5&allParts=1"
                );
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=7&allParts=1"
                );
                assert_eq!(worker.server_tracks, confirmed(7, None));
                assert_eq!(audio(worker), Some(6));

                let stop = stop_request(worker)?;
                preroll.set(outcome);
                if outcome == Preroll::Ready {
                    worker.tick()?;
                    assert_eq!(audio(worker), Some(7));
                    assert_eq!(worker.server_tracks, confirmed(7, None));
                } else {
                    assert!(matches!(worker.tick(), Err(Error::TrackSwitch { .. })));
                    assert_eq!(fx.requests.try_recv()?, stop);
                    assert_eq!(
                        fx.requests.try_recv()?,
                        "/library/parts/42?audioStreamID=6&allParts=1"
                    );
                    assert_eq!(audio(worker), Some(6));
                    assert_eq!(worker.server_tracks, confirmed(6, None));
                }
                assert!(worker.pending_switch.is_none());
                assert!(fx.requests.try_recv().is_err());
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn local_subtitle_pick_supersedes_pending_off_on_return_to_direct_play() -> TestResult {
        with_fixture(|worker, fx| {
            worker.handle(Command::Configure(Setting::Subtitle(Some(0))))?;
            assert!(
                fx.updates
                    .try_iter()
                    .any(|u| matches!(u, Update::Setting(Setting::Subtitle(Some(0)))))
            );
            let preroll = std::rc::Rc::new(std::cell::Cell::new(Preroll::Ready));
            worker.player = Some(Box::new(AsyncPlayer {
                surface: MockVideoSurface::new(16, 16)?,
                preroll: preroll.clone(),
                configured_audio: Default::default(),
            }));
            worker.handle(Command::Configure(Setting::Subtitle(None)))?;
            assert!(worker.transcode.is_none());
            assert_eq!(preroll.get(), Preroll::Loading);
            worker.handle(Command::Configure(Setting::Subtitle(Some(1))))?;
            preroll.set(Preroll::Ready);
            worker.tick()?;
            assert_eq!(worker.details.selected(3).map(|s| s.id), Some(9));
            let mut settings = fx
                .updates
                .try_iter()
                .filter(|u| matches!(u, Update::Setting(_)));
            assert!(matches!(
                settings.next(),
                Some(Update::Setting(Setting::Subtitle(Some(1))))
            ));
            assert!(settings.next().is_none());
            Ok(())
        })
    }

    #[test]
    fn saved_sidecar_needs_no_clear_and_a_failed_reattach_keeps_new_audio() -> TestResult {
        with_fixture(|worker, fx| {
            select(&mut worker.details, 3, 10);
            worker.server_tracks = ServerTracks::from_details(&worker.details);
            worker.change_quality(Quality::P720, false)?;
            assert!(fx.requests.try_recv().is_err());
            assert!(matches!(
                worker.handle(Command::Configure(Setting::Audio(2))),
                Err(Error::Status(_, 404))
            ));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(audio(worker), Some(7));
            assert!(worker.details.selected(3).is_none());
            let mut settings = fx
                .updates
                .try_iter()
                .filter(|u| matches!(u, Update::Setting(_)));
            assert!(matches!(
                settings.next(),
                Some(Update::Setting(Setting::Audio(2)))
            ));
            assert!(matches!(
                settings.next(),
                Some(Update::Setting(Setting::Subtitle(None)))
            ));
            Ok(())
        })
    }

    #[test]
    fn missing_external_subtitle_keeps_the_direct_play_selection() -> TestResult {
        with_fixture(|worker, fx| {
            worker.handle(Command::Configure(Setting::Subtitle(Some(1))))?;
            assert!(
                fx.updates
                    .try_iter()
                    .any(|u| matches!(u, Update::Setting(Setting::Subtitle(Some(1)))))
            );
            assert!(matches!(
                worker.handle(Command::Configure(Setting::External(10))),
                Err(Error::Status(_, 404))
            ));
            assert_eq!(worker.details.selected(3).map(|s| s.id), Some(9));
            assert!(
                !fx.updates
                    .try_iter()
                    .any(|u| matches!(u, Update::Setting(_)))
            );
            Ok(())
        })
    }

    #[test]
    fn missing_external_subtitle_after_preroll_reports_off_and_keeps_playing() -> TestResult {
        with_fixture(|worker, fx| {
            let preroll = async_transcode(worker, fx)?;
            worker.handle(Command::Configure(Setting::Subtitle(Some(0))))?;
            preroll.set(Preroll::Ready);
            worker.tick()?;
            assert_eq!(worker.server_tracks, confirmed(6, Some(8)));
            worker.handle(Command::Configure(Setting::External(10)))?;
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert_eq!(preroll.get(), Preroll::Loading);
            assert_eq!(worker.details.selected(3).map(|stream| stream.id), Some(8));
            preroll.set(Preroll::Ready);
            worker.tick()?;
            assert!(worker.details.selected(3).is_none());
            assert!(worker.player.is_some());
            let updates: Vec<_> = fx.updates.try_iter().collect();
            assert!(
                !updates
                    .iter()
                    .any(|u| matches!(u, Update::Setting(Setting::External(_))))
            );
            assert!(
                updates
                    .iter()
                    .any(|u| matches!(u, Update::Setting(Setting::Subtitle(None))))
            );
            assert!(
                updates
                    .iter()
                    .any(|u| matches!(u, Update::Status(message) if message.contains("404")))
            );
            Ok(())
        })
    }

    #[test]
    fn async_track_switch_commits_once_the_stream_plays() -> TestResult {
        for quality in [None, Some(Quality::P480)] {
            with_fixture(|worker, fx| {
                let preroll = pending_audio_switch(worker, fx)?;
                if let Some(quality) = quality {
                    let stop = stop_request(worker)?;
                    worker.change_quality(quality, false)?;
                    assert_eq!(fx.requests.try_recv()?, stop);
                    assert_eq!(audio(worker), Some(6));
                }
                preroll.set(Preroll::Ready);
                worker.tick()?;
                assert_eq!(audio(worker), Some(7));
                assert!(worker.pending_switch.is_none());
                assert!(
                    fx.updates
                        .try_iter()
                        .any(|update| matches!(update, Update::Setting(Setting::Audio(2))))
                );
                assert_eq!(worker.server_tracks, confirmed(7, None));
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn failed_quality_load_during_audio_preroll_restores_committed_pms_audio() -> TestResult {
        with_fixture(|worker, fx| {
            let preroll = pending_audio_switch(worker, fx)?;
            let stop = stop_request(worker)?;
            preroll.set(Preroll::FailLoad);
            assert!(matches!(
                worker.change_quality(Quality::P480, false),
                Err(Error::TrackSwitch {
                    playback: TrackPlayback::Stopped,
                    plex: PlexTracks::Committed,
                    ..
                })
            ));
            assert_eq!(fx.requests.try_recv()?, stop);
            assert!(
                fx.requests
                    .try_recv()?
                    .starts_with("/video/:/transcode/universal/stop?session=")
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert!(fx.requests.try_recv().is_err());
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert!(worker.player.is_none());
            assert!(worker.pending_switch.is_none());
            Ok(())
        })
    }

    #[test]
    fn async_track_switch_failure_keeps_committed_tracks_and_restores_pms() -> TestResult {
        for (restore, expected_plex, expected_server) in [
            (
                support::PutReply::Apply,
                PlexTracks::Committed,
                confirmed(6, None),
            ),
            (
                support::PutReply::Refuse(503),
                PlexTracks::Drifted,
                ServerTracks {
                    audio: ServerTrack::Unknown,
                    subtitle: ServerTrack::Confirmed(None),
                },
            ),
        ] {
            with_fixture(|worker, fx| {
                let preroll = pending_audio_switch(worker, fx)?;
                let stop = stop_request(worker)?;
                fx.puts.send(restore)?;
                preroll.set(Preroll::Fails);
                let Err(Error::TrackSwitch {
                    cause,
                    playback,
                    plex,
                }) = worker.tick()
                else {
                    return Err("an async load failure should fail the pending switch".into());
                };
                assert!(matches!(
                    *cause,
                    Error::Playback(PlaybackError::Pipeline(_))
                ));
                assert_eq!((playback, plex), (TrackPlayback::Stopped, expected_plex));
                assert_eq!(fx.requests.try_recv()?, stop);
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=6&allParts=1"
                );
                assert_eq!(worker.server_tracks, expected_server);
                assert_eq!(audio(worker), Some(6));
                assert!(worker.player.is_none());
                assert!(worker.pending_switch.is_none());
                assert!(
                    !fx.updates
                        .try_iter()
                        .any(|update| matches!(update, Update::Setting(_)))
                );
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn missing_audio_and_transcoded_subtitles_replace_sessions_at_the_current_time()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let server = thread::spawn(move || support::serve(listener));
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let catalog = session.catalog()?;
        let mut worker = Worker::new(session, catalog, Arc::new(|_| {}), false);
        worker.playing_key = "101".into();
        worker.direct = Some(worker.session.stream("/library/parts/42/video.mp4")?);
        worker.details.part_id = Some(42);
        worker.details.streams = serde_json::from_value(serde_json::json!([
            {"id":7,"streamType":2},{"id":8,"streamType":3,"codec":"pgs"},
            {"id":9,"streamType":3,"codec":"srt","selected":true},
            {"id":10,"streamType":3,"codec":"ass","key":"/sidecar.ass"}
        ]))?;
        let details = worker.details.clone();
        assert_eq!(
            worker.plan(&details, Quality::Original, false)?.path(),
            "/library/parts/42/video.mp4"
        );
        worker.details.streams[2].selected = false;
        worker.details.streams[3].selected = true;
        let external = worker.session.hls(
            "101",
            Quality::P720,
            uuid::Uuid::new_v4(),
            Subtitles::for_details(&worker.details),
        )?;
        assert!(
            external
                .query_pairs()
                .any(|(k, v)| k == "subtitles" && v == "none")
        );
        worker.details.streams[3].selected = false;
        let mut player = MockVideoSurface::new(16, 16)?;
        player.load("101", MediaKind::Movie, 120000)?;
        player.pause()?;
        player.seek_ms(25000)?;
        player.set_rate(1.5)?;
        worker.player = Some(Box::new(player));
        worker.switch_track(Setting::Subtitle(Some(1)))?;
        assert!(worker.transcode.is_none());
        worker.change_quality(Quality::P720, false)?;
        worker.restore_tracks()?;
        worker.change_quality(Quality::Original, false)?;
        worker.switch_track(Setting::Subtitle(None))?;
        let mut previous = None;
        for (setting, copy) in [
            (Setting::Audio(0), "1"),
            (Setting::Subtitle(Some(0)), "0"),
            (Setting::Subtitle(Some(1)), "0"),
            (Setting::Subtitle(None), "1"),
        ] {
            worker.switch_track(setting)?;
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(
                (tel.state, tel.position_ms, tel.playback_rate),
                (TransportState::Paused, 25000, 1.5)
            );
            let url = url::Url::parse(&tel.media_key)?;
            let params: std::collections::HashMap<_, _> = url.query_pairs().collect();
            assert_eq!(params["directStream"], copy);
            assert_eq!(params["directPlay"], "0");
            if copy == "0" {
                assert_eq!(params["subtitles"], "burn");
                assert_eq!(params["subtitleSize"], "100");
                // The mock rejects text track zero, which burned HLS does not expose.
                worker.restore_tracks()?;
            } else {
                assert_eq!(params["subtitles"], "none");
            }
            assert_eq!(
                worker.transcode,
                Some(uuid::Uuid::parse_str(&params["session"])?)
            );
            assert_ne!(worker.transcode, previous);
            previous = worker.transcode;
        }
        worker.stop();
        assert!(worker.transcode.is_none());
        worker.session.delete("room-1")?;
        server
            .join()
            .map_err(|_| "fixture thread")?
            .map_err(|e| e.to_string())?;
        Ok(())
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
    #[test]
    fn only_room_nudges_are_clamped() -> Result<()> {
        let mut player = crate::playback::MockVideoSurface::new(16, 16)?;
        for (rate, expected) in [(0.5, 0.97), (2., 1.03)] {
            player.set_rate(rate)?;
            assert_eq!(player.telemetry().playback_rate, rate);
            correct(
                &mut player,
                &SyncplayAction::SoftNudge {
                    playback_rate: rate,
                    drift_ms: 100,
                },
            )?;
            assert_eq!(player.telemetry().playback_rate, expected);
        }
        Ok(())
    }
    #[test]
    fn nudge_deadlines_reject_invalid_rates_and_overflow() {
        let now = Instant::now();
        for rate in [
            1.0,
            1.0 + f64::EPSILON,
            0.0,
            -1.0,
            f64::NAN,
            f64::INFINITY,
            f64::NEG_INFINITY,
        ] {
            assert_eq!(nudge_deadline(now, 100, rate), None);
        }
        assert_eq!(nudge_deadline(now, i64::MIN, 1.00001), None);
        for (drift, rate) in [(200, 1.015), (-200, 0.985)] {
            assert_eq!(
                nudge_deadline(now, drift, rate),
                now.checked_add(Duration::from_nanos(13_333_333_333))
            );
        }
    }
}
