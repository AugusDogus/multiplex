//! Desktop application state driven by `mpx-core-rs` and `mpx-protocol`.

use crate::playback_defaults::PlaybackSetting;
use crate::{
    artwork::{ArtRequest, ArtSlot, ArtSource},
    catalog::{Catalog, Hub, PlaybackDetails, Playlist, PlaylistType, WatchlistItem},
    downloads::{Saved, Scope},
    in_window::{InWindowPlayer, LivePlayer, Setting},
    live::{Command, Controller, Installed, LibraryCommand, Update},
    metadata::Metadata,
    net::{Account, Client, PinnedSource, Profile},
    playback::PlaybackTelemetry,
    prefs::Prefs,
    reach::Reaching,
    servers::{Libraries, Server, ServerLibrary, SidebarPin},
};
use mpx_core_rs::{LobbyMachine, SyncplayEvent, SyncplayMachine, SyncplayOutcome};
use mpx_protocol::{
    ArtworkRef, AudioCodec, ClientCapabilities, DriftConfig, LibraryShelf, LiveTvChannel,
    LobbyStartPolicy, MediaItem, MediaKind, MovieItem, MusicTrack, Participant, PhotoItem,
    TierProfile, TvEpisode,
};
use rune::{Key, TextEdit, Tx};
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
mod live_now;
mod pages;
mod search;
pub(crate) use live_now::{LiveNow, airing};

pub use appearance::{AddTheme, ThemeSearch};
pub use browse::{HomeRow, LibraryView};
pub use pages::{ItemView, Listing, Load, Page};
pub use search::{Action, Found, Group, Hit, Palette, Row};

use crate::playback::{
    MockVideoSurface, PlaybackBackend, PlaybackError, SeekTarget, TransportState,
};

/// How far the skip buttons, arrow keys and scrubber steps move, shared with Web.
pub const SKIP_MS: i64 = 10_000;

/// Hours across the Live TV guide.
pub const GUIDE_HOURS: u64 = 4;

/// Rune's name for the window it opens first.
const MAIN_WINDOW: &str = "main";

/// Longest text a dialog field takes.
const MAX_INPUT: usize = 255;

/// What the sign-in screen shows while no library is installed.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum SignIn {
    /// Signed in, with a saved login or an approved PIN, but the server has not answered yet.
    Reaching(Box<Reaching>),
    /// Signed out. The browser opens only from a press.
    Welcome,
    /// Pressed. The page at this address opens on the next frame, or once Plex has one.
    Opening(Option<String>),
    /// Waiting for someone to sign in on Plex's page.
    InBrowser { address: String, browser: Browser },
    /// The page that was open is no good any more.
    Expired,
}

/// Whether the system took the address of Plex's sign-in page.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Browser {
    Opened,
    Refused,
}

/// View of one library, picked in the header as on Web.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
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

/// Focusable controls in the bottom Transport overlay.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TransportControl {
    PlayPause,
    SeekBack,
    SeekForward,
    ToggleMute,
    ToggleRoom,
}

impl TransportControl {
    pub const ALL: [Self; 5] = [
        Self::SeekBack,
        Self::PlayPause,
        Self::SeekForward,
        Self::ToggleMute,
        Self::ToggleRoom,
    ];

    #[must_use]
    pub const fn key(self) -> &'static str {
        match self {
            Self::PlayPause => "transport-play-pause",
            Self::SeekBack => "transport-seek-back",
            Self::SeekForward => "transport-seek-forward",
            Self::ToggleMute => "transport-mute",
            Self::ToggleRoom => "transport-toggle-room",
        }
    }

    #[must_use]
    pub const fn label(self) -> &'static str {
        match self {
            Self::PlayPause => "Play or Pause",
            Self::SeekBack => "Skip back 10 seconds",
            Self::SeekForward => "Skip forward 10 seconds",
            Self::ToggleMute => "Mute or Unmute",
            Self::ToggleRoom => "Toggle Watch Together Room",
        }
    }
}

/// Discriminated focus target across Multiplex desktop regions.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FocusTarget {
    HeroCta,
    ShelfTile { shelf_idx: usize, tile_idx: usize },
    Transport(TransportControl),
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

/// Active sidebar view: primary pinned navigation (`Main`) or all libraries & servers (`All`).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub enum SidebarPage {
    #[default]
    Main,
    All,
}

/// Library tab order shared with the mobile and Web clients.
const LIBRARY_ORDER: [MediaKind; 5] = [
    MediaKind::Movie,
    MediaKind::Tv,
    MediaKind::Music,
    MediaKind::LiveTv,
    MediaKind::Photo,
];

fn library_rank(kind: MediaKind) -> Option<usize> {
    LIBRARY_ORDER.iter().position(|k| *k == kind)
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RoomPhase {
    Offline,
    Connecting,
    Reconnecting,
    Lobby,
    Started,
}

/// Live Watch Together session state backed by `mpx-core-rs` state machines.
#[derive(Clone)]
pub struct WatchTogetherState {
    pub phase: RoomPhase,
    pub room_id: String,
    pub room_title: String,
    pub participants: Vec<Participant>,
    pub syncplay: SyncplayMachine,
    pub lobby: LobbyMachine,
    /// Plex user id of this desktop's seat, used for host-only controls.
    pub local_user_id: u64,
    pub last_drift_ms: i64,
    pub clock_ms: u64,
}

impl WatchTogetherState {
    #[must_use]
    pub fn demo() -> Self {
        let participants = vec![
            Participant {
                plex_user_id: 1001,
                display_name: String::from("Augie"),
                device_id: String::from("rune-desktop-linux"),
                is_host: true,
                is_present: true,
                is_ready: true,
                capabilities: ClientCapabilities {
                    tier: TierProfile::Tier1,
                    ..ClientCapabilities::default()
                },
                reported_position_ms: 1_845_000,
                paused: false,
            },
            Participant {
                plex_user_id: 1002,
                display_name: String::from("Maya"),
                device_id: String::from("apple-tv-4k"),
                is_host: false,
                is_present: true,
                is_ready: true,
                capabilities: ClientCapabilities {
                    tier: TierProfile::Tier2,
                    ..ClientCapabilities::default()
                },
                reported_position_ms: 1_845_014,
                paused: false,
            },
            Participant {
                plex_user_id: 1003,
                display_name: String::from("Kenji"),
                device_id: String::from("gc-livingroom"),
                is_host: false,
                is_present: true,
                is_ready: true,
                capabilities: ClientCapabilities {
                    can_create_room: false,
                    can_host_control: false,
                    supports_episode_rotation: true,
                    tier: TierProfile::Tier4,
                },
                reported_position_ms: 1_844_992,
                paused: false,
            },
        ];

        let mut lobby = LobbyMachine::new(
            LobbyStartPolicy::AllInvitedPresent,
            1001,
            [1001, 1002, 1003],
        );
        lobby.set_presence(1001, true, 10_000);
        lobby.set_presence(1002, true, 10_400);
        lobby.set_presence(1003, true, 10_800);

        let syncplay = SyncplayMachine::new(
            "rune-desktop-linux",
            12,
            false,
            1_845_000,
            12_000,
            DriftConfig::default(),
        );

        Self {
            phase: RoomPhase::Started,
            room_id: String::from("wt-multiplex-cinema-01"),
            room_title: String::from("Friday Night Cinema"),
            participants,
            syncplay,
            lobby,
            local_user_id: 1001,
            last_drift_ms: 14,
            clock_ms: 12_000,
        }
    }

    pub fn is_host(&self) -> bool {
        self.participants
            .iter()
            .any(|p| p.is_host && p.plex_user_id == self.local_user_id)
    }

    /// The host may start once everyone who came can play. Someone invited who never joins does
    /// not hold up the rest; they can still join later.
    pub fn can_start(&self) -> bool {
        self.phase == RoomPhase::Lobby
            && self.is_host()
            && self
                .participants
                .iter()
                .filter(|p| p.is_present || p.plex_user_id == self.local_user_id)
                .all(|p| p.is_ready)
    }

    pub fn sync_status(&self) -> &'static str {
        match self.phase {
            RoomPhase::Offline => "Offline",
            RoomPhase::Connecting | RoomPhase::Reconnecting => "Connecting",
            _ if self.syncplay.authority() == mpx_core_rs::Authority::Claimed => "Syncing",
            _ if self.syncplay.snapshot().paused => "Paused",
            _ if self.last_drift_ms.unsigned_abs() > DriftConfig::default().soft_threshold_ms => {
                "Syncing"
            }
            _ => "In sync",
        }
    }

    /// Applies a local play/pause toggle through [`SyncplayMachine`].
    pub fn toggle_play_pause(&mut self, position_ms: u64) -> SyncplayOutcome {
        self.clock_ms = self.clock_ms.saturating_add(100);
        let paused = self.syncplay.snapshot().paused;
        let event = if paused {
            SyncplayEvent::LocalPlay {
                now_ms: self.clock_ms,
                position_ms,
            }
        } else {
            SyncplayEvent::LocalPause {
                now_ms: self.clock_ms,
                position_ms,
            }
        };
        self.syncplay.apply(event)
    }

    /// Applies a local seek through [`SyncplayMachine`].
    pub fn local_seek(&mut self, position_ms: u64) -> SyncplayOutcome {
        self.clock_ms = self.clock_ms.saturating_add(100);
        self.syncplay.apply(SyncplayEvent::LocalSeek {
            now_ms: self.clock_ms,
            position_ms,
        })
    }
}

enum Mode {
    Demo,
    Starting(Client, Option<String>),
    Online(Controller),
    SignedOut(Client),
    Snapshot,
    Offline,
}

/// Who a Watch Together invitation is for.
pub(crate) enum InviteTo {
    /// A new room for this title.
    NewRoom(Box<MediaItem>),
    /// The room already open.
    OpenRoom,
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
    User,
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

/// The pages of Settings, in the order they are listed.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum SettingsPage {
    #[default]
    Appearance,
    Playback,
}

impl SettingsPage {
    pub const ALL: [Self; 2] = [Self::Appearance, Self::Playback];

    pub const fn label(self) -> &'static str {
        match self {
            Self::Appearance => "Appearance",
            Self::Playback => "Playback",
        }
    }
}

/// One pane of the player's settings menu.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PlayerPane {
    Root,
    Quality,
    Speed,
    Audio,
    Subtitles,
    /// What plays next, from a button of its own.
    Queue,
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
    /// Media, file and stream details of a title, by rating key.
    Info(String),
    AddTheme(Box<AddTheme>),
    RemoveTheme(crate::themes::Theme),
}
#[derive(Default)]
pub(crate) struct Cinema {
    pub surface: rune::NativeSurface,
    revision: u64,
    pub details: PlaybackDetails,
    pub audio: i32,
    pub subtitle: Option<i32>,
    pub quality: crate::quality::Quality,
    pub external: Option<u64>,
    pub caption: Option<String>,
    /// What the viewer queued. It plays before the following episode, whatever Auto Play says.
    pub queue: Vec<MediaItem>,
    /// Whether the video is being held to play at double speed.
    pub holding: bool,
    /// When the open channel's stream began, once it shows a picture.
    live_since_ms: Option<u64>,
    activity: Option<std::time::Instant>,
}

impl Cinema {
    /// The title that plays when this one ends, if anything starts by itself.
    pub(crate) fn next(&self, auto_play: bool) -> Option<&MediaItem> {
        let following = self.details.next.as_deref().filter(|_| auto_play);
        self.queue.first().or(following)
    }

    fn apply_setting(&mut self, setting: Setting) {
        match setting {
            Setting::Audio(i) => self.audio = i,
            Setting::Subtitle(i) => {
                self.subtitle = i;
                self.external = None;
            }
            Setting::External(id) => {
                self.external = Some(id);
                self.subtitle = None;
            }
            Setting::Speed(_) => (),
            Setting::Quality(h) => self.quality = h,
        }
    }
    pub(crate) fn new(surface: rune::NativeSurface, details: PlaybackDetails) -> Self {
        Self {
            surface,
            audio: details.selected_index(2).unwrap_or_default(),
            subtitle: details.selected_index(3),
            external: details
                .selected(3)
                .filter(|s| s.key.is_some())
                .map(|s| s.id),
            details,
            ..Default::default()
        }
    }
}

struct LocalPlayback {
    /// The speed to return to when a press and hold ends.
    held_rate: Option<f64>,
    player: InWindowPlayer,
    saved: Option<Saved>,
    checkpoint: std::time::Instant,
}
impl LocalPlayback {
    fn checkpoint(&mut self) -> crate::net::Result<()> {
        self.checkpoint = std::time::Instant::now();
        if let Some(saved) = &mut self.saved {
            saved.checkpoint(&self.player.telemetry())?;
        }
        Ok(())
    }
}
impl Drop for LocalPlayback {
    fn drop(&mut self) {
        if let Err(e) = self.checkpoint() {
            eprintln!("{e}");
        }
    }
}

pub struct Transfer {
    pub title: String,
    pub percent: u8,
    pub cancel: std::sync::Arc<std::sync::atomic::AtomicBool>,
}

#[derive(Default)]
pub struct Downloads {
    scope: Option<Scope>,
    pub rows: Vec<Saved>,
    pub transfer: Option<Transfer>,
    pub verifying: Option<std::sync::mpsc::Receiver<(Saved, crate::net::Result<url::Url>)>>,
}

/// The raw Plex XML Get Info can open. The file is private, and deleted when this is dropped.
#[derive(Default)]
pub(crate) struct InfoXml {
    /// Held while the answer is still wanted.
    request: Arc<()>,
    file: Option<tempfile::NamedTempFile>,
}

impl InfoXml {
    pub(crate) const fn ready(&self) -> bool {
        self.file.is_some()
    }
    /// Shows the file in whatever the system reads XML with.
    pub(crate) fn open(&self) -> std::io::Result<()> {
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
    /// The server's own Home rows.
    pub(crate) hubs: Vec<Hub>,
    hubs_request: Arc<()>,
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
    pub(crate) watchlist: Vec<WatchlistItem>,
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
    /// Plex Home profiles, listed in the user menu when there is more than one.
    pub(crate) profiles: Vec<Profile>,
    pub prefs: Prefs,
    prefs_store: Option<crate::prefs::Store>,
    theme_work: Option<std::sync::mpsc::Receiver<appearance::ThemeWork>>,
    /// Set while the device has no network.
    network: Option<Arc<AtomicBool>>,
    /// Whether the window is in front, as the view last saw it.
    pub(crate) window_focused: std::cell::Cell<bool>,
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
    pub status: String,
    pub server_name: Option<String>,
    pub user_name: Option<String>,
    pub guide: Vec<mpx_protocol::EpgAiring>,
    pub selection: (usize, usize),
    pub player: Option<(String, PlaybackTelemetry)>,
    /// The player was closed while its Watch Together room stays open. The library shows again,
    /// with the room beside it and the transport docked below.
    docked: bool,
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
            hubs: vec![],
            hubs_request: Arc::new(()),
            pages: vec![],
            item_views: HashMap::new(),
            live_unread: false,
            recent_unread: false,
            guide_read: None,
            watchlist_titles: HashMap::new(),
            watchlist_request: Arc::new(()),
            watchlist: vec![],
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
            profiles: vec![],
            prefs: Prefs::default(),
            prefs_store: None,
            theme_work: None,
            network: None,
            window_focused: std::cell::Cell::new(true),
            holds_reaching: false,
            seen_around: (false, true),
            shared_key: None,
            info_xml: InfoXml::default(),
            opening: None,
            tuning: None,
            active_server: None,
            machine_id: None,
            rooms_request: Arc::new(()),
            joining: None,
            creating_room: false,
            watched: Default::default(),
            status: String::new(),
            server_name: None,
            user_name: None,
            guide: vec![],
            selection: (0, 0),
            player: None,
            docked: false,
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
        // A saved login may exist, so only a client without one is certain to need a sign-in.
        state.sign_in = Some(if token.is_some() || client.credentials.is_some() {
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
    /// Switches Plex Home profile, asking for the PIN of a protected one first.
    pub(crate) fn switch_profile(&mut self, profile: Profile) {
        if profile.protected {
            self.panel = Panel::ProfilePin {
                profile,
                pin: TextEdit::default(),
            };
        } else {
            self.panel = Panel::Closed;
            self.send(Command::Profile(profile.uuid, None));
        }
    }

    pub(crate) fn submit_pin(&mut self) {
        if let Panel::ProfilePin { profile, pin } = &self.panel
            && pin.text.len() == PIN_LENGTH
        {
            let (uuid, pin) = (profile.uuid.clone(), pin.text.clone());
            self.panel = Panel::Closed;
            self.send(Command::Profile(uuid, Some(pin)));
        }
    }

    /// Keeps a PIN field to four digits, whatever is typed or pasted. The last digit submits it.
    pub(crate) fn pin_changed(&mut self) {
        if let Panel::ProfilePin { pin, .. } = &mut self.panel {
            let digits: String = pin.text.chars().filter(char::is_ascii_digit).collect();
            if digits != pin.text || digits.len() > PIN_LENGTH {
                *pin = TextEdit::new(digits.chars().take(PIN_LENGTH).collect::<String>());
            }
        }
        self.submit_pin();
    }

    pub(crate) fn submit_room(&mut self) {
        if let Panel::JoinRoom(edit) = &self.panel {
            let text = edit.text.trim();
            let text = text.to_owned();
            self.join_room(&text);
        }
    }

    /// Joins a room by its ID or its whole invite link.
    pub fn join_room(&mut self, room: &str) {
        let id = crate::net::room_url_id(room).unwrap_or_else(|_| room.to_owned());
        if !id.is_empty() {
            self.panel = Panel::Closed;
            self.send(Command::Join(id));
        }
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
    pub(crate) fn play_download(&mut self, key: &str) {
        if self.downloads.verifying.is_some() {
            return;
        }
        let Some(saved) = self.downloads.rows.iter().find(|s| s.key == key).cloned() else {
            return;
        };
        if !self.room.room_id.is_empty() {
            self.status = "Leave Watch Together before playing a download.".into();
            return;
        }
        if self.player.is_some() {
            self.status = "Close the player before playing a download.".into();
            return;
        }
        let (tx, rx) = std::sync::mpsc::channel();
        let wake = self.wake.clone();
        self.downloads.verifying = Some(rx);
        std::thread::spawn(move || {
            let result = saved.verified().map_err(Into::into);
            if tx.send((saved, result)).is_ok()
                && let Some(wake) = wake
            {
                wake();
            }
        });
    }
    pub(crate) fn delete_download(&mut self, key: &str) {
        if self.downloads.verifying.is_some() {
            return;
        }
        let playing = self.local.as_ref().and_then(|l| l.saved.as_ref());
        if playing.is_some_and(|saved| saved.key == key) {
            self.status = "Close this video before deleting it.".into();
            return;
        }
        if let Some(index) = self.downloads.rows.iter().position(|s| s.key == key) {
            match self.downloads.rows[index].delete() {
                Ok(()) => {
                    self.downloads.rows.remove(index);
                }
                Err(e) => self.status = e.to_string(),
            }
        }
    }
    fn start_local(
        &mut self,
        title: String,
        url: url::Url,
        saved: Option<Saved>,
    ) -> crate::net::Result<()> {
        self.cinema = Cinema::default();
        if let Some(wake) = &self.wake {
            self.cinema.surface.set_waker(wake.clone());
        }
        let mut player = InWindowPlayer::new(self.cinema.surface.clone())?;
        player.audio(self.volume, self.muted);
        player.load(
            url.as_str(),
            saved.as_ref().map_or(MediaKind::Movie, |s| s.kind),
            saved.as_ref().map_or(0, |s| s.duration),
        )?;
        if let Some(s) = &saved
            && s.resume() > 0
        {
            player.seek_ms(s.resume())?;
        }
        self.player = Some((title, player.telemetry()));
        self.local = Some(Box::new(LocalPlayback {
            held_rate: None,
            player,
            saved,
            checkpoint: std::time::Instant::now(),
        }));
        self.docked = false;
        self.show_transport_overlay = true;
        self.status.clear();
        self.panel = Panel::Closed;
        self.focus = FocusTarget::Transport(TransportControl::PlayPause);
        Ok(())
    }
    fn close_local(&mut self) {
        if let Some(mut local) = self.local.take() {
            if let Err(e) = local.checkpoint() {
                self.status = e.to_string();
            }
            if let Some(saved) = local.saved.take()
                && let Some(row) = self
                    .downloads
                    .rows
                    .iter_mut()
                    .find(|s| s.key == saved.key && s.scope == saved.scope)
            {
                *row = saved;
            }
        }
        self.player = None;
        self.cinema = Cinema::default();
        self.show_transport_overlay = false;
        self.panel = if self.sign_in.is_some() {
            Panel::Downloads
        } else {
            Panel::Closed
        };
        self.sync_downloads();
    }
    fn sync_downloads(&mut self) {
        if self.server_name.is_none() {
            return;
        }
        let pending: Vec<_> = self
            .downloads
            .rows
            .iter()
            .filter(|s| {
                s.pending()
                    && !self
                        .local
                        .as_ref()
                        .and_then(|l| l.saved.as_ref())
                        .is_some_and(|playing| playing.key == s.key)
            })
            .cloned()
            .collect();
        if !pending.is_empty() {
            self.send_online(Command::Sync(pending));
        }
    }
    fn poll_local(&mut self) -> bool {
        if let Some((saved, result)) = self
            .downloads
            .verifying
            .as_ref()
            .and_then(|rx| rx.try_recv().ok())
        {
            self.downloads.verifying = None;
            if self.player.is_none()
                && self.downloads.scope.as_ref() == Some(&saved.scope)
                && let Err(e) =
                    result.and_then(|url| self.start_local(saved.title.clone(), url, Some(saved)))
            {
                self.status = e.to_string();
            }
            return true;
        }
        let Some(local) = &mut self.local else {
            return false;
        };
        let was_ready = local.player.ready();
        if let Err(e) = local.player.tick(0) {
            self.close_local();
            self.status = e.to_string();
            return true;
        }
        let discovered = !was_ready && local.player.ready();
        if discovered {
            self.cinema.details.streams = local.player.local_streams();
            self.cinema.audio = self.cinema.details.selected_index(2).unwrap_or_default();
        }
        let caption = local.player.caption();
        let caption_changed = self.cinema.caption != caption;
        self.cinema.caption = caption;
        let tel = local.player.telemetry();
        if tel.state == TransportState::Idle && local.saved.is_some() {
            self.close_local();
            return true;
        }
        if local.checkpoint.elapsed() >= std::time::Duration::from_secs(5)
            && let Err(e) = local.checkpoint()
        {
            self.status = e.to_string();
        }
        if let Some((_, old)) = &mut self.player {
            let changed = discovered
                || caption_changed
                || old.position_ms != tel.position_ms
                || old.state != tel.state;
            *old = tel;
            return changed;
        }
        false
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
        }
    }

    pub(crate) fn in_room(&self) -> bool {
        !self.room.room_id.is_empty()
    }

    /// Whether a room is open but has not started, so its lobby stands in for the player.
    pub(crate) fn in_lobby(&self) -> bool {
        self.in_room() && matches!(self.room.phase, RoomPhase::Connecting | RoomPhase::Lobby)
    }

    /// Whether the player fills the window, rather than being closed, docked under the library or
    /// waiting in a lobby.
    pub(crate) fn player_open(&self) -> bool {
        self.player.is_some() && !self.docked && !self.in_lobby()
    }

    /// Whether a bar under the page leads back to a player or lobby that is still open.
    pub(crate) fn is_docked(&self) -> bool {
        self.player.is_some()
            && !self.player_open()
            && !(self.in_lobby() && self.screen == Screen::Rooms)
    }

    /// Leaves the player. A Watch Together room outlives it: only Leave ends that.
    pub(crate) fn close_player(&mut self) {
        if self.in_room() {
            self.minimize_player();
        } else {
            self.send(Command::Close);
        }
    }

    /// Keeps playing in the bar under the library, so more can be found to queue.
    pub(crate) fn minimize_player(&mut self) {
        self.docked = true;
        self.show_transport_overlay = true;
        self.panel = Panel::Closed;
        self.focus = FocusTarget::HeroCta;
    }

    /// Returns to the player, or to the lobby while its room has not started.
    pub(crate) fn expand_player(&mut self) {
        self.docked = false;
        if self.in_lobby() {
            self.show_lobby();
        }
        self.reveal_controls();
    }

    fn show_lobby(&mut self) {
        self.pages.clear();
        self.panel = Panel::Closed;
        self.screen = Screen::Rooms;
    }

    /// Plays at double speed while the video is held. A room's clock sets the speed for everyone.
    pub(crate) fn hold(&mut self, on: bool) {
        if self.cinema.holding != on && !self.in_room() {
            self.cinema.holding = on;
            self.send(Command::Hold(on));
        }
    }

    pub(crate) fn is_network_down(&self) -> bool {
        self.network
            .as_ref()
            .is_some_and(|down| down.load(Ordering::Acquire))
    }

    pub(crate) fn reveal_controls(&mut self) {
        if self.player_open() {
            self.cinema.activity = Some(std::time::Instant::now());
            self.show_transport_overlay = true;
        }
    }
    pub(crate) fn video_settings_available(&self) -> bool {
        self.player
            .as_ref()
            .is_some_and(|(_, t)| matches!(t.media_kind, MediaKind::Movie | MediaKind::Tv))
    }
    pub(crate) fn fullscreen_key(&self, key: &Key) -> bool {
        self.player_open()
            && matches!(self.panel, Panel::Closed)
            && matches!(key,Key::Text(t) if t.eq_ignore_ascii_case("f"))
    }
    fn update_chrome(&mut self) -> bool {
        let Some((_, tel)) = &self.player else {
            return false;
        };
        let previous = self.show_transport_overlay;
        if !self.player_open() {
            self.show_transport_overlay = true;
        } else if tel.state != TransportState::Playing || !matches!(self.panel, Panel::Closed) {
            self.reveal_controls();
        } else if self
            .cinema
            .activity
            .get_or_insert_with(std::time::Instant::now)
            .elapsed()
            >= std::time::Duration::from_millis(3500)
        {
            self.show_transport_overlay = false;
        }
        previous != self.show_transport_overlay
    }
    pub fn poll_live(&mut self) -> bool {
        let revision = self.cinema.surface.revision();
        let mut handled =
            self.update_chrome() || (self.player.is_some() && self.cinema.revision != revision);
        self.cinema.revision = revision;
        while let Some(call) = self.mcp.as_ref().and_then(|m| m.calls.try_recv().ok()) {
            call.apply(self);
            handled = true;
        }
        self.follow_reaching();
        handled |= self.poll_local();
        handled |= self.poll_themes();
        self.refresh_guide();
        let wanted = self.art.take_wanted();
        if !wanted.is_empty() {
            self.send_online(Command::Art(Arc::downgrade(&self.catalog_request), wanted));
        }
        let Mode::Online(controller) = &self.mode else {
            return handled;
        };
        let updates: Vec<_> = controller.updates.try_iter().collect();
        let changed = handled || !updates.is_empty();
        for update in updates {
            match update {
                Update::Status(message) => {
                    if !message.is_empty() {
                        self.joining = None;
                        self.creating_room = false;
                        self.opening = None;
                        self.tuning = None;
                        // Whatever this dialog was waiting for is not coming.
                        if matches!(
                            self.panel,
                            Panel::Friends { users: None, .. }
                                | Panel::AddToPlaylist { lists: None, .. }
                        ) {
                            self.panel = Panel::Closed;
                        }
                    }
                    self.status = message;
                }
                Update::SignInPage(address) => {
                    // One that arrives after Cancel is not opened.
                    if let Some(SignIn::Opening(page)) = &mut self.sign_in {
                        *page = Some(address);
                        self.status.clear();
                    }
                }
                Update::SignInDelayed(why) => {
                    if matches!(self.sign_in, Some(SignIn::Opening(_))) {
                        self.sign_in = Some(SignIn::Welcome);
                    }
                    self.status = why;
                }
                // A press since is not taken back.
                Update::SignIn(SignIn::Welcome)
                    if matches!(self.sign_in, Some(SignIn::Opening(_))) => {}
                // Nobody is waiting for the page that expired.
                Update::SignIn(SignIn::Expired) if self.sign_in == Some(SignIn::Welcome) => {}
                Update::SignIn(next) => {
                    // An automatic retry keeps the reason for the last failure on screen.
                    let goes_on = matches!(
                        (&self.sign_in, &next),
                        (Some(SignIn::Reaching(_)), SignIn::Reaching(_))
                    );
                    if !matches!(next, SignIn::Welcome | SignIn::Opening(_)) && !goes_on {
                        self.status.clear();
                    }
                    // Its list belongs to a server that is waited for.
                    if !matches!(next, SignIn::Reaching(_)) && matches!(self.panel, Panel::Servers)
                    {
                        self.panel = Panel::Closed;
                    }
                    self.comes_back |= matches!(next, SignIn::Reaching(_)) && self.is_in_browser();
                    self.sign_in = Some(next);
                }
                Update::SignInFailed(client, message) => {
                    self.mode = Mode::SignedOut(client);
                    self.sign_in = Some(SignIn::Welcome);
                    self.status = message;
                }
                Update::Rooms(request, result) => {
                    // A reply from before a server switch, sign-out, or join is out of date.
                    if request.upgrade().is_none() {
                        continue;
                    }
                    match result {
                        Ok(rooms) => {
                            self.show_invitations(rooms);
                            self.load_room_posters();
                        }
                        Err(error) => {
                            self.invitations = None;
                            // Home hides the row; only the room surfaces report the failure.
                            if self.screen == Screen::Rooms {
                                self.status = error.to_string();
                            }
                        }
                    }
                }
                Update::Artwork(request, art) => {
                    if request.upgrade().is_some() {
                        self.art.extend(art);
                    }
                }
                Update::Downloads(scope, rows) => {
                    if self.downloads.scope.as_ref() != Some(&scope) {
                        if self.is_offline() {
                            self.close_local();
                        }
                        self.downloads = Downloads {
                            scope: Some(scope),
                            rows,
                            ..Default::default()
                        };
                    }
                }
                Update::Progress(scope, title, percent, cancel) => {
                    if self.downloads.scope.as_ref() == Some(&scope) {
                        self.downloads.transfer = Some(Transfer {
                            title,
                            percent,
                            cancel,
                        });
                    }
                }
                Update::Downloaded(scope, result) => {
                    if self.downloads.scope.as_ref() == Some(&scope) {
                        self.downloads.transfer = None;
                        match result {
                            Ok(saved) => self.downloads.rows.push(saved),
                            Err(e) => self.status = e.to_string(),
                        }
                    }
                }
                Update::Synced(saved) => {
                    if self
                        .local
                        .as_ref()
                        .and_then(|l| l.saved.as_ref())
                        .is_some_and(|s| s.key == saved.key && s.scope == saved.scope)
                    {
                        continue;
                    }
                    if let Some(row) = self.downloads.rows.iter_mut().find(|s| **s == saved)
                        && let Err(e) = row.synced()
                    {
                        self.status = e.to_string();
                    }
                }
                Update::RetrySync => self.sync_downloads(),
                Update::Library(installed) => {
                    let Installed {
                        catalog,
                        art,
                        servers,
                        active,
                        account,
                        open,
                    } = *installed;
                    let downloads = self.screen == Screen::Library(LibraryTab::Downloads)
                        || matches!(self.panel, Panel::Downloads);
                    let page = self.sidebar_page;
                    self.adopt_servers(servers, active, account, catalog, art);
                    self.load_watchlist();
                    self.refresh_rooms();
                    self.send_auto_play();
                    self.send_playback_defaults();
                    if downloads {
                        self.screen = Screen::Library(LibraryTab::Downloads);
                    }
                    self.sync_downloads();
                    if let Some(open) = open {
                        self.sidebar_page = page;
                        self.open_now(open);
                    }
                    if let Some(id) = self.pending_room.take() {
                        self.send(Command::Join(id));
                    }
                }
                Update::Server(server) => {
                    let machine = server.machine_id.clone();
                    self.servers.push(server);
                    self.list_libraries(machine);
                }
                Update::ServerLibraries(request, machine, result) => {
                    if request.upgrade().is_some()
                        && let Some(server) =
                            self.servers.iter_mut().find(|s| s.machine_id == machine)
                    {
                        server.libraries = match result {
                            Ok(mut libraries) => {
                                libraries.sort_by_key(|l| library_rank(l.kind));
                                Libraries::Loaded(libraries)
                            }
                            Err(error) => Libraries::Failed(error.to_string()),
                        };
                    }
                }
                Update::Section(..)
                | Update::Meta(..)
                | Update::Grid(..)
                | Update::FilterValues(..)
                | Update::HomeHubs(..) => self.library_update(update),
                Update::Item(..) | Update::List(..) | Update::Guide(..) => self.page_update(update),
                Update::Xml(request, file) => {
                    if request.upgrade().is_some() {
                        self.info_xml.file = Some(file);
                    }
                }
                Update::Found(..) | Update::SearchDone(_) => self.search_update(update),
                Update::ChoosePlaylist(wanted, found) => {
                    if let Panel::AddToPlaylist { key, lists, .. } = &mut self.panel
                        && *key == wanted
                    {
                        *lists = Some(found);
                    }
                }
                Update::PlaylistsChanged(message) => {
                    self.status = message;
                    self.reload_section();
                    self.reload_playlist();
                }
                Update::Watchlist(request, result) => {
                    // Discover is optional. Keep Home usable if it is offline.
                    if request.upgrade().is_some()
                        && let Ok(watchlist) = result
                    {
                        self.watchlist = watchlist.items;
                        self.watchlist_titles = watchlist.titles;
                        if let Some(error) = watchlist.error {
                            self.status = format!(
                                "Part of your Watchlist could not be looked up on {}. {error}",
                                self.server_name.as_deref().unwrap_or("this server")
                            );
                        }
                    }
                }
                Update::WatchlistChanged => self.load_watchlist(),
                Update::RemovedRecent(key) => {
                    self.set_offset(&key, 0);
                    if let Some(i) = self.shelves.iter().position(|s| s.shelf_id == "recent") {
                        self.shelves[i].items.retain(|item| item.key() != key);
                        if self.shelves[i].items.is_empty() {
                            self.shelves.remove(i);
                        }
                    }
                }
                Update::PinnedSources(source, result) => {
                    if self
                        .pending_pin
                        .as_ref()
                        .is_some_and(|pending| Arc::ptr_eq(pending, &source))
                    {
                        self.pending_pin = None;
                        match result {
                            Ok(pins) => {
                                self.pinned_sources = pins;
                                self.pins_edited = true;
                            }
                            Err(error) => {
                                self.status =
                                    format!("Could not save library pins. {error}. Try again.")
                            }
                        }
                    }
                }
                Update::SignedOut(client) => {
                    self.downloads = Downloads::default();
                    // The next step is almost always another sign-in, so have its page ready. The
                    // emulator approves its own PINs, which would undo the sign-out.
                    let prefetch = !client.is_emulator();
                    self.mode = Mode::SignedOut(client);
                    self.sign_in = Some(SignIn::Welcome);
                    self.status.clear();
                    self.screen = Screen::Home;
                    self.docked = false;
                    self.creating_room = false;
                    self.server_name = None;
                    self.user_name = None;
                    self.servers.clear();
                    self.servers_request = Arc::new(());
                    self.account = None;
                    self.profiles.clear();
                    self.opening = None;
                    self.active_server = None;
                    self.machine_id = None;
                    self.rooms_request = Arc::new(());
                    self.joining = None;
                    self.shows.clear();
                    self.sections.clear();
                    self.forget_pages();
                    self.watchlist.clear();
                    self.watchlist_titles.clear();
                    self.watchlist_request = Arc::new(());
                    self.pinned_sources.clear();
                    self.pending_pin = None;
                    self.library_shelf_count = 0;
                    self.shelves.clear();
                    self.guide.clear();
                    self.watched.clear();
                    self.panel = Panel::Closed;
                    self.sidebar_page = SidebarPage::Main;
                    self.invitations = None;
                    self.room = WatchTogetherState::empty("", &[]);
                    self.art = Default::default();
                    self.active_title = "Multiplex".into();
                    if prefetch {
                        self.restart_worker();
                    }
                }
                Update::Profiles(users) => self.show_profiles(users),
                Update::Friends(users) => self.show_friends(users),
                Update::Dismissed => {
                    self.cinema.details.next = None;
                    self.cinema.queue.clear();
                }
                Update::Queue(queue) => {
                    self.cinema.queue = queue;
                    if self.cinema.queue.is_empty()
                        && matches!(self.panel, Panel::Menu(Menu::Player(PlayerPane::Queue)))
                    {
                        self.panel = Panel::Closed;
                    }
                }
                Update::Watched(key, watched) => {
                    self.apply_watched(&key, watched);
                }
                Update::Recent(shelf, art) => {
                    self.recent_unread = false;
                    self.art.extend(art);
                    self.shelves.truncate(self.library_shelf_count);
                    if let Some(shelf) = shelf {
                        for item in &shelf.items {
                            self.set_offset(item.key(), crate::catalog::resume_ms(item));
                        }
                        self.shelves.push(shelf);
                    }
                    // Section hubs carry Continue Watching rows, and the open title its progress.
                    self.reload_section();
                    self.reload_open_item();
                }
                Update::Details(details, surface) => {
                    if let Some(wake) = &self.wake {
                        surface.set_waker(wake.clone());
                    }
                    self.cinema = Cinema::new(surface, details);
                    self.tuning = None;
                    self.panel = Panel::Closed;
                }
                Update::Setting(setting) => self.cinema.apply_setting(setting),
                Update::Picked(pick) => self.change_prefs(|prefs| prefs.picks.remember(pick)),
                Update::Room(room) => {
                    let changed = self.room.room_id != room.room_id;
                    let left = room.room_id.is_empty();
                    if changed {
                        self.invitations = None;
                        self.rooms_request = Arc::new(());
                        self.joining = None;
                        self.creating_room = false;
                        self.docked = false;
                    }
                    // The host started: everyone's player comes back to the front.
                    if self.room.phase == RoomPhase::Lobby && room.phase == RoomPhase::Started {
                        self.docked = false;
                    }
                    self.room = *room;
                    match (changed, left) {
                        (true, false) => self.show_lobby(),
                        (true, true) if self.screen == Screen::Rooms => self.open_home(),
                        (true, true) => self.refresh_rooms(),
                        (false, _) => {}
                    }
                }
                // A docked player stays docked: the next title in the queue may follow at once.
                Update::Stopped => {
                    self.show_transport_overlay = false;
                    self.player = None;
                    self.cinema = Cinema::default();
                    if matches!(self.panel, Panel::Menu(Menu::Player(_) | Menu::Room)) {
                        self.panel = Panel::Closed;
                    }
                    self.focus = FocusTarget::HeroCta;
                }
                Update::Player(title, tel, caption) => {
                    self.cinema.caption = caption;
                    if self.player.is_none() {
                        self.show_transport_overlay = true;
                        self.focus = FocusTarget::Transport(TransportControl::PlayPause);
                    }
                    if tel.volume > 0 {
                        self.volume = tel.volume;
                    }
                    self.muted = tel.muted || tel.volume == 0;
                    if tel.media_kind == MediaKind::LiveTv && tel.presented_frames > 0 {
                        let began = crate::net::now_ms().saturating_sub(tel.position_ms);
                        self.cinema.live_since_ms.get_or_insert(began);
                    }
                    self.player = Some((title, tel));
                }
            }
        }
        self.update_chrome() || changed
    }

    /// Deterministic headless rendering of data fetched through the live client.
    pub fn hydrate(&mut self, catalog: Catalog, room: WatchTogetherState) {
        self.mode = Mode::Snapshot;
        self.room = room;
        self.install(catalog, crate::artwork::take_staged());
        let snap = self.room.syncplay.snapshot();
        if let Some(item) = self
            .shelves
            .get(self.selection.0)
            .and_then(|s| s.items.first())
        {
            let result = self
                .video
                .load(item.key(), item.media_kind(), media_item_duration_ms(item))
                .and_then(|()| self.video.seek_ms(snap.position_ms))
                .and_then(|()| {
                    if snap.paused {
                        self.video.pause()
                    } else {
                        self.video.play()
                    }
                });
            if let Err(error) = result {
                self.status = error.to_string();
            }
        }
    }

    /// Show a newly connected server. Pins and the other servers' libraries belong to the account,
    /// so they stay in place unless another profile signed in.
    fn adopt_servers(
        &mut self,
        mut servers: Vec<Server>,
        active: Option<usize>,
        account: Account,
        mut catalog: Catalog,
        art: crate::artwork::ArtworkCache,
    ) {
        let mut pending = None;
        let same_account = self.account.as_ref().is_some_and(|a| a.id == account.id);
        if same_account {
            pending = self.pending_pin.take();
            if self.pins_edited || catalog.pinned_sources.is_none() {
                catalog.pinned_sources = Some(std::mem::take(&mut self.pinned_sources));
            }
            let mut known = self.known_libraries();
            for server in &mut servers {
                if let Some(libraries) = known.remove(&server.machine_id) {
                    server.libraries = Libraries::Loaded(libraries);
                }
            }
        }
        self.account = Some(account);
        self.servers = servers;
        self.active_server = active;
        self.install(catalog, art);
        self.pending_pin = pending;
        if !same_account {
            self.profiles.clear();
            self.send_online(Command::Profiles);
        }
        self.servers_request = Arc::new(());
        let missing: Vec<_> = self
            .servers
            .iter()
            .enumerate()
            .filter(|(i, s)| {
                Some(*i) != self.active_server && !matches!(s.libraries, Libraries::Loaded(_))
            })
            .map(|(_, s)| s.machine_id.clone())
            .collect();
        for machine in missing {
            self.list_libraries(machine);
        }
    }

    fn list_libraries(&mut self, machine: String) {
        self.send_online(Command::ServerLibraries(
            Arc::downgrade(&self.servers_request),
            machine,
        ));
    }

    /// Library lists already loaded, by machine identifier. The connected server's come from its
    /// catalog, so it needs no request of its own once another server takes over.
    fn known_libraries(&mut self) -> HashMap<String, Vec<ServerLibrary>> {
        let mut known: HashMap<_, _> = std::mem::take(&mut self.servers)
            .into_iter()
            .filter_map(|server| match server.libraries {
                Libraries::Loaded(libraries) => Some((server.machine_id, libraries)),
                Libraries::Loading | Libraries::Failed(_) => None,
            })
            .collect();
        if let Some(machine) = self.machine_id.clone() {
            let mut libraries: Vec<_> = self
                .shelves
                .iter()
                .filter_map(|shelf| {
                    Some(ServerLibrary {
                        source: self.sections.get(&shelf.shelf_id)?.clone(),
                        kind: shelf.kind,
                    })
                })
                .collect();
            libraries.sort_by_key(|l| library_rank(l.kind));
            known.insert(machine, libraries);
        }
        known
    }

    pub(crate) fn retry_server(&mut self, index: usize) {
        if let Some(server) = self.servers.get_mut(index)
            && matches!(server.libraries, Libraries::Failed(_))
        {
            server.libraries = Libraries::Loading;
            let machine = server.machine_id.clone();
            self.list_libraries(machine);
        }
    }

    fn install(&mut self, catalog: Catalog, art: crate::artwork::ArtworkCache) {
        self.comes_back |= self.is_in_browser();
        self.sign_in = None;
        self.panel = Panel::Closed;
        self.sidebar_page = SidebarPage::Main;
        self.invitations = None;
        self.rooms_request = Arc::new(());
        self.joining = None;
        self.library_pivot = LibraryPivot::default();
        self.machine_id = Some(catalog.machine_identifier);
        self.shows.clear();
        for show in catalog.shows {
            self.shows
                .entry(show.section_key.clone())
                .or_default()
                .push(show);
        }
        self.catalog_id = catalog.id;
        self.sections = catalog.sections;
        self.forget_pages();
        self.hubs = catalog.hubs;
        self.watchlist.clear();
        self.watchlist_titles.clear();
        self.pinned_sources = catalog.pinned_sources.unwrap_or_default();
        self.pins_edited = false;
        self.pending_pin = None;
        self.opening = None;
        self.watched = catalog.watched;
        self.art = art;
        self.art.wake_with(self.wake.clone());
        self.server_name = catalog.server_name;
        self.user_name = catalog.user_name;
        self.shelves = catalog.shelves;
        self.guide = catalog.guide;
        self.library_shelf_count = catalog.totals.len();
        self.screen = Screen::Home;
        self.live_unread = catalog.live_error.is_some();
        self.recent_unread = catalog.recent_error.is_some();
        let live = catalog
            .live_error
            .map(|e| format!("Live TV could not be read. {e} Open Live TV to try again."));
        let recent = catalog
            .recent_error
            .map(|e| format!("Continue Watching could not be read. {e} Open Home to try again."));
        let failures: Vec<_> = live.into_iter().chain(recent).collect();
        self.status = failures.join(" ");
        let first = self
            .shelves
            .iter()
            .position(|s| !s.items.is_empty() || self.sections.contains_key(&s.shelf_id))
            .unwrap_or(0);
        let first = self
            .shelves
            .iter()
            .position(|s| s.shelf_id == "recent")
            .unwrap_or(first);
        self.browse(first, 0);
    }

    /// Drops every page and answer that belongs to the server being left.
    fn forget_pages(&mut self) {
        self.catalog_request = Arc::new(());
        self.hubs_request = Arc::new(());
        self.library = LibraryView::empty();
        self.hubs.clear();
        self.pages.clear();
        self.item_views.clear();
        self.live_unread = false;
        self.recent_unread = false;
        self.guide_read = None;
        self.shared_key = None;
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
    pub fn quality(&self) -> crate::quality::Quality {
        self.cinema.quality
    }
    pub fn is_live(&self) -> bool {
        !matches!(self.mode, Mode::Demo)
    }
    /// Whether a worker is there to answer requests.
    fn is_online(&self) -> bool {
        matches!(self.mode, Mode::Online(_))
    }
    fn set_offset(&mut self, key: &str, offset: u64) {
        for item in self
            .shelves
            .iter_mut()
            .flat_map(|s| &mut s.items)
            .filter(|i| i.key() == key)
        {
            set_view_offset(item, offset);
        }
        self.each_copy(key, |item| item.view_offset = Some(offset));
        let targets = self.item_views.values_mut();
        for target in targets.filter_map(|view| view.page.target.as_deref_mut()) {
            if target.key() == key {
                set_view_offset(target, offset);
            }
        }
    }
    /// Applies a scrobble or unscrobble to every loaded copy of a title: its tiles, its own page,
    /// and, for TV, the episode counts that decide the series' own state.
    fn apply_watched(&mut self, key: &str, watched: bool) {
        self.set_offset(key, 0);
        self.each_copy(key, |item| item.set_watched(watched));
        // Marking a season or show covers everything open inside it.
        let inside: Vec<String> = self
            .item_views
            .get(key)
            .into_iter()
            .flat_map(|view| &view.page.children)
            .map(|child| child.rating_key.clone())
            .collect();
        for child in inside {
            self.each_copy(&child, |item| item.set_watched(watched));
        }
        let changed = if watched {
            self.watched.insert(key.to_owned())
        } else {
            self.watched.remove(key)
        };
        if changed && let Some(series) = self.series_of(key) {
            self.each_copy(&series, |show| {
                let viewed = show.viewed_leaf_count.unwrap_or_default();
                show.viewed_leaf_count = Some(if watched {
                    (viewed + 1).min(show.leaf_count.unwrap_or(u64::MAX))
                } else {
                    viewed.saturating_sub(1)
                });
            });
        }
        self.reload_open_item();
    }

    /// Rating key of the series an episode on screen belongs to.
    fn series_of(&self, key: &str) -> Option<String> {
        let listed = self.shelves.iter().flat_map(|s| &s.items);
        let listed = listed
            .filter(|item| item.key() == key)
            .find_map(|item| match item {
                MediaItem::Tv(ep) => Some(ep.series_rating_key.clone()),
                _ => None,
            });
        listed.filter(|series| !series.is_empty()).or_else(|| {
            self.item_views
                .get(key)?
                .page
                .item
                .grandparent_rating_key
                .clone()
        })
    }

    /// Starts the worker of a client that was signed out, which gets the next sign-in ready.
    fn restart_worker(&mut self) {
        if let (Mode::SignedOut(client), Some(wake)) = (&self.mode, &self.wake) {
            self.mode = Mode::Online(Controller::start(client.clone(), None, wake.clone()));
        }
    }

    /// Asks for Plex's sign-in page, which opens as soon as it is there.
    pub(crate) fn begin_sign_in(&mut self) {
        self.status.clear();
        self.restart_worker();
        if matches!(self.mode, Mode::SignedOut(_)) {
            return;
        }
        self.sign_in = Some(SignIn::Opening(None));
        self.send_online(Command::SignIn);
    }

    /// Does what a sign-in asks of the window: opens Plex's page, and later comes back in front.
    pub(crate) fn follow_sign_in(&mut self, tx: &mut Tx) -> bool {
        if std::mem::take(&mut self.comes_back) {
            // The system may refuse, and then only marks the window as wanting attention.
            tx.focus_window(MAIN_WINDOW);
        }
        let Some(SignIn::Opening(Some(address))) = &self.sign_in else {
            return false;
        };
        self.open_sign_in_page(address.clone(), tx);
        true
    }

    /// Opens Plex's page in the browser. Its address lets someone sign this app in, so it is kept
    /// out of the logs.
    pub(crate) fn open_sign_in_page(&mut self, address: String, tx: &mut Tx) {
        let asked = address.clone();
        let taken = tx.open_url_redacted_then(&address, move |state: &mut Self, opened, _| {
            state.browser_answered(&asked, opened.is_ok());
        });
        self.sign_in = Some(SignIn::InBrowser {
            address,
            browser: if taken.is_ok() {
                Browser::Opened
            } else {
                Browser::Refused
            },
        });
    }

    fn browser_answered(&mut self, asked: &str, opened: bool) {
        if let Some(SignIn::InBrowser { address, browser }) = &mut self.sign_in
            && address == asked
        {
            *browser = if opened {
                Browser::Opened
            } else {
                Browser::Refused
            };
        }
    }

    fn is_in_browser(&self) -> bool {
        matches!(self.sign_in, Some(SignIn::InBrowser { .. }))
    }

    /// The server that is waited for, on every start until it answers.
    pub fn reaching(&self) -> Option<&Reaching> {
        match &self.sign_in {
            Some(SignIn::Reaching(reaching)) => Some(reaching),
            _ => None,
        }
    }

    /// Has the state looked at again after this frame.
    pub(crate) fn wake_soon(&self) {
        if let Some(wake) = &self.wake {
            wake();
        }
    }

    pub(crate) fn try_again(&mut self) {
        self.send_online(Command::TryAgain { restart: false });
    }

    pub(crate) fn choose_server(&mut self) {
        self.panel = Panel::Servers;
    }

    pub(crate) fn open_other_server(&mut self, machine_id: String) {
        self.choose_server();
        self.send_online(Command::OpenServer(machine_id));
    }

    /// Holds the tries while the viewer chooses a server or uses a download, and hurries them for a
    /// network that is back, or a viewer who is.
    fn follow_reaching(&mut self) {
        let busy = self.reaching().is_some()
            && (self.local.is_some() || matches!(self.panel, Panel::Servers | Panel::Downloads));
        if std::mem::replace(&mut self.holds_reaching, busy) != busy {
            self.send_online(Command::HoldReaching(busy));
        }
        let (down, focused) = (self.is_network_down(), self.window_focused.get());
        let was = std::mem::replace(&mut self.seen_around, (down, focused));
        if self.reaching().is_none() {
            return;
        }
        if was.0 && !down {
            self.send_online(Command::TryAgain { restart: true });
        } else if !was.1 && focused {
            self.try_again();
        }
    }

    pub(crate) fn cancel_sign_in(&mut self) {
        self.status.clear();
        self.send_online(Command::CancelSignIn);
        self.sign_in = Some(SignIn::Welcome);
    }

    /// Render downloaded playback without opening a file or a native pipeline in headless mode.
    pub fn hydrate_offline_player(&mut self, title: String, telemetry: PlaybackTelemetry) {
        self.mode = Mode::Offline;
        self.show_transport_overlay = true;
        self.player = Some((title, telemetry));
    }

    /// Plex Home profiles this account can switch to.
    pub fn profiles(&self) -> &[Profile] {
        &self.profiles
    }

    pub fn show_profiles(&mut self, users: Vec<Profile>) {
        self.profiles = users;
    }

    pub fn open_user_menu(&mut self) {
        self.panel = Panel::Menu(Menu::User);
    }

    pub fn show_invitations(&mut self, rooms: Vec<crate::net::Room>) {
        // The list refreshes by itself, which must not move the selection off a room still there.
        let selected = self.rooms().get(self.invitation_cursor).map(|r| &r.id);
        let kept = selected.and_then(|id| rooms.iter().position(|r| r.id == *id));
        self.invitation_cursor =
            kept.unwrap_or(self.invitation_cursor.min(rooms.len().saturating_sub(1)));
        self.invitations = Some(rooms);
    }

    /// Fills the friend picker. It may have been closed while the list was on its way.
    pub fn show_friends(&mut self, mut found: Vec<crate::net::User>) {
        let Panel::Friends { users, to, .. } = &mut self.panel else {
            return;
        };
        if matches!(to, InviteTo::OpenRoom) {
            let seats = &self.room.participants;
            found.retain(|u| !seats.iter().any(|p| p.plex_user_id == u.id));
        }
        *users = Some(found);
    }

    pub(crate) fn toggle_friend(&mut self, id: u64) {
        if let Panel::Friends { selected, .. } = &mut self.panel
            && !selected.remove(&id)
        {
            selected.insert(id);
        }
    }

    pub(crate) fn clear_friends(&mut self) {
        if let Panel::Friends { selected, .. } = &mut self.panel {
            selected.clear();
        }
    }

    pub(crate) fn invite_selected(&mut self) {
        // The dialog stays until the lobby opens, so a room that fails keeps the choice made.
        if let Panel::Friends {
            selected,
            to: InviteTo::NewRoom(item),
            ..
        } = &self.panel
        {
            let (item, users) = ((**item).clone(), selected.iter().copied().collect());
            self.create_room(item, users);
            return;
        }
        let Panel::Friends {
            users,
            selected,
            to,
        } = std::mem::take(&mut self.panel)
        else {
            return;
        };
        match to {
            InviteTo::OpenRoom if self.room.is_host() && !selected.is_empty() => {
                self.send(Command::Invite(
                    self.room.room_id.clone(),
                    users
                        .unwrap_or_default()
                        .into_iter()
                        .filter(|u| selected.contains(&u.id))
                        .collect(),
                ));
            }
            InviteTo::NewRoom(_) | InviteTo::OpenRoom => {}
        }
    }

    fn create_room(&mut self, item: MediaItem, users: Vec<u64>) {
        self.status.clear();
        self.send(Command::Create(Box::new(item), users));
        self.creating_room = self.status.is_empty();
    }

    /// Watch Together on a title: pick friends, then wait in the room's lobby. A room that is
    /// already open comes back to the front instead.
    pub(crate) fn watch_together(&mut self, item: Option<MediaItem>) {
        if self.in_room() {
            self.expand_player();
            return;
        }
        match item {
            Some(item @ (MediaItem::Movie(_) | MediaItem::Tv(_))) => {
                self.pick_friends(InviteTo::NewRoom(Box::new(item)))
            }
            _ => self.status = "Choose a movie or episode first.".into(),
        }
    }

    pub fn invite_friends(&mut self) {
        self.pick_friends(InviteTo::OpenRoom);
    }

    /// Opens the friend picker at once and fills it when Plex answers.
    fn pick_friends(&mut self, to: InviteTo) {
        self.status.clear();
        self.panel = Panel::Friends {
            users: None,
            selected: Default::default(),
            to,
        };
        self.send(Command::Friends);
        if !self.status.is_empty() {
            self.panel = Panel::Closed;
        }
    }

    pub(crate) fn is_creating_room(&self) -> bool {
        self.creating_room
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
        self.panel = Panel::Info(key);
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

    pub(crate) fn library_command(&mut self, command: LibraryCommand) {
        self.send(Command::Library(self.catalog_id, command));
    }

    fn load_watchlist(&mut self) {
        self.watchlist_request = Arc::new(());
        self.send_online(Command::Watchlist(Arc::downgrade(&self.watchlist_request)));
    }

    /// The Watchlist id of a movie or show. An episode or season is listed as its series.
    pub(crate) fn discover_key(&self, item: &Metadata) -> Option<String> {
        use crate::metadata::Kind;
        let id = |item: &Metadata| {
            let guid = match item.kind() {
                Kind::Movie | Kind::Show => &item.guid,
                Kind::Season => &item.parent_guid,
                Kind::Episode => &item.grandparent_guid,
                _ => &None,
            };
            crate::catalog::discover_id(guid.as_deref()?).map(str::to_owned)
        };
        // A Continue Watching tile leaves the id out. The full title, read as its menu opens, has it.
        id(item).or_else(|| id(&self.item_view(&item.rating_key)?.page.item))
    }

    pub(crate) fn is_on_watchlist(&self, discover_key: &str) -> bool {
        self.watchlist.iter().any(|e| e.rating_key == discover_key)
    }

    pub(crate) fn set_watchlist(&mut self, discover_key: String, add: bool) {
        self.panel = Panel::Closed;
        self.library_command(LibraryCommand::SetWatchlist(discover_key, add));
    }

    /// Opens the Add to Playlist dialog at once and lists the playlists when the server answers.
    pub(crate) fn add_to_playlist(&mut self, item: &Metadata) {
        let Some(kind) = PlaylistType::for_kind(item.kind().media()) else {
            return;
        };
        self.status.clear();
        let key = item.rating_key.clone();
        self.library_command(LibraryCommand::ChoosePlaylist(key.clone(), kind));
        if self.status.is_empty() {
            self.panel = Panel::AddToPlaylist {
                key,
                title: item.title.clone(),
                kind,
                name: TextEdit::default(),
                lists: None,
            };
        }
    }

    pub(crate) fn create_playlist(&mut self) {
        if let Panel::AddToPlaylist {
            key, kind, name, ..
        } = &self.panel
        {
            let title: String = name.text.trim().chars().take(MAX_INPUT).collect();
            if !title.is_empty() {
                let command = LibraryCommand::CreatePlaylist(key.clone(), *kind, title);
                self.panel = Panel::Closed;
                self.library_command(command);
            }
        }
    }

    pub(crate) fn delete_playlist(&mut self, key: String) {
        self.panel = Panel::Closed;
        if matches!(self.pages.last(), Some(Page::Playlist { .. })) {
            self.pages.pop();
        }
        self.library_command(LibraryCommand::DeletePlaylist(key));
    }

    pub(crate) fn section(&self, index: usize) -> Option<&Arc<PinnedSource>> {
        self.sections.get(&self.shelves.get(index)?.shelf_id)
    }

    /// Resolve only the active server's library pins, in Plex order.
    pub fn pinned_shelves(&self) -> Vec<usize> {
        let mut tabs = vec![];
        for pin in &self.pinned_sources {
            if self
                .sections
                .get(&pin.directory_id)
                .is_some_and(|source| source.same_source(pin))
                && let Some(index) = self
                    .shelves
                    .iter()
                    .position(|s| s.shelf_id == pin.directory_id)
                && !tabs.contains(&index)
            {
                tabs.push(index);
            }
        }
        tabs
    }

    /// The account's pins on every known server, in Plex order. A pin whose server has not
    /// listed its libraries keeps its saved title; one its server no longer has is dropped.
    pub(crate) fn sidebar_pins(&self) -> Vec<SidebarPin> {
        let mut pins: Vec<SidebarPin> = vec![];
        let shelves = self.pinned_shelves();
        for (i, pin) in self.pinned_sources.iter().enumerate() {
            if self.pinned_sources[..i].iter().any(|p| p.same_source(pin)) {
                continue;
            }
            if let Some(&shelf) = shelves
                .iter()
                .find(|&&shelf| self.section(shelf).is_some_and(|s| s.same_source(pin)))
            {
                pins.push(SidebarPin::Shelf(shelf));
                continue;
            }
            let Some((_, server)) = self.servers.iter().enumerate().find(|(i, s)| {
                Some(*i) != self.active_server && s.machine_id == pin.machine_identifier
            }) else {
                continue;
            };
            let library = match &server.libraries {
                Libraries::Loaded(libraries) => libraries
                    .iter()
                    .find(|l| l.source.same_source(pin))
                    .cloned(),
                Libraries::Loading | Libraries::Failed(_) => {
                    pin.media_kind().map(|kind| ServerLibrary {
                        source: Arc::new(pin.clone()),
                        kind,
                    })
                }
            };
            pins.extend(library.map(SidebarPin::Elsewhere));
        }
        pins
    }

    pub(crate) fn is_pinned(&self, source: &PinnedSource) -> bool {
        self.pinned_sources.iter().any(|p| source.same_source(p))
    }

    /// Whether a pin change for this library is still being saved to Plex.
    pub(crate) fn pin_pending(&self, source: &PinnedSource) -> bool {
        self.pending_pin
            .as_ref()
            .is_some_and(|pending| pending.same_source(source))
    }

    /// Pin or unpin a library on any server in the account's synced Plex sidebar.
    pub(crate) fn toggle_pin(&mut self, source: &Arc<PinnedSource>) {
        if self.pending_pin.is_some() {
            return;
        }
        self.panel = Panel::Closed;
        let (Some(account), Mode::Online(controller)) =
            (self.account.as_ref().map(|a| a.id), &self.mode)
        else {
            return;
        };
        let pinned = !self.is_pinned(source);
        if controller
            .commands
            .send(Command::SetPinned(source.clone(), pinned, account))
            .is_ok()
        {
            self.pending_pin = Some(source.clone());
        } else {
            self.status = "Plex disconnected. Restart to sign in again.".into();
        }
    }

    /// Open a library on another server. Its server connects first, so the current page stays
    /// until the library is ready.
    pub(crate) fn open_elsewhere(&mut self, source: &Arc<PinnedSource>) {
        if self.is_opening(source) {
            return;
        }
        self.panel = Panel::Closed;
        self.send(Command::OpenLibrary(source.clone()));
        if !self.is_offline() {
            self.opening = Some(source.clone());
        }
    }

    pub(crate) fn is_opening(&self, source: &PinnedSource) -> bool {
        self.opening
            .as_ref()
            .is_some_and(|opening| opening.same_source(source))
    }

    pub fn set_sidebar_page(&mut self, page: SidebarPage) {
        self.sidebar_page = page;
    }

    /// Active Watch Together rooms loaded for Home and the Watch Together drawer.
    #[must_use]
    pub fn rooms(&self) -> &[crate::net::Room] {
        self.invitations.as_deref().unwrap_or(&[])
    }

    /// Rating key of the shelf title a room is watching, when it is on the connected server and
    /// loaded. Episodes resolve to their series, whose poster stands for the room.
    fn room_shelf_title(&self, room: &crate::net::Room) -> Option<(&str, MediaKind)> {
        let key = self.room_key(room)?;
        if let Some((tab, index)) = self.show_position(key) {
            return Some((&self.shelf_shows(tab)[index].key, MediaKind::Tv));
        }
        let library = self.shelves.iter().filter(|s| s.shelf_id != "recent");
        if let Some(item) = library
            .flat_map(|s| &s.items)
            .find(|item| item.key() == key)
        {
            return Some((item.key(), item.media_kind()));
        }
        self.shelves.iter().flat_map(|s| &s.items).find_map(|item| {
            let MediaItem::Tv(ep) = item else {
                return None;
            };
            let (tab, index) = (ep.rating_key == key)
                .then(|| self.show_position(&ep.series_rating_key))
                .flatten()?;
            Some((self.shelf_shows(tab)[index].key.as_str(), MediaKind::Tv))
        })
    }

    /// What kind of title a room is for, when this server has it.
    pub(crate) fn room_kind(&self, room: &crate::net::Room) -> MediaKind {
        self.room_shelf_title(room)
            .map_or(MediaKind::Movie, |(_, kind)| kind)
    }

    /// Rating key a room is watching. A room on another server has no key here: the same number
    /// names an unrelated title on this one.
    fn room_key<'a>(&self, room: &'a crate::net::Room) -> Option<&'a str> {
        crate::net::room_rating_key(&room.source_uri, self.machine_id.as_deref()?).ok()
    }

    pub(crate) fn room_poster(&self, room: &crate::net::Room) -> rune::Pixels {
        if let Some(poster) = self.art.loaded(&room.id, ArtSlot::Tile) {
            return poster;
        }
        let Some((key, kind)) = self.room_shelf_title(room) else {
            return self.art.by_key(&room.id, MediaKind::Movie, ArtSlot::Tile);
        };
        let slot = ArtSlot::Tile;
        self.shelf_thumb(key)
            .and_then(|path| {
                self.art.want(ArtRequest {
                    key: key.into(),
                    kind,
                    slot,
                    path: path.into(),
                    source: ArtSource::Server,
                })
            })
            .unwrap_or_else(|| self.art.by_key(key, kind, slot))
    }

    /// Where the poster of a title in a library is.
    fn shelf_thumb(&self, key: &str) -> Option<&str> {
        if let Some((tab, index)) = self.show_position(key) {
            return self.shelf_shows(tab)[index].thumb.as_deref();
        }
        let mut items = self.shelves.iter().flat_map(|s| &s.items);
        let item = items.find(|item| item.key() == key)?;
        crate::artwork::references(item).thumb.as_deref()
    }

    fn load_room_posters(&mut self) {
        let missing: Vec<_> = self
            .rooms()
            .iter()
            .filter(|room| self.room_shelf_title(room).is_none())
            .filter_map(|room| Some((room.id.clone(), self.room_key(room)?.to_owned())))
            .collect();
        if !missing.is_empty() {
            self.send_online(Command::RoomPosters(
                Arc::downgrade(&self.rooms_request),
                missing,
            ));
        }
    }

    /// Pinned sections first, then the remaining sections in mobile/Web order.
    #[must_use]
    pub fn library_shelves(&self) -> Vec<usize> {
        let mut tabs = self.pinned_shelves();
        let mut remaining: Vec<_> = (0..self.shelves.len())
            .filter(|&i| {
                let shelf = &self.shelves[i];
                shelf.shelf_id != "recent"
                    && !tabs.contains(&i)
                    && (!shelf.items.is_empty()
                        || self.section(i).is_some()
                        || (self.live_unread && shelf.kind == MediaKind::LiveTv))
            })
            .collect();
        remaining.sort_by_key(|&i| library_rank(self.shelves[i].kind));
        tabs.extend(remaining);
        tabs
    }

    /// Whether a title is in Continue Watching, or has a resume point that puts it there.
    pub(crate) fn in_continue_watching(&self, item: &Metadata) -> bool {
        item.resume_ms() > 0
            || self
                .recent()
                .is_some_and(|s| s.items.iter().any(|i| i.key() == item.rating_key))
    }

    pub fn open_home(&mut self) {
        self.screen = Screen::Home;
        self.sidebar_page = SidebarPage::Main;
        self.library = LibraryView::empty();
        self.panel = Panel::Closed;
        self.pages.clear();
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

    pub fn open_downloads(&mut self) {
        self.screen = Screen::Library(LibraryTab::Downloads);
        self.pages.clear();
        self.panel = Panel::Closed;
    }

    pub fn open_rooms(&mut self) {
        self.screen = Screen::Rooms;
        if self.room.room_id.is_empty() {
            self.refresh_rooms();
        }
        self.panel = Panel::Closed;
        self.pages.clear();
    }

    pub(crate) fn refresh_rooms(&mut self) {
        if self.server_name.is_some() && !self.is_offline() {
            self.rooms_request = Arc::new(());
            self.send(Command::Rooms(Arc::downgrade(&self.rooms_request)));
        }
    }

    pub(crate) fn join_invitation(&mut self, index: usize) {
        let Some(id) = self.rooms().get(index).map(|room| room.id.clone()) else {
            return;
        };
        if self.joining.as_ref() == Some(&id) {
            return;
        }
        self.status.clear();
        self.send(Command::Join(id.clone()));
        // A disconnected client reports through `status` and has nothing to wait for.
        if self.status.is_empty() {
            self.joining = Some(id);
        }
    }

    pub(crate) fn is_joining(&self, room: &crate::net::Room) -> bool {
        self.joining.as_ref() == Some(&room.id)
    }

    /// Joins or opens an active Watch Together room from the Home row.
    pub fn open_home_room(&mut self, index: usize) {
        self.join_invitation(index);
    }

    /// The local seat in the current Watch Together room, if this desktop has one.
    #[must_use]
    pub fn local_seat(&self) -> Option<&Participant> {
        self.room
            .participants
            .iter()
            .find(|p| p.plex_user_id == self.room.local_user_id)
    }

    /// Only the host can start a lobby, once everyone in it is ready.
    #[must_use]
    pub fn room_can_start(&self) -> bool {
        self.room.can_start()
    }

    /// Host-only Start: resumes the room's playback through SyncPlay.
    pub fn start_room(&mut self) {
        if !self.room_can_start() {
            return;
        }
        if self.is_live() {
            self.send(Command::Pause(false));
        } else if self.is_paused() {
            self.toggle_playback();
        }
    }
    pub fn play_selected(&mut self) {
        if self.is_live() {
            if let Some(item) = self.featured_item().cloned() {
                self.play(item);
            }
        } else {
            self.select_tile(0, 0);
        }
    }

    pub(crate) fn play(&mut self, item: MediaItem) {
        self.panel = Panel::Closed;
        if self.room.room_id.is_empty() {
            self.docked = false;
            self.send(Command::Play(Box::new(item)));
        } else if self
            .player
            .as_ref()
            .is_some_and(|(_, tel)| tel.media_key == item.key())
        {
            self.expand_player();
        } else {
            self.status = "Leave Watch Together before playing another title.".into();
        }
    }

    fn live_key(&mut self, key: &Key) -> bool {
        if let Some(sign_in) = &self.sign_in
            && self.player.is_none()
            && matches!(self.panel, Panel::Closed)
        {
            match key {
                Key::Enter if matches!(sign_in, SignIn::Welcome | SignIn::Expired) => {
                    self.begin_sign_in()
                }
                Key::Enter if matches!(sign_in, SignIn::Reaching(_)) => self.try_again(),
                Key::Text(t) if t.eq_ignore_ascii_case("d") && !self.downloads.rows.is_empty() => {
                    self.panel = Panel::Downloads
                }
                _ => {}
            }
            return true;
        }
        if !matches!(self.panel, Panel::Closed) {
            return self.panel_key(key);
        }
        if self.screen == Screen::Rooms && !self.in_room() && self.player.is_none() {
            let last = self.rooms().len().saturating_sub(1);
            match key {
                Key::Up => {
                    self.invitation_cursor = self.invitation_cursor.saturating_sub(1);
                    return true;
                }
                Key::Down => {
                    self.invitation_cursor = (self.invitation_cursor + 1).min(last);
                    return true;
                }
                Key::Enter => {
                    self.join_invitation(self.invitation_cursor);
                    return true;
                }
                Key::Escape => {
                    self.open_home();
                    return true;
                }
                _ => {}
            }
        }
        if self.in_lobby()
            && self.screen == Screen::Rooms
            && (*key == Key::Enter || matches!(key, Key::Text(t) if t == " "))
        {
            self.start_room();
            return true;
        }
        if self.player_open() {
            match key {
                Key::Escape => {
                    self.close_player();
                    return true;
                }
                Key::Left | Key::Right => {
                    self.seek_relative_ms(if *key == Key::Left { -SKIP_MS } else { SKIP_MS });
                    return true;
                }
                Key::Enter => {
                    self.toggle_playback();
                    return true;
                }
                Key::Text(t) if t == " " => {
                    self.toggle_playback();
                    return true;
                }
                Key::Text(t) if matches!(t.as_str(), "1" | "2" | "3" | "4" | "5") => {
                    return true;
                }
                _ => {}
            }
        }
        match key {
            Key::Escape if !self.pages.is_empty() => self.close_page(),
            Key::Escape if matches!(self.screen, Screen::Settings | Screen::Rooms) => {
                self.open_home()
            }
            Key::Escape => {
                self.focus = FocusTarget::HeroCta;
                self.focus_visible = false;
            }
            Key::Text(t) => match t.to_ascii_lowercase().as_str() {
                "d" if !self.player_open() => self.open_downloads(),
                "n" if !self.in_room() => match self.featured_item().cloned() {
                    Some(item @ (MediaItem::Movie(_) | MediaItem::Tv(_))) => {
                        self.create_room(item, vec![])
                    }
                    _ => self.status = "Choose a movie or episode first.".into(),
                },
                "i" if !self.in_room() => self.watch_together(self.featured_item().cloned()),
                "i" if self.room.is_host() => self.invite_friends(),
                "j" if !self.in_room() => self.panel = Panel::JoinRoom(TextEdit::default()),
                "l" if self.in_room() => self.send(Command::Leave),
                "a" | "s" if self.player_open() && self.video_settings_available() => {
                    self.panel = Panel::Menu(Menu::Player(PlayerPane::Root))
                }
                "1" | "2" | "3" | "4" | "5" => {
                    if let Some(&tab) = self
                        .library_shelves()
                        .get(usize::from(t.as_bytes()[0] - b'1'))
                    {
                        self.open_library(Some(tab));
                    }
                }
                // Without a title's page, nothing on screen says what would play.
                " " if self.player.is_none() && self.open_item().is_some() => self.play_selected(),
                _ => return false,
            },
            Key::Enter if self.open_item().is_some() => self.play_selected(),
            Key::Enter => match self.focus {
                FocusTarget::ShelfTile {
                    shelf_idx,
                    tile_idx,
                } if self.focus_visible => self.activate_tile(shelf_idx, tile_idx),
                _ => return false,
            },
            Key::Up | Key::Down | Key::Left | Key::Right if self.open_item().is_none() => {
                self.move_tile(key)
            }
            _ => return false,
        }
        true
    }

    /// Keys while a menu or dialog is open. Nothing behind it may react.
    fn panel_key(&mut self, key: &Key) -> bool {
        match key {
            Key::Escape => self.dismiss_panel(),
            // Rune moves focus through the dialog itself.
            Key::Tab => return false,
            _ => {}
        }
        match (&mut self.panel, key) {
            (Panel::Search(palette), Key::Up | Key::Down) => palette.step(*key == Key::Down),
            (Panel::Search(_), Key::Enter) => self.choose_cursor(),
            _ => {}
        }
        true
    }

    /// Closes the open menu or dialog, one level at a time.
    pub(crate) fn dismiss_panel(&mut self) {
        self.panel = match std::mem::take(&mut self.panel) {
            Panel::Menu(Menu::Player(pane))
                if !matches!(pane, PlayerPane::Root | PlayerPane::Queue) =>
            {
                Panel::Menu(Menu::Player(PlayerPane::Root))
            }
            // Files being read would otherwise finish out of sight.
            Panel::AddTheme(dialog) if dialog.adding.is_some() => Panel::AddTheme(dialog),
            _ => Panel::Closed,
        };
    }

    /// How many tiles each row on screen has. A grid is one long row that wraps.
    fn tile_rows(&self) -> TileRows {
        match (self.pages.last(), self.screen) {
            (Some(Page::Titles { list, .. }), _) => TileRows::Grid(list.items.len()),
            (Some(Page::Watchlist), _) => TileRows::Grid(self.watchlist.len()),
            (Some(_), _) => TileRows::Grid(0),
            (None, Screen::Home) => TileRows::Rows(
                self.home_rows()
                    .into_iter()
                    .map(|row| match row {
                        HomeRow::WatchTogether => self.rooms().len(),
                        row => self.row_items(row).len(),
                    })
                    .collect(),
            ),
            (None, Screen::Library(LibraryTab::Catalog))
                if self.library_pivot == LibraryPivot::Library =>
            {
                TileRows::Grid(self.library.grid.items.len())
            }
            _ => TileRows::Grid(0),
        }
    }

    /// Notes where a row is scrolled to. Returns whether that reached or left an end.
    pub(crate) fn rail_scrolled(&mut self, row: &str, offset: f32, max: f32) -> bool {
        let ends = RailEnds {
            start: offset <= 1.0,
            end: offset >= max - 1.0,
        };
        let last = self.rail_ends.insert(row.to_owned(), ends);
        last.unwrap_or_default() != ends
    }

    fn move_tile(&mut self, key: &Key) {
        let current = match self.focus {
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => Some((shelf_idx, tile_idx)),
            _ => None,
        };
        let next = self
            .tile_rows()
            .step(current, key, self.grid_columns.get().max(1));
        if let Some((shelf_idx, tile_idx)) = next {
            self.focus = FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            };
        }
    }

    /// Opens a tile by its place on screen.
    pub(crate) fn activate_tile(&mut self, row: usize, index: usize) {
        let item = match (self.pages.last(), self.screen) {
            (Some(Page::Titles { list, .. }), _) => list.items.get(index).cloned(),
            (Some(Page::Watchlist), _) => return self.open_watchlist_item(index),
            (Some(_), _) => None,
            (None, Screen::Home) => match self.home_rows().get(row) {
                Some(HomeRow::WatchTogether) => return self.open_home_room(index),
                Some(HomeRow::Watchlist) => return self.open_watchlist_item(index),
                Some(&row) => self.row_items(row).get(index).cloned(),
                None => None,
            },
            (None, _) => self.library.grid.items.get(index).cloned(),
        };
        if let Some(item) = item {
            self.open_metadata(&item);
        }
    }

    /// Loads the selected media item into the playback surface and broadcasts a SyncPlay seek.
    pub fn select_tile(&mut self, shelf_idx: usize, tile_idx: usize) {
        if let Some(show) = self.shelf_shows(shelf_idx).get(tile_idx) {
            let show = Metadata::from(show);
            self.browse(shelf_idx, tile_idx);
            self.open_metadata(&show);
            return;
        }
        let Some(item) = self
            .shelves
            .get(shelf_idx)
            .and_then(|shelf| shelf.items.get(tile_idx))
            .cloned()
        else {
            return;
        };
        if self.is_live() {
            self.browse(shelf_idx, tile_idx);
            self.open_metadata(&(&item).into());
            return;
        }
        let duration = media_item_duration_ms(&item);
        let kind = item.media_kind();
        self.active_title = media_item_title(&item);
        self.active_kind = kind;
        self.show_transport_overlay = true;
        let _ = self.video.load(item.key(), kind, duration);
        let _ = self.room.local_seek(0);
    }

    /// Toggles playback through both `SyncplayMachine` and `MockVideoSurface`.
    pub fn toggle_playback(&mut self) {
        if self.is_live() {
            if !self.room.room_id.is_empty() && self.room.phase != RoomPhase::Started {
                self.start_room();
                return;
            }
            self.send(Command::Toggle);
            return;
        }
        let pos = self.video.telemetry().position_ms;
        let outcome = self.room.toggle_play_pause(pos);
        if outcome.paused {
            let _ = self.video.pause();
        } else {
            let _ = self.video.play();
        }
    }

    /// Seeks playback relative to the current position and broadcasts via `SyncplayMachine`.
    pub fn seek_relative_ms(&mut self, delta_ms: i64) {
        self.seek(SeekTarget::Relative(delta_ms));
    }

    pub(crate) fn seek(&mut self, target: SeekTarget) {
        if self.is_live() {
            self.send(Command::Seek(target));
            return;
        }
        let Some(next) = target.resolve(&self.video.telemetry()) else {
            return;
        };
        let _ = self.video.seek_ms(next);
        let _ = self.room.local_seek(next);
    }

    pub fn toggle_sidebar(&mut self) {
        self.sidebar_collapsed = !self.sidebar_collapsed;
    }

    /// Shows or hides Watch Together: the people in the room over a video, otherwise its page.
    pub fn toggle_room_panel(&mut self) {
        if self.is_offline() {
            return;
        }
        if self.player_open() {
            self.panel = match self.panel {
                Panel::Menu(Menu::Room) => Panel::Closed,
                _ => Panel::Menu(Menu::Room),
            };
        } else if self.screen == Screen::Rooms {
            self.open_home();
        } else {
            self.open_rooms();
        }
    }

    /// Whether Watch Together is on screen.
    pub fn is_room_visible(&self) -> bool {
        self.screen == Screen::Rooms || matches!(self.panel, Panel::Menu(Menu::Room))
    }

    #[must_use]
    pub fn audible_volume(&self) -> u8 {
        if self.muted { 0 } else { self.volume }
    }

    fn toggle_mute(&mut self) {
        self.set_volume(if self.muted { self.volume } else { 0 });
    }

    /// Turns the volume by a wheel over the picture: a tenth for each notch, up being louder.
    /// `points` are a trackpad's, ten to the percent.
    pub(crate) fn scroll_volume(&mut self, notches: Option<f32>, points: f32) {
        let change = notches.map_or(points / 10.0, |n| n * 10.0);
        // However little a trackpad moves, it moves the volume.
        let change = change.clamp(-10.0, 10.0);
        let change = change.abs().ceil().copysign(change) as i32;
        let level = (i32::from(self.audible_volume()) + change).clamp(0, 100);
        self.set_volume(level as u8);
    }

    /// Keep the last audible level when the slider reaches silence.
    pub fn set_volume(&mut self, percent: u8) {
        if self.audible_volume() == percent {
            return;
        }
        if percent > 0 {
            self.volume = percent.min(100);
        }
        self.muted = percent == 0;
        if self.is_live() {
            self.send(Command::Audio {
                volume: self.volume,
                muted: self.muted,
            });
        } else {
            self.video.volume = self.volume;
            self.video.muted = self.muted;
        }
    }

    /// Activates whichever UI target currently holds D-pad / keyboard focus.
    pub fn activate_focused(&mut self) {
        match self.focus {
            FocusTarget::HeroCta => {
                self.play_selected();
            }
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => {
                self.select_tile(shelf_idx, tile_idx);
            }
            FocusTarget::Transport(ctrl) => match ctrl {
                TransportControl::PlayPause => self.toggle_playback(),
                TransportControl::SeekBack => self.seek_relative_ms(-SKIP_MS),
                TransportControl::SeekForward => self.seek_relative_ms(SKIP_MS),
                TransportControl::ToggleMute => self.toggle_mute(),
                TransportControl::ToggleRoom => self.toggle_room_panel(),
            },
        }
    }

    /// Handles scripted and live keyboard / D-pad navigation. Returns `true` when consumed.
    pub fn handle_key(&mut self, key: &Key) -> bool {
        let help = matches!(key, Key::Text(t) if t == "?");
        if self.overlays.shortcuts {
            if help || *key == Key::Escape {
                self.overlays.shortcuts = false;
            }
            return true;
        }
        if matches!(self.panel, Panel::Closed) {
            if help {
                self.overlays.shortcuts = true;
                return true;
            }
            let search = *key == Key::Command('k') || matches!(key, Key::Text(t) if t == "/");
            if search && !self.player_open() && self.server_name.is_some() {
                self.begin_search();
                return true;
            }
        }
        if matches!(key, Key::Up | Key::Down | Key::Left | Key::Right | Key::Tab) {
            self.focus_visible = true;
        }
        // Tab walks through the controls on screen one by one, which Rune does itself.
        if *key == Key::Tab && self.is_live() {
            return false;
        }
        self.reveal_controls();
        if self.is_live() && self.live_key(key) {
            self.key_events_handled += 1;
            return true;
        }
        let consumed = match key {
            Key::Down => {
                self.move_vertical(1);
                true
            }
            Key::Up => {
                self.move_vertical(-1);
                true
            }
            Key::Right => {
                self.move_horizontal(1);
                true
            }
            Key::Left => {
                self.move_horizontal(-1);
                true
            }
            Key::Tab => {
                self.cycle_region();
                true
            }
            Key::Enter => {
                self.activate_focused();
                true
            }
            Key::Text(txt) => match txt.as_str() {
                " " => {
                    self.toggle_playback();
                    true
                }
                "m" | "M" => {
                    self.toggle_mute();
                    true
                }
                "r" | "R" => {
                    self.toggle_room_panel();
                    true
                }
                "p" | "P" if !self.is_live() || self.player.is_some() => {
                    self.show_transport_overlay = !self.show_transport_overlay;
                    true
                }
                "1" | "2" | "3" | "4" | "5" => {
                    if let Ok(idx) = txt.parse::<usize>()
                        && idx >= 1
                        && idx <= self.shelves.len()
                    {
                        self.focus = FocusTarget::ShelfTile {
                            shelf_idx: idx - 1,
                            tile_idx: 0,
                        };
                        return true;
                    }
                    false
                }
                _ => false,
            },
            _ => false,
        };
        if consumed {
            self.key_events_handled = self.key_events_handled.saturating_add(1);
            if !self.is_live() {
                let _ = self.video.tick(16);
            }
        }
        consumed
    }

    fn move_vertical(&mut self, dir: i32) {
        match self.focus {
            FocusTarget::HeroCta => {
                if dir > 0 && !self.shelves.is_empty() {
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx: 0,
                        tile_idx: 0,
                    };
                }
            }
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => {
                if dir < 0 {
                    if shelf_idx == 0 {
                        self.focus = FocusTarget::HeroCta;
                    } else {
                        let next_shelf = shelf_idx - 1;
                        let max_tile = self.shelves[next_shelf].items.len().saturating_sub(1);
                        self.focus = FocusTarget::ShelfTile {
                            shelf_idx: next_shelf,
                            tile_idx: tile_idx.min(max_tile),
                        };
                    }
                } else if shelf_idx + 1 < self.shelves.len() {
                    let next_shelf = shelf_idx + 1;
                    let max_tile = self.shelves[next_shelf].items.len().saturating_sub(1);
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx: next_shelf,
                        tile_idx: tile_idx.min(max_tile),
                    };
                } else if self.show_transport_overlay {
                    self.focus = FocusTarget::Transport(TransportControl::PlayPause);
                }
            }
            FocusTarget::Transport(_) => {
                if dir < 0 && !self.shelves.is_empty() {
                    let last_shelf = self.shelves.len() - 1;
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx: last_shelf,
                        tile_idx: 0,
                    };
                }
            }
        }
    }

    fn move_horizontal(&mut self, dir: i32) {
        match self.focus {
            FocusTarget::HeroCta => {}
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => {
                let len = self
                    .shelves
                    .get(shelf_idx)
                    .map_or(0, |shelf| shelf.items.len());
                if len == 0 {
                    return;
                }
                if dir < 0 {
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx,
                        tile_idx: tile_idx.saturating_sub(1),
                    };
                } else if tile_idx + 1 < len {
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx,
                        tile_idx: tile_idx + 1,
                    };
                }
            }
            FocusTarget::Transport(ctrl) => {
                let idx = TransportControl::ALL
                    .iter()
                    .position(|c| *c == ctrl)
                    .unwrap_or(0);
                let next_idx = if dir < 0 {
                    idx.saturating_sub(1)
                } else {
                    (idx + 1).min(TransportControl::ALL.len() - 1)
                };
                self.focus = FocusTarget::Transport(TransportControl::ALL[next_idx]);
            }
        }
    }

    fn cycle_region(&mut self) {
        self.focus = match self.focus {
            FocusTarget::HeroCta => FocusTarget::ShelfTile {
                shelf_idx: 0,
                tile_idx: 0,
            },
            FocusTarget::ShelfTile { .. } => {
                if self.show_transport_overlay {
                    FocusTarget::Transport(TransportControl::PlayPause)
                } else {
                    FocusTarget::HeroCta
                }
            }
            FocusTarget::Transport(_) => FocusTarget::HeroCta,
        };
    }

    /// Returns whether playback is currently paused.
    #[must_use]
    pub fn is_paused(&self) -> bool {
        self.player
            .as_ref()
            .map_or_else(|| self.video.telemetry().state, |(_, tel)| tel.state)
            == TransportState::Paused
    }
}

fn set_view_offset(item: &mut MediaItem, offset: u64) {
    match item {
        MediaItem::Movie(movie) => movie.view_offset_ms = offset,
        MediaItem::Tv(episode) => episode.view_offset_ms = offset,
        _ => {}
    }
}

/// Digits in a Plex Home PIN.
pub(crate) const PIN_LENGTH: usize = 4;
/// The speed a press and hold plays at.
const HOLD_RATE: f64 = 2.0;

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

/// The tiles arrow keys move through.
#[derive(Debug, PartialEq, Eq)]
enum TileRows {
    /// Length of each row, top to bottom.
    Rows(Vec<usize>),
    /// Length of a list that wraps.
    Grid(usize),
}

impl TileRows {
    /// The tile a key leads to, or `None` when there are no tiles. The first key lands on the
    /// first tile, and keys stop at the edges.
    fn step(
        &self,
        current: Option<(usize, usize)>,
        key: &Key,
        columns: usize,
    ) -> Option<(usize, usize)> {
        let (row, index) = match (self, current) {
            (Self::Grid(0), _) => return None,
            (Self::Grid(len), Some((_, i))) if i < *len => (0, i),
            (Self::Rows(rows), Some((r, i))) if rows.get(r).is_some_and(|len| i < *len) => (r, i),
            (Self::Grid(_), _) => return Some((0, 0)),
            (Self::Rows(rows), _) => return rows.iter().position(|len| *len > 0).map(|r| (r, 0)),
        };
        Some(match self {
            Self::Grid(len) => {
                let next = match key {
                    Key::Left => index.saturating_sub(1),
                    Key::Right => index + 1,
                    Key::Up => index.checked_sub(columns).unwrap_or(index),
                    _ if index + columns < *len => index + columns,
                    // The last row can be shorter than the one above it.
                    _ if index / columns < (len - 1) / columns => len - 1,
                    _ => index,
                };
                (0, next.min(len - 1))
            }
            Self::Rows(rows) => {
                let filled = |r: &usize| rows[*r] > 0;
                let row = match key {
                    Key::Up => (0..row).rev().find(filled).unwrap_or(row),
                    Key::Down => (row + 1..rows.len()).find(filled).unwrap_or(row),
                    _ => row,
                };
                let index = match key {
                    Key::Left => index.saturating_sub(1),
                    Key::Right => index + 1,
                    _ => index,
                };
                (row, index.min(rows[row] - 1))
            }
        })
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
        MediaKind::Movie => "MOVIE",
        MediaKind::Tv => "TV",
        MediaKind::LiveTv => "LIVE",
        MediaKind::Music => "MUSIC",
        MediaKind::Photo => "PHOTO",
    }
}

fn demo_shelves() -> Vec<LibraryShelf> {
    let server = String::from("pms-home-theater-01");
    vec![
        LibraryShelf {
            shelf_id: String::from("shelf-movies"),
            title: String::from("Movies & Cinema"),
            kind: MediaKind::Movie,
            items: vec![
                MediaItem::Movie(MovieItem {
                    rating_key: String::from("movie-blade-runner-2049"),
                    server_machine_id: server.clone(),
                    title: String::from("Blade Runner 2049"),
                    original_title: None,
                    year: Some(2017),
                    duration_ms: 9_780_000,
                    view_offset_ms: 1_845_000,
                    summary: Some(String::from("Officer K uncovers a long-buried secret.")),
                    content_rating: Some(String::from("R")),
                    genres: vec![String::from("Sci-Fi")],
                    part_key: String::from("/library/parts/101/file.mkv"),
                    artwork: ArtworkRef::default(),
                }),
                MediaItem::Movie(MovieItem {
                    rating_key: String::from("movie-dune-part-two"),
                    server_machine_id: server.clone(),
                    title: String::from("Dune: Part Two"),
                    original_title: None,
                    year: Some(2024),
                    duration_ms: 9_960_000,
                    view_offset_ms: 4_120_000,
                    summary: Some(String::from("Paul Atreides unites with the Fremen.")),
                    content_rating: Some(String::from("PG-13")),
                    genres: vec![String::from("Sci-Fi")],
                    part_key: String::from("/library/parts/102/file.mkv"),
                    artwork: ArtworkRef::default(),
                }),
                MediaItem::Movie(MovieItem {
                    rating_key: String::from("movie-akira"),
                    server_machine_id: server.clone(),
                    title: String::from("Akira"),
                    original_title: None,
                    year: Some(1988),
                    duration_ms: 7_440_000,
                    view_offset_ms: 0,
                    summary: Some(String::from("Neo-Tokyo in 2019.")),
                    content_rating: Some(String::from("R")),
                    genres: vec![String::from("Animation")],
                    part_key: String::from("/library/parts/103/file.mkv"),
                    artwork: ArtworkRef::default(),
                }),
            ],
        },
        LibraryShelf {
            shelf_id: String::from("shelf-tv-live"),
            title: String::from("TV, Live TV, Music & Photos"),
            kind: MediaKind::Tv,
            items: vec![
                MediaItem::Tv(TvEpisode {
                    rating_key: String::from("tv-severance-s02e01"),
                    server_machine_id: server.clone(),
                    series_rating_key: String::from("series-severance"),
                    season_rating_key: String::from("season-severance-2"),
                    series_title: String::from("Severance"),
                    season_index: 2,
                    episode_index: 1,
                    title: String::from("Hello, Ms. Cobel"),
                    duration_ms: 3_120_000,
                    view_offset_ms: 1_560_000,
                    next_episode_rating_key: Some(String::from("tv-severance-s02e02")),
                    part_key: String::from("/library/parts/201/file.mkv"),
                    artwork: ArtworkRef::default(),
                }),
                MediaItem::LiveTv(LiveTvChannel {
                    channel_key: String::from("live-ch-4-1"),
                    server_machine_id: server.clone(),
                    number: String::from("4.1"),
                    call_sign: String::from("KRON-HD"),
                    title: String::from("Evening News Live"),
                    is_hd: true,
                    artwork: ArtworkRef::default(),
                }),
                MediaItem::Music(MusicTrack {
                    rating_key: String::from("music-time-hans-zimmer"),
                    server_machine_id: server.clone(),
                    artist_rating_key: String::from("artist-zimmer"),
                    album_rating_key: String::from("album-inception"),
                    artist_name: String::from("Hans Zimmer"),
                    album_title: String::from("Inception OST"),
                    title: String::from("Time (FLAC 24-bit)"),
                    disc_number: 1,
                    track_number: 12,
                    duration_ms: 275_000,
                    codec: AudioCodec::Flac,
                    lossless: true,
                    sample_rate_hz: Some(96_000),
                    bit_depth: Some(24),
                    part_key: String::from("/library/parts/301/file.flac"),
                    artwork: ArtworkRef::default(),
                }),
                MediaItem::Photo(PhotoItem {
                    rating_key: String::from("photo-kyoto-dusk"),
                    server_machine_id: server,
                    album_rating_key: Some(String::from("album-japan-2026")),
                    title: String::from("Kyoto Dusk"),
                    width: 6000,
                    height: 4000,
                    captured_at_ms: Some(1_760_000_000_000),
                    camera_make: Some(String::from("Leica")),
                    camera_model: Some(String::from("Q3")),
                    mime_type: String::from("image/jpeg"),
                    part_key: String::from("/library/parts/401/photo.jpg"),
                    artwork: ArtworkRef::default(),
                }),
            ],
        },
    ]
}

#[cfg(test)]
mod tests;
