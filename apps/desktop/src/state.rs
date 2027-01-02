//! Desktop application state driven by `mpx-core-rs` and `mpx-protocol`.
use crate::{
    catalog::{Hub, Playlist, PlaylistType, WatchlistItem},
    in_window::LivePlayer,
    live::{Command, Controller},
    metadata::Metadata,
    net::{Account, Client, PinnedSource, Profile},
    playback::{
        MockVideoSurface, PlaybackBackend, PlaybackError, PlaybackTelemetry, TransportState,
    },
    playback_defaults::PlaybackSetting,
    prefs::Prefs,
    reach::Reaching,
    servers::Server,
};
use mpx_protocol::{LibraryShelf, MediaItem, MediaKind};
use rune::TextEdit;
use std::{
    cell::Cell,
    collections::HashMap,
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
    },
};

mod appearance;
mod browse;
mod demo;
mod downloads;
mod keys;
mod live_now;
mod pages;
mod photo;
mod player;
mod room;
mod search;
mod sidebar;
mod sign_in;
pub(crate) mod spot;
mod title;
mod titles;
mod updates;
pub use appearance::{AddTheme, ThemeSearch};
pub use browse::{Choice, HomeRow, LibraryView};
use demo::demo_shelves;
use downloads::LocalPlayback;
pub use downloads::{Downloads, Failed, Transfer};
pub use keys::FocusTarget;
pub(crate) use live_now::{LiveNow, airing};
pub use pages::{ItemView, Listing, Load, Page};
pub(crate) use photo::PhotoView;
pub(crate) use player::Cinema;
use player::HOLD_RATE;
pub(crate) use player::PlaysLater;
pub use player::{PlayerPane, SKIP_MS, TransportControl};
pub(crate) use room::InviteTo;
pub use room::{Connection, RoomPhase, WatchTogetherState};
pub use search::{Action, Found, Group, Hit, Palette, Row};
pub use sidebar::SidebarPage;
use sidebar::library_rank;
pub(crate) use sign_in::PIN_LENGTH;
pub use sign_in::{Browser, SignIn};

/// Hours across the Live TV guide.
pub const GUIDE_HOURS: u64 = 4;

/// Longest text a dialog field takes.
const MAX_INPUT: usize = 255;

/// View of one library, picked in the header as on Web.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash)]
pub enum LibraryPivot {
    #[default]
    Recommended,
    Library,
    Collections,
    Playlists,
    Categories,
}

impl LibraryPivot {
    pub const ALL: [Self; 5] = [
        Self::Recommended,
        Self::Library,
        Self::Collections,
        Self::Playlists,
        Self::Categories,
    ];

    #[must_use]
    pub const fn label(self) -> &'static str {
        match self {
            Self::Recommended => "Recommended",
            Self::Library => "Library",
            Self::Collections => "Collections",
            Self::Playlists => "Playlists",
            Self::Categories => "Categories",
        }
    }
}

/// Top-level destination. Pages open on top of one, and return to it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Screen {
    Home,
    Library(LibraryTab),
    /// The Watch Together lobby, or the rooms to join while in none.
    Rooms,
    Settings,
}

/// What [`Screen::Library`] shows. `Catalog` shows the shelf at `selection.0`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LibraryTab {
    Catalog,
    Downloads,
}

enum Mode {
    Demo,
    Starting(Client, Option<String>),
    Online(Controller),
    SignedOut(Client),
    Snapshot,
    Offline,
}

/// A menu attached to the control that opened it, named by that control's key.
#[derive(Clone)]
pub(crate) enum Menu {
    /// Everything that can be done with a title.
    Item {
        anchor: String,
        item: Box<Metadata>,
    },
    /// Pin or unpin one library in the sidebar.
    Library {
        anchor: String,
        source: Arc<PinnedSource>,
    },
    User(AccountPane),
    Type,
    /// Filters, with the list that is open beside them.
    Filter(Option<String>),
    Sort,
    /// The choices of one setting on the Playback page.
    Playback(PlaybackSetting),
    Player(PlayerPane),
    /// Who is in the room, over the video.
    Room,
}

/// What the account menu shows: all of it, or one of its lists.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum AccountPane {
    Root,
    Profiles,
    Servers,
}

/// The pages of Settings, in the order they are listed.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum SettingsPage {
    #[default]
    Appearance,
    Playback,
    Account,
}

impl SettingsPage {
    pub const ALL: [Self; 3] = [Self::Appearance, Self::Playback, Self::Account];

    pub const fn label(self) -> &'static str {
        match self {
            Self::Appearance => "Appearance",
            Self::Playback => "Playback",
            Self::Account => "Account",
        }
    }
}

#[derive(Default)]
pub(crate) enum Panel {
    #[default]
    Closed,
    Menu(Menu),
    Search(Box<Palette>),
    Downloads,
    /// The account's servers, while the wanted one does not answer.
    Servers,
    /// The account's Plex Home profiles, while its server does not answer.
    Profiles,
    /// A protected Plex Home profile, waiting for its PIN.
    ProfilePin {
        profile: Profile,
        pin: TextEdit,
    },
    JoinRoom(TextEdit),
    AddToPlaylist {
        key: String,
        title: String,
        kind: PlaylistType,
        name: TextEdit,
        /// `None` while the server lists them.
        lists: Option<Vec<Playlist>>,
    },
    ConfirmDelete(Playlist),
    Watchlist(WatchlistItem),
    Friends {
        /// `None` while Plex lists them.
        users: Option<Vec<crate::net::User>>,
        selected: std::collections::BTreeSet<u64>,
        to: InviteTo,
    },
    /// Media, file and stream details of a title, by rating key, with the lists that are unfolded.
    Info(String, std::collections::BTreeSet<&'static str>),
    /// Whether to sign out.
    SignOut,
    AddTheme(Box<AddTheme>),
    RemoveTheme(crate::themes::Theme),
}

/// The raw Plex XML Get Info can open. The file is private, and deleted when this is dropped.
#[derive(Default)]
pub(crate) struct InfoXml {
    /// Held while the answer is still wanted.
    request: Arc<()>,
    file: Option<tempfile::NamedTempFile>,
    /// Whether it was asked for before it was here.
    is_wanted: bool,
}

impl InfoXml {
    pub(crate) const fn is_wanted(&self) -> bool {
        self.is_wanted
    }
    /// Shows the file in whatever the system reads XML with.
    fn open(&self) -> std::io::Result<()> {
        let Some(file) = &self.file else {
            return Ok(());
        };
        let opener = if cfg!(target_os = "macos") {
            "open"
        } else if cfg!(windows) {
            "explorer"
        } else {
            "xdg-open"
        };
        let mut child = std::process::Command::new(opener)
            .arg(file.path())
            .spawn()?;
        // Reaped off the UI thread; the opener may stay for as long as the viewer reads.
        std::thread::spawn(move || child.wait());
        Ok(())
    }
}

/// Desktop application state and Rune input routing.
pub struct DesktopState {
    mode: Mode,
    local: Option<Box<LocalPlayback>>,
    pub downloads: Downloads,
    wake: Option<rune::Waker>,
    mcp: Option<crate::mcp::Control>,
    pub(crate) panel: Panel,
    pub(crate) overlays: crate::overlays::Overlays,
    pub(crate) cinema: Cinema,
    shows: HashMap<String, Vec<crate::catalog::Show>>,
    sections: HashMap<String, Arc<PinnedSource>>,
    catalog_id: uuid::Uuid,
    /// Alive while the connected server's catalog is. Requests hold it weakly, so an answer from a
    /// server that was left is dropped.
    catalog_request: Arc<()>,
    pub(crate) library: LibraryView,
    /// Where the viewer was in titles that the server has not heard of yet.
    unsent_places: Arc<crate::places::Places>,
    /// Whether the account menu that is open lists profiles and servers. What arrives meanwhile is in it
    /// the next time.
    pub(crate) account_lists: (bool, bool),
    /// Libraries that were open before, by section.
    libraries_before: HashMap<String, LibraryView>,
    /// Whether the grid took the place of another one, and is to be looked at from its top.
    is_grid_new: bool,
    /// A title, or the list on screen, that is to play once it is here.
    plays_when_here: Option<PlaysLater>,
    /// The server's own Home rows.
    pub(crate) hubs: Vec<Hub>,
    hubs_request: Arc<()>,
    /// The rows of Home as they stand on screen, top to bottom.
    home_order: Vec<String>,
    /// Rows that the server has no more, and that only stand for who looks at them.
    hubs_gone: Vec<String>,
    spots: spot::Spots,
    /// How far down Home is scrolled.
    pub(crate) home_scroll: Cell<f32>,
    /// The height of the window, as the view last saw it.
    pub(crate) window_height: Cell<f32>,
    /// Pages open on top of the screen, the visible one last.
    pages: Vec<Page>,
    /// Titles opened, prefetched or asked about on this server, by rating key.
    item_views: HashMap<String, ItemView>,
    /// Whether the last read of Live TV or Continue Watching failed, so what is missing may exist.
    pub(crate) live_unread: bool,
    recent_unread: bool,
    /// The guide request in flight or last answered, and when it was sent.
    guide_read: Option<(Arc<()>, std::time::Instant)>,
    /// This server's copies of Watchlist titles, by Watchlist id.
    watchlist_titles: HashMap<String, Metadata>,
    watchlist_request: Arc<()>,
    /// Whether it is still to be read for the first time.
    pub(crate) watchlist_unread: bool,
    /// Why it could not be read, with nothing of it from before.
    pub(crate) watchlist_failure: Option<String>,
    pub(crate) watchlist: Vec<WatchlistItem>,
    /// The title that friends are picked for once it is read in full.
    together_with: Option<String>,
    /// Alive while the songs of an artist are wanted.
    songs_request: Arc<()>,
    /// The photo in the whole window, and the ones to turn to.
    pub(crate) photo: Option<PhotoView>,
    /// The account's pins on every server, in Plex order.
    pinned_sources: Vec<PinnedSource>,
    /// Whether a pin change was saved since the catalog loaded, making `pinned_sources` newer
    /// than what a server switch already in flight has read.
    pins_edited: bool,
    pub(crate) pending_pin: Option<Arc<PinnedSource>>,
    pending_room: Option<String>,
    /// `None` once a library is installed.
    pub sign_in: Option<SignIn>,
    /// Whether someone just signed in in the browser, and the window is to come back in front.
    comes_back: bool,
    pub(crate) invitations: Option<Vec<crate::net::Room>>,
    pub(crate) invitation_cursor: usize,
    /// Every verified server, owned first, with its libraries for the More page.
    pub servers: Vec<Server>,
    servers_request: Arc<()>,
    /// Plex account the servers and pins belong to.
    pub(crate) account: Option<Account>,
    /// Profile pictures of friends by account, once they are asked for. Rooms name no pictures.
    faces: Option<HashMap<u64, String>>,
    /// Plex Home profiles, listed in the user menu when there is more than one.
    pub(crate) profiles: Vec<Profile>,
    pub prefs: Prefs,
    prefs_store: Option<crate::prefs::Store>,
    theme_work: Option<std::sync::mpsc::Receiver<appearance::ThemeWork>>,
    /// Set while the device has no network.
    network: Option<Arc<AtomicBool>>,
    /// Whether the window is in front, as the view last saw it.
    pub(crate) window_focused: std::cell::Cell<bool>,
    /// The server does not answer any more, though its library is open.
    pub(crate) gone: Option<Box<Reaching>>,
    /// Whether the tries to reach the server are held.
    holds_reaching: bool,
    /// Whether the network was down and the window in front, a moment ago.
    seen_around: (bool, bool),
    /// Title whose link was just copied, until its page closes.
    pub(crate) shared_key: Option<String>,
    /// The Plex XML of the title Get Info shows, once it arrives. A new request drops the last.
    pub(crate) info_xml: InfoXml,
    /// Library on another server being opened, until that server connects or fails.
    opening: Option<Arc<PinnedSource>>,
    /// Title that was asked to play, until it does or cannot.
    pub(crate) starting: Option<String>,
    /// Channel being tuned, which can take over ten seconds, until it plays or fails.
    pub(crate) tuning: Option<String>,
    /// Index of the connected server in `servers`. Names are not unique, so never match on them.
    pub(crate) active_server: Option<usize>,
    /// Machine identifier of the connected server.
    machine_id: Option<String>,
    rooms_request: Arc<()>,
    /// Room being joined, until the lobby opens or the join fails.
    joining: Option<String>,
    /// Whether a new room is being created, until its lobby opens or creation fails.
    creating_room: bool,
    pub(crate) watched: std::collections::HashSet<String>,
    /// The name the window was last given.
    window_title: String,
    pub status: String,
    pub server_name: Option<String>,
    pub user_name: Option<String>,
    pub guide: Vec<mpx_protocol::EpgAiring>,
    pub selection: (usize, usize),
    pub player: Option<(String, PlaybackTelemetry)>,
    /// The player was closed while its Watch Together room stays open. The library shows again,
    /// with the room beside it and the transport docked below.
    docked: bool,
    /// Whether the worker was last told that the player of a room is on screen.
    told_watching: bool,
    pub volume: u8,
    pub muted: bool,
    pub shelves: Vec<LibraryShelf>,
    pub room: WatchTogetherState,
    pub video: MockVideoSurface,
    pub focus: FocusTarget,
    /// Whether the focus ring is drawn. Off at launch; the first arrow or Tab key turns it on,
    /// so pointer users never see a ring the keyboard did not put there.
    pub focus_visible: bool,
    /// Shelves that are libraries. Continue Watching, when there is one, follows them.
    library_shelf_count: usize,
    pub library_pivot: LibraryPivot,
    /// Which rows are scrolled to an end, by the row's key.
    pub(crate) rail_ends: HashMap<String, RailEnds>,
    /// Tiles across the grid on screen, for moving through it by key.
    pub(crate) grid_columns: Cell<usize>,
    /// From the top of one row of that grid to the next.
    pub(crate) grid_pitch: Cell<f32>,
    pub screen: Screen,
    pub settings_page: SettingsPage,
    pub sidebar_collapsed: bool,
    pub sidebar_page: SidebarPage,
    pub show_transport_overlay: bool,
    pub active_title: String,
    pub active_kind: MediaKind,
    pub key_events_handled: u64,
    /// Server artwork and procedural fallbacks for hero backdrops and shelf tiles.
    pub art: crate::artwork::ArtworkCache,
}

impl DesktopState {
    /// Builds the seeded Multiplex desktop state spanning all 5 media kinds + Watch Together room.
    pub fn new() -> Result<Self, PlaybackError> {
        let shelves = demo_shelves();
        let video = MockVideoSurface::new(320, 180)?;
        let room = WatchTogetherState::demo();
        Ok(Self {
            mode: Mode::Demo,
            local: None,
            downloads: Downloads::default(),
            mcp: None,
            wake: None,
            panel: Panel::Closed,
            overlays: Default::default(),
            cinema: Cinema::default(),
            shows: HashMap::new(),
            sections: HashMap::new(),
            catalog_id: uuid::Uuid::nil(),
            catalog_request: Arc::new(()),
            library: LibraryView::empty(),
            unsent_places: Arc::default(),
            account_lists: (false, false),
            libraries_before: HashMap::new(),
            is_grid_new: false,
            plays_when_here: None,
            hubs: vec![],
            hubs_request: Arc::new(()),
            home_order: vec![],
            hubs_gone: vec![],
            spots: Default::default(),
            home_scroll: Cell::new(0.0),
            window_height: Cell::new(0.0),
            pages: vec![],
            item_views: HashMap::new(),
            live_unread: false,
            recent_unread: false,
            guide_read: None,
            watchlist_titles: HashMap::new(),
            watchlist_request: Arc::new(()),
            watchlist_unread: false,
            watchlist_failure: None,
            watchlist: vec![],
            together_with: None,
            songs_request: Arc::new(()),
            photo: None,
            pinned_sources: vec![],
            pins_edited: false,
            pending_pin: None,
            pending_room: None,
            sign_in: None,
            comes_back: false,
            invitations: None,
            invitation_cursor: 0,
            servers: vec![],
            servers_request: Arc::new(()),
            account: None,
            faces: None,
            profiles: vec![],
            prefs: Prefs::default(),
            prefs_store: None,
            theme_work: None,
            network: None,
            window_focused: std::cell::Cell::new(true),
            gone: None,
            holds_reaching: false,
            seen_around: (false, true),
            shared_key: None,
            info_xml: InfoXml::default(),
            opening: None,
            starting: None,
            tuning: None,
            active_server: None,
            machine_id: None,
            rooms_request: Arc::new(()),
            joining: None,
            creating_room: false,
            watched: Default::default(),
            window_title: String::new(),
            status: String::new(),
            server_name: None,
            user_name: None,
            guide: vec![],
            selection: (0, 0),
            player: None,
            docked: false,
            told_watching: false,
            volume: video.volume,
            muted: video.muted,
            shelves,
            room,
            video,
            focus: FocusTarget::HeroCta,
            focus_visible: false,
            library_shelf_count: 0,
            library_pivot: LibraryPivot::default(),
            rail_ends: HashMap::new(),
            grid_columns: Cell::new(1),
            grid_pitch: Cell::new(0.0),
            screen: Screen::Home,
            sidebar_collapsed: false,
            settings_page: SettingsPage::default(),
            sidebar_page: SidebarPage::Main,
            show_transport_overlay: true,
            active_title: String::from("Blade Runner 2049"),
            active_kind: MediaKind::Movie,
            key_events_handled: 0,
            art: crate::artwork::ArtworkCache::default(),
        })
    }

    /// Creates a seeded state suitable for `AppSpec::init` (falls back to minimal 16x16 only if
    /// default dimensions ever fail, which cannot happen for 320x180).
    #[must_use]
    pub fn demo() -> Self {
        match Self::new() {
            Ok(state) => state,
            Err(_) => {
                // 320x180 is guaranteed valid non-zero even dimensions; fallback keeps init infallible.
                unreachable!("320x180 MockVideoSurface dimensions are statically valid")
            }
        }
    }

    pub fn interactive(client: Client) -> Self {
        Self::interactive_with_token(client, None)
    }

    pub fn interactive_with_token(client: Client, token: Option<String>) -> Self {
        let mut state = Self::demo();
        // A login that cannot be read is the worker's to report.
        let saved = client.credentials.as_ref();
        let is_signed_in =
            token.is_some() || saved.is_some_and(|saved| !matches!(saved.token(), Ok(None)));
        state.watchlist_unread = true;
        state.sign_in = Some(if is_signed_in {
            SignIn::Reaching(Box::new(Reaching::first(None, None)))
        } else {
            SignIn::Welcome
        });
        if let Some(store) = &client.credentials {
            state.load_prefs(crate::prefs::Store::new(store.dir()));
        }
        state.mode = Mode::Starting(client, token);
        state.shelves.clear();
        state.room = WatchTogetherState::empty("", &[]);
        state.active_title = "Multiplex".into();
        state.show_transport_overlay = false;
        state
    }

    pub fn join_on_launch(&mut self, url: &str) -> crate::net::Result<()> {
        self.pending_room = Some(crate::net::room_url_id(url)?);
        Ok(())
    }

    pub fn offline(path: &std::path::Path) -> crate::net::Result<Self> {
        let (title, url) = crate::downloads::open(path)?;
        let mut state = Self::demo();
        state.room = WatchTogetherState::empty("", &[]);
        state.shelves.clear();
        state.active_title = title.clone();
        state.mode = Mode::Offline;
        state.start_local(title, url, None)?;
        Ok(state)
    }
    pub(crate) fn is_offline(&self) -> bool {
        self.local.is_some() || matches!(self.mode, Mode::Offline)
    }
    pub fn enable_mcp(&mut self, port: u16) -> std::io::Result<()> {
        self.mcp = Some(crate::mcp::Control::bind(port)?);
        Ok(())
    }
    pub(crate) fn setup(&mut self, wake: rune::Waker) {
        if let Some(control) = &mut self.mcp {
            control.start(wake.clone());
        }
        self.wake = Some(wake.clone());
        self.network = Some(crate::network::watch(wake.clone()));
        if self.is_offline() {
            self.cinema.surface.set_waker(wake.clone());
        }
        if let Mode::Starting(client, token) = &mut self.mode {
            self.mode = Mode::Online(Controller::start(client.clone(), token.take(), wake));
            self.draw_what_was_kept();
        }
    }

    /// Has the first frame show the library as it was last time, without a skeleton before it. It is on
    /// disk, so it is there before a window is.
    fn draw_what_was_kept(&mut self) {
        /// A skeleton sooner is better than an empty screen for longer.
        const LIMIT: std::time::Duration = std::time::Duration::from_millis(400);
        if self.reaching().is_some()
            && let Mode::Online(controller) = &self.mode
        {
            controller.wait_to_draw(LIMIT);
            self.poll_live();
        }
    }

    pub(crate) fn is_network_down(&self) -> bool {
        self.network
            .as_ref()
            .is_some_and(|down| down.load(Ordering::Acquire))
    }

    /// What Play starts: the open title's target, else the selected tile, or the demo title.
    #[must_use]
    pub fn featured_item(&self) -> Option<&MediaItem> {
        if let Some(view) = self.open_item() {
            return view.page.target.as_deref();
        }
        if self.is_live() {
            let (tab, index) = self.selection;
            return self.shelves.get(tab).and_then(|s| s.items.get(index));
        }
        let mut items = self.shelves.iter().flat_map(|s| s.items.iter());
        items
            .clone()
            .find(|item| media_item_title(item) == self.active_title)
            .or_else(|| items.next())
    }
    /// Whether a worker is there to answer requests.
    fn is_online(&self) -> bool {
        matches!(self.mode, Mode::Online(_))
    }

    /// Starts the worker of a client that was signed out, which gets the next sign-in ready.
    fn restart_worker(&mut self) {
        if let (Mode::SignedOut(client), Some(wake)) = (&self.mode, &self.wake) {
            self.mode = Mode::Online(Controller::start(client.clone(), None, wake.clone()));
        }
    }

    /// Render downloaded playback without opening a file or a native pipeline in headless mode.
    pub fn hydrate_offline_player(&mut self, title: String, telemetry: PlaybackTelemetry) {
        self.mode = Mode::Offline;
        self.show_transport_overlay = true;
        self.player = Some((title, telemetry));
    }

    pub(crate) fn send(&mut self, cmd: Command) {
        if matches!(cmd, Command::Close) && self.local.as_ref().is_some_and(|l| l.saved.is_some()) {
            self.close_local();
            return;
        }
        // The next stream plays at the level set on a download.
        if self.local.is_some()
            && self.server_name.is_some()
            && let Command::Audio { volume, muted } = cmd
        {
            self.send_online(Command::Audio { volume, muted });
        }
        if let Some(local) = &mut self.local {
            let player = &mut local.player;
            let t = player.telemetry();
            let result = match cmd {
                Command::Toggle if t.state == TransportState::Playing => player.pause(),
                Command::Toggle if t.state == TransportState::Idle => {
                    player.seek_ms(0).and_then(|()| player.play())
                }
                Command::Toggle => player.play(),
                Command::Close => player.pause(),
                Command::Seek(target) => target.resolve(&t).map_or(Ok(()), |to| player.seek_ms(to)),
                Command::Audio { volume, muted } => player.volume(volume, muted),
                Command::Configure(setting) => player.configure(setting).map(|()| {
                    self.cinema.apply_setting(setting);
                }),
                Command::Hold(true) => {
                    local.held_rate = Some(t.playback_rate);
                    player.set_rate(HOLD_RATE)
                }
                Command::Hold(false) => match local.held_rate.take() {
                    Some(rate) => player.set_rate(rate),
                    None => Ok(()),
                },
                _ => {
                    self.status = "This action needs a Plex connection.".into();
                    return;
                }
            };
            if let Err(e) = result {
                self.status = e.to_string();
            }
            if let Some((_, tel)) = &mut self.player {
                *tel = player.telemetry();
            }
            if let Err(e) = local.checkpoint() {
                self.status = e.to_string();
            }
            return;
        }
        if let Command::Download(item) = &cmd {
            self.open_downloads();
            if self.downloads.rows.iter().any(|s| s.key == item.key()) {
                return;
            }
        }
        self.send_online(cmd);
    }
    /// Opens Get Info, and reads the title's XML so View XML can open it at once.
    pub(crate) fn show_info(&mut self, key: String) {
        self.info_xml = InfoXml::default();
        let request = Arc::downgrade(&self.info_xml.request);
        self.send_online(Command::Xml(request, key.clone()));
        self.panel = Panel::Info(key, Default::default());
    }
    /// Opens or folds one list of tracks in Get Info.
    pub(crate) fn fold_info(&mut self, kind: &'static str) {
        if let Panel::Info(_, open) = &mut self.panel
            && !open.remove(kind)
        {
            open.insert(kind);
        }
    }

    /// Opens the XML, or has it open once it is here.
    pub(crate) fn view_xml(&mut self) {
        self.info_xml.is_wanted = self.info_xml.file.is_none();
        if self.info_xml.open().is_err() {
            self.status = "Could not open the XML: this system has no app set for XML files. Set a default one and try again.".into();
        }
    }

    fn xml_arrived(&mut self, file: crate::net::Result<tempfile::NamedTempFile>) {
        let is_wanted = std::mem::take(&mut self.info_xml.is_wanted);
        match file {
            Ok(file) => {
                self.info_xml.file = Some(file);
                if is_wanted {
                    self.view_xml();
                }
            }
            // It is asked for again with the next Get Info.
            Err(error) if is_wanted => self.status = format!("The XML did not come. {error}"),
            Err(_) => {}
        }
    }

    fn send_online(&mut self, cmd: Command) {
        if let Mode::Online(controller) = &self.mode
            && controller.commands.send(cmd).is_err()
        {
            self.status = "Plex disconnected. Restart to sign in again.".into();
        }
    }
    /// Selects a shelf, and with it the library the Library screen shows.
    pub fn browse(&mut self, tab: usize, index: usize) {
        let Some(shelf) = self.shelves.get(tab) else {
            return;
        };
        self.selection = (tab, index);
        self.active_kind = shelf.kind;
        if !self.is_live() {
            return;
        }
        self.panel = Panel::Closed;
        self.pages.clear();
        self.focus = FocusTarget::HeroCta;
        self.active_title = match (self.shelf_shows(tab).get(index), shelf.items.get(index)) {
            (Some(show), _) => show.title.clone(),
            (None, Some(item)) => media_item_title(item),
            (None, None) => shelf.title.clone(),
        };
    }

    pub(crate) fn shelf_shows(&self, index: usize) -> &[crate::catalog::Show] {
        self.shelves
            .get(index)
            .and_then(|s| self.shows.get(&s.shelf_id))
            .map_or(&[], Vec::as_slice)
    }

    pub(crate) fn show_position(&self, key: &str) -> Option<(usize, usize)> {
        (0..self.shelves.len()).find_map(|i| {
            self.shelf_shows(i)
                .iter()
                .position(|show| show.key == key)
                .map(|j| (i, j))
        })
    }

    pub fn open_home(&mut self) {
        self.screen = Screen::Home;
        self.sidebar_page = SidebarPage::Main;
        self.put_library_aside();
        self.panel = Panel::Closed;
        self.pages.clear();
        self.drop_gone_hubs();
        self.home_order.clear();
        self.home_scroll.set(0.0);
        self.settle_home();
        self.focus = FocusTarget::HeroCta;
        if !self.in_room() {
            self.refresh_rooms();
        }
        // This read waits its turn on the worker, so it must not hold up a player.
        if self.recent_unread && self.player.is_none() {
            self.send_online(Command::Recent);
        }
        self.load_hubs();
    }

    /// Library destination on `shelf`, the current library shelf, or the first one available.
    pub fn open_library(&mut self, shelf: Option<usize>) {
        let tabs = self.library_shelves();
        let current = Some(self.selection.0).filter(|i| tabs.contains(i));
        match shelf
            .filter(|i| tabs.contains(i))
            .or(current)
            .or(tabs.first().copied())
        {
            Some(tab) => {
                let reopened = self.screen == Screen::Library(LibraryTab::Catalog)
                    && self.library.index == Some(tab);
                self.screen = Screen::Library(LibraryTab::Catalog);
                self.browse(tab, 0);
                if !reopened {
                    self.library_pivot = LibraryPivot::default();
                    self.load_library();
                }
            }
            None => self.screen = Screen::Library(LibraryTab::Downloads),
        }
        self.panel = Panel::Closed;
        self.pages.clear();
        self.refresh_guide();
    }

    /// Closes the open menu or dialog, one level at a time.
    pub(crate) fn dismiss_panel(&mut self) {
        self.panel = match std::mem::take(&mut self.panel) {
            Panel::Menu(Menu::Player(pane))
                if !matches!(pane, PlayerPane::Root | PlayerPane::Queue) =>
            {
                Panel::Menu(Menu::Player(PlayerPane::Root))
            }
            Panel::Menu(Menu::User(AccountPane::Profiles | AccountPane::Servers)) => {
                Panel::Menu(Menu::User(AccountPane::Root))
            }
            // Files being read would otherwise finish out of sight.
            Panel::AddTheme(dialog) if dialog.adding.is_some() => Panel::AddTheme(dialog),
            _ => Panel::Closed,
        };
    }

    /// Notes where a row is scrolled to. Returns whether that reached or left an end.
    pub(crate) fn rail_scrolled(&mut self, row: &str, offset: f32, max: f32) -> bool {
        let ends = RailEnds {
            start: offset <= 1.0,
            end: offset >= max - 1.0,
        };
        self.row_scrolled(row, offset);
        let last = self.rail_ends.insert(row.to_owned(), ends);
        last.unwrap_or_default() != ends
    }
}

/// Whether a row of tiles is scrolled all the way to either side. One not measured yet is at its
/// start.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) struct RailEnds {
    pub start: bool,
    pub end: bool,
}

impl Default for RailEnds {
    fn default() -> Self {
        Self {
            start: true,
            end: false,
        }
    }
}

/// Human-readable display title for any [`MediaItem`].
#[must_use]
pub fn media_item_title(item: &MediaItem) -> String {
    match item {
        MediaItem::Movie(m) => m.title.clone(),
        MediaItem::Tv(ep) => format!(
            "{} {}",
            ep.series_title,
            crate::view::episode_code(ep.season_index, ep.episode_index)
        ),
        MediaItem::LiveTv(ch) => format!("{} {}", ch.number, ch.call_sign),
        MediaItem::Music(tr) => tr.title.clone(),
        MediaItem::Photo(ph) => ph.title.clone(),
    }
}

/// Duration in milliseconds for transport timeline display.
#[must_use]
pub fn media_item_duration_ms(item: &MediaItem) -> u64 {
    match item {
        MediaItem::Movie(m) => m.duration_ms,
        MediaItem::Tv(ep) => ep.duration_ms,
        // A channel has no length. Its guide says when each program ends.
        MediaItem::LiveTv(_) => 0,
        MediaItem::Music(tr) => tr.duration_ms,
        MediaItem::Photo(_) => 10_000,
    }
}

/// Short uppercase media kind badge label.
#[must_use]
pub const fn media_kind_badge(kind: MediaKind) -> &'static str {
    match kind {
        MediaKind::Movie => "Movie",
        MediaKind::Tv => "TV",
        MediaKind::LiveTv => "Live TV",
        MediaKind::Music => "Music",
        MediaKind::Photo => "Photo",
    }
}

#[cfg(test)]
mod tests;
