//! Desktop application state driven by `mpx-core-rs` and `mpx-protocol`.

use crate::{
    artwork::{ArtSlot, TileRequest, references},
    catalog::{
        Catalog, Collection, Entry, PlaybackDetails, Playlist, PlaylistType, SectionHub,
        WatchlistItem,
    },
    downloads::{Saved, Scope},
    in_window::{InWindowPlayer, LivePlayer, Setting},
    live::{Command, Controller, Installed, LibraryCommand, SectionContent, Update},
    net::{Client, PinnedSource},
    playback::PlaybackTelemetry,
    servers::{Libraries, Server, ServerLibrary, SidebarPin},
};
use mpx_core_rs::{LobbyMachine, SyncplayEvent, SyncplayMachine, SyncplayOutcome};
use mpx_protocol::{
    ArtworkRef, AudioCodec, ClientCapabilities, DriftConfig, LibraryShelf, LiveTvChannel,
    LobbyStartPolicy, MediaItem, MediaKind, MovieItem, MusicTrack, Participant, PhotoItem,
    TierProfile, TvEpisode,
};
use rune::Key;
use std::{collections::HashMap, sync::Arc};

use crate::playback::{
    MockVideoSurface, PlaybackBackend, PlaybackError, SeekTarget, TransportState,
};

/// How far the skip buttons, arrow keys and scrubber steps move, shared with Web.
pub const SKIP_MS: i64 = 10_000;

/// Tiles in one Home shelf. Its heading opens the rest in Library.
const HOME_TILES: usize = 24;

/// What the sign-in screen shows while no library is installed.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum SignIn {
    /// Reaching Plex with a saved login or an approved PIN.
    Connecting,
    RequestingPin,
    /// Waiting for this code to be entered at plex.tv/link.
    Pin(String),
    PinExpired,
    /// Signed out, canceled or failed. Nothing is in flight.
    Idle,
}

/// View of one library, picked in the header as on Web.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub enum LibraryPivot {
    Recommended,
    #[default]
    Library,
    Collections,
    Playlists,
}

impl LibraryPivot {
    pub const ALL: [Self; 4] = [
        Self::Recommended,
        Self::Library,
        Self::Collections,
        Self::Playlists,
    ];

    #[must_use]
    pub const fn label(self) -> &'static str {
        match self {
            Self::Recommended => "Recommended",
            Self::Library => "Library",
            Self::Collections => "Collections",
            Self::Playlists => "Playlists",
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
    RoomSeat { seat_idx: usize },
    Transport(TransportControl),
}

/// Top-level destination in the centered navigation pill, shared with iOS, Android, and Web.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Screen {
    Home,
    Library(LibraryTab),
    Rooms,
}

/// Underline tab inside [`Screen::Library`]. `Catalog` shows the shelf at `selection.0`.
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

/// Watch state of a title, which decides the mark actions its details offer.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WatchState {
    Unwatched,
    InProgress,
    Watched,
}

impl WatchState {
    const fn new(watched: bool, progressed: bool) -> Self {
        match (watched, progressed) {
            (true, _) => Self::Watched,
            (false, true) => Self::InProgress,
            (false, false) => Self::Unwatched,
        }
    }

    #[must_use]
    pub const fn can_mark_watched(self) -> bool {
        !matches!(self, Self::Watched)
    }

    #[must_use]
    pub const fn can_mark_unwatched(self) -> bool {
        !matches!(self, Self::Unwatched)
    }
}

/// Library grid ordering over the items loaded for a shelf, mirroring Web's sort picker.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub enum LibrarySort {
    /// Server order (`addedAt:desc`).
    #[default]
    RecentlyAdded,
    TitleAz,
    /// Newest release year first; items without a year keep server order at the end.
    Year,
}

impl LibrarySort {
    #[must_use]
    pub const fn label(self) -> &'static str {
        match self {
            Self::RecentlyAdded => "Recently Added",
            Self::TitleAz => "Title A-Z",
            Self::Year => "Year",
        }
    }

    #[must_use]
    pub const fn next(self) -> Self {
        match self {
            Self::RecentlyAdded => Self::TitleAz,
            Self::TitleAz => Self::Year,
            Self::Year => Self::RecentlyAdded,
        }
    }
}

/// Title used for A-Z ordering: the series for episodes, otherwise the item title.
fn sort_title(item: &MediaItem) -> String {
    match item {
        MediaItem::Tv(ep) => ep.series_title.to_lowercase(),
        _ => media_item_title(item).to_lowercase(),
    }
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

#[derive(Clone, Copy, PartialEq, Eq)]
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

    pub fn can_start(&self) -> bool {
        self.phase == RoomPhase::Lobby
            && self.is_host()
            && self.lobby.can_start_playback()
            && self.participants.iter().all(|p| p.is_present && p.is_ready)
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

#[derive(Default)]
enum Input {
    #[default]
    Browse,
    Join(String),
    Pin(String, String),
    Search(String),
    Playlist(String, PlaylistType, String),
}

#[derive(Default)]
pub(crate) enum Panel {
    #[default]
    Closed,
    Downloads,
    Servers,
    Profiles(Vec<crate::net::Profile>),
    AddToPlaylist(String, PlaylistType, Vec<Playlist>),
    Playlist(Playlist),
    ConfirmDelete(Playlist),
    Watchlist(WatchlistItem),
    /// Less common actions for the open title, anchored to its More button.
    TitleActions,
    FriendsLoading,
    Friends {
        users: Vec<crate::net::User>,
        selected: std::collections::BTreeSet<u64>,
    },
    Speed,
    Settings,
    List {
        title: String,
        entries: std::sync::Arc<Vec<Entry>>,
        thumbnails: crate::artwork::ArtworkCache,
        cursor: usize,
    },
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
    activity: Option<std::time::Instant>,
}

impl Cinema {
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

/// Hubs, collections and playlists of the open library. `None` while the server lists them.
#[derive(Default)]
pub(crate) struct SectionBrowse {
    index: Option<usize>,
    request: Arc<()>,
    pub hubs: Option<Vec<SectionHub>>,
    pub collections: Option<Vec<Collection>>,
    pub playlists: Option<Vec<Playlist>>,
}

impl SectionBrowse {
    /// A library the server keeps no extras for, such as Live TV from a tuner.
    fn empty() -> Self {
        Self {
            hubs: Some(vec![]),
            collections: Some(vec![]),
            playlists: Some(vec![]),
            ..Default::default()
        }
    }
}

/// Desktop application state and Rune input routing.
pub struct DesktopState {
    mode: Mode,
    local: Option<Box<LocalPlayback>>,
    pub downloads: Downloads,
    input: Input,
    wake: Option<rune::Waker>,
    mcp: Option<crate::mcp::Control>,
    pub(crate) panel: Panel,
    pub(crate) overlays: crate::overlays::Overlays,
    pub(crate) cinema: Cinema,
    shows: HashMap<String, Vec<crate::catalog::Show>>,
    sections: HashMap<String, Arc<PinnedSource>>,
    catalog_id: uuid::Uuid,
    pub(crate) section_browse: SectionBrowse,
    discover_ids: HashMap<String, String>,
    watchlist_request: Arc<()>,
    pub(crate) watchlist: Vec<WatchlistItem>,
    /// The account's pins on every server, in Plex order.
    pinned_sources: Vec<PinnedSource>,
    /// Whether a pin change was saved since the catalog loaded, making `pinned_sources` newer
    /// than what a server switch already in flight has read.
    pins_edited: bool,
    pub(crate) pending_pin: Option<Arc<PinnedSource>>,
    pub(crate) synopses: crate::catalog::Synopses,
    picked: Option<Box<MediaItem>>,
    pending_room: Option<String>,
    /// `None` once a library is installed.
    pub sign_in: Option<SignIn>,
    pub(crate) invitations: Option<Vec<crate::net::Room>>,
    pub(crate) invitation_cursor: usize,
    /// Every verified server, owned first, with its libraries for the More page.
    pub servers: Vec<Server>,
    servers_request: Arc<()>,
    /// Plex account the servers and pins belong to.
    account: Option<u64>,
    /// Library on another server being opened, until that server connects or fails.
    opening: Option<Arc<PinnedSource>>,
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
    pub details: bool,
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
    /// Server-reported item counts per library shelf; zero means unknown.
    library_totals: Vec<usize>,
    pub library_sort: LibrarySort,
    pub library_pivot: LibraryPivot,
    pub light_mode: bool,
    pub screen: Screen,
    pub show_room_panel: bool,
    pub sidebar_collapsed: bool,
    pub sidebar_page: SidebarPage,
    pub show_transport_overlay: bool,
    pub active_title: String,
    pub active_subtitle: String,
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
            input: Input::Browse,
            mcp: None,
            wake: None,
            panel: Panel::Closed,
            overlays: Default::default(),
            cinema: Cinema::default(),
            shows: HashMap::new(),
            sections: HashMap::new(),
            catalog_id: uuid::Uuid::nil(),
            section_browse: Default::default(),
            discover_ids: HashMap::new(),
            watchlist_request: Arc::new(()),
            watchlist: vec![],
            pinned_sources: vec![],
            pins_edited: false,
            pending_pin: None,
            synopses: Default::default(),
            picked: None,
            pending_room: None,
            sign_in: None,
            invitations: None,
            invitation_cursor: 0,
            servers: vec![],
            servers_request: Arc::new(()),
            account: None,
            opening: None,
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
            details: false,
            player: None,
            docked: false,
            volume: video.volume,
            muted: video.muted,
            shelves,
            room,
            video,
            focus: FocusTarget::HeroCta,
            focus_visible: false,
            library_totals: vec![],
            library_sort: LibrarySort::RecentlyAdded,
            library_pivot: LibraryPivot::Library,
            light_mode: false,
            screen: Screen::Home,
            show_room_panel: true,
            sidebar_collapsed: false,
            sidebar_page: SidebarPage::Main,
            show_transport_overlay: true,
            active_title: String::from("Blade Runner 2049"),
            active_subtitle: String::from("4K HDR10 · Direct Play · SyncPlay Active"),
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
        // A saved login may exist, so only a client without one is certain to need a PIN.
        state.sign_in = Some(if token.is_some() || client.credentials.is_some() {
            SignIn::Connecting
        } else {
            SignIn::RequestingPin
        });
        state.mode = Mode::Starting(client, token);
        state.shelves.clear();
        state.room = WatchTogetherState::empty("", &[]);
        state.active_title = "Multiplex".into();
        state.active_subtitle.clear();
        state.show_room_panel = false;
        state.show_transport_overlay = false;
        state
    }

    pub fn join_on_launch(&mut self, url: &str) -> crate::net::Result<()> {
        self.pending_room = Some(crate::net::room_url_id(url)?);
        Ok(())
    }
    pub(crate) fn profile(&mut self, uuid: String, protected: bool) {
        self.panel = Panel::Closed;
        if protected {
            self.input = Input::Pin(uuid, String::new());
        } else {
            self.send(Command::Profile(uuid, None));
        }
    }
    pub fn offline(path: &std::path::Path) -> crate::net::Result<Self> {
        let (title, url) = crate::downloads::open(path)?;
        let mut state = Self::demo();
        state.room = WatchTogetherState::empty("", &[]);
        state.show_room_panel = false;
        state.shelves.clear();
        state.active_title = title.clone();
        state.active_subtitle = "Offline".into();
        state.mode = Mode::Offline;
        state.start_local(title, url, None)?;
        Ok(state)
    }
    pub(crate) fn is_offline(&self) -> bool {
        self.local.is_some() || matches!(self.mode, Mode::Offline)
    }
    pub(crate) fn play_download(&mut self, key: &str) {
        if self.downloads.verifying.is_some() || self.player.is_some() {
            return;
        }
        let Some(saved) = self.downloads.rows.iter().find(|s| s.key == key).cloned() else {
            return;
        };
        if !self.room.room_id.is_empty() {
            self.status = "Leave Watch Together before playing a download.".into();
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
            player,
            saved,
            checkpoint: std::time::Instant::now(),
        }));
        self.show_room_panel = false;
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
        self.panel = Panel::Downloads;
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
        if self.is_offline() {
            self.cinema.surface.set_waker(wake.clone());
        }
        if let Mode::Starting(client, token) = &mut self.mode {
            self.mode = Mode::Online(Controller::start(client.clone(), token.take(), wake));
        }
    }

    /// Whether the player fills the window, rather than being closed or docked under the library.
    pub(crate) fn player_open(&self) -> bool {
        self.player.is_some() && !self.docked
    }

    pub(crate) fn is_docked(&self) -> bool {
        self.docked
    }

    /// Leaves the player. A Watch Together room outlives it: only Leave Room ends that.
    pub(crate) fn close_player(&mut self) {
        if self.room.room_id.is_empty() {
            self.send(Command::Close);
            return;
        }
        self.docked = true;
        self.show_room_panel = true;
        self.show_transport_overlay = true;
        self.panel = Panel::Closed;
        let (shelf_idx, tile_idx) = self.selection;
        self.focus = FocusTarget::ShelfTile {
            shelf_idx,
            tile_idx,
        };
    }

    pub(crate) fn expand_player(&mut self) {
        self.docked = false;
        self.reveal_controls();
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
            && matches!(self.input, Input::Browse)
            && matches!(self.panel, Panel::Closed)
            && matches!(key,Key::Text(t) if t.eq_ignore_ascii_case("f"))
    }
    fn update_chrome(&mut self) -> bool {
        let Some((_, tel)) = &self.player else {
            return false;
        };
        let previous = self.show_transport_overlay;
        if self.docked {
            self.show_transport_overlay = true;
        } else if tel.state != TransportState::Playing
            || !matches!(self.panel, Panel::Closed)
            || self.show_room_panel
            || !matches!(self.input, Input::Browse)
        {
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
        handled |= self.poll_local();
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
                        if matches!(self.panel, Panel::FriendsLoading) {
                            self.panel = Panel::Closed;
                        }
                    }
                    self.status = message;
                }
                // A code that arrives after Cancel is not shown.
                Update::SignIn(SignIn::Pin(_)) if self.sign_in == Some(SignIn::Idle) => {}
                Update::SignIn(next) => {
                    // An automatic retry keeps the reason for the last failure on screen.
                    if next != SignIn::RequestingPin {
                        self.status.clear();
                    }
                    self.sign_in = Some(next);
                }
                Update::SignInFailed(client, message) => {
                    self.mode = Mode::SignedOut(client);
                    self.sign_in = Some(SignIn::Idle);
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
                            if self.screen == Screen::Rooms || self.show_room_panel {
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
                    let downloads = matches!(self.panel, Panel::Downloads);
                    let page = self.sidebar_page;
                    self.adopt_servers(servers, active, account, catalog, art);
                    self.load_watchlist();
                    self.refresh_rooms();
                    if downloads {
                        self.panel = Panel::Downloads;
                    }
                    self.sync_downloads();
                    if let Some(key) = open {
                        self.sidebar_page = page;
                        match self.shelves.iter().position(|s| s.shelf_id == key) {
                            Some(shelf) => self.open_library(Some(shelf)),
                            None => {
                                self.status = format!(
                                    "That library is no longer on {}. Showing Home instead.",
                                    self.server_name.as_deref().unwrap_or("this server")
                                )
                            }
                        }
                    }
                    if let Some(id) = self.pending_room.take() {
                        self.show_room_panel = true;
                        self.send(Command::Join(id));
                    }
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
                Update::Section(request, content) => {
                    if request.upgrade().is_none() {
                        continue;
                    }
                    let error = match content {
                        SectionContent::Hubs(result) => {
                            settle(&mut self.section_browse.hubs, result)
                        }
                        SectionContent::Collections(result) => {
                            settle(&mut self.section_browse.collections, result)
                        }
                        SectionContent::Playlists(result) => {
                            settle(&mut self.section_browse.playlists, result)
                        }
                    };
                    if let Some(error) = error {
                        self.status = error.to_string();
                    }
                    self.load_section_tiles();
                }
                Update::ChoosePlaylist(key, kind, lists) => {
                    if self.featured_item().is_some_and(|item| item.key() == key) {
                        self.panel = Panel::AddToPlaylist(key, kind, lists);
                    }
                }
                Update::PlaylistsChanged(message) => {
                    self.status = message;
                    self.load_section();
                }
                Update::Watchlist(request, result) => {
                    // Discover is optional. Keep Home usable if it is offline.
                    if request.upgrade().is_some()
                        && let Ok(items) = result
                    {
                        self.watchlist = items;
                        self.load_watchlist_tiles();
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
                        if self.selection.0 == i {
                            self.browse(if i < self.shelves.len() { i } else { 0 }, 0);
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
                    // The next step is almost always another sign-in, so have a code ready. The
                    // emulator approves its own codes, which would undo the sign-out.
                    let prefetch = !client.is_emulator();
                    self.mode = Mode::SignedOut(client);
                    self.sign_in = Some(SignIn::Idle);
                    self.status.clear();
                    self.screen = Screen::Home;
                    self.details = false;
                    self.docked = false;
                    self.creating_room = false;
                    self.server_name = None;
                    self.user_name = None;
                    self.servers.clear();
                    self.servers_request = Arc::new(());
                    self.account = None;
                    self.opening = None;
                    self.active_server = None;
                    self.machine_id = None;
                    self.rooms_request = Arc::new(());
                    self.joining = None;
                    self.shows.clear();
                    self.sections.clear();
                    self.section_browse = Default::default();
                    self.discover_ids.clear();
                    self.watchlist.clear();
                    self.watchlist_request = Arc::new(());
                    self.pinned_sources.clear();
                    self.pending_pin = None;
                    self.library_totals.clear();
                    self.synopses.clear();
                    self.picked = None;
                    self.shelves.clear();
                    self.guide.clear();
                    self.watched.clear();
                    self.panel = Panel::Closed;
                    self.input = Input::Browse;
                    self.sidebar_page = SidebarPage::Main;
                    self.invitations = None;
                    self.room = WatchTogetherState::empty("", &[]);
                    self.show_room_panel = false;
                    self.art = Default::default();
                    self.active_title = "Multiplex".into();
                    self.active_subtitle.clear();
                    if prefetch {
                        self.begin_sign_in();
                    }
                }
                Update::Profiles(users) => self.show_profiles(users),
                // The picker may have been closed while the list was on its way.
                Update::Friends(users) if matches!(self.panel, Panel::FriendsLoading) => {
                    self.show_friends(users)
                }
                Update::Friends(_) => {}
                Update::Dismissed => self.cinema.details.next = None,
                Update::Thumbnails(list, art) => {
                    if let Panel::List {
                        entries,
                        thumbnails,
                        ..
                    } = &mut self.panel
                        && list.ptr_eq(&std::sync::Arc::downgrade(entries))
                    {
                        thumbnails.extend(art);
                    }
                }
                Update::Entries(title, entries) => {
                    self.panel = Panel::List {
                        thumbnails: Default::default(),
                        title,
                        entries,
                        cursor: 0,
                    }
                }
                Update::Watched(key, watched) => {
                    self.apply_watched(&key, watched);
                }
                Update::Recent(shelf, synopses, art) => {
                    // Section hubs also carry playback offsets and Continue Watching rows.
                    self.load_section();
                    self.art.extend(art);
                    self.synopses = synopses;
                    let open = (self.selection.0 >= self.library_totals.len())
                        .then(|| Some((self.featured_item()?.key().to_owned(), self.details)))
                        .flatten();
                    self.shelves.truncate(self.library_totals.len());
                    if let Some(shelf) = shelf {
                        for item in &shelf.items {
                            self.set_offset(item.key(), crate::catalog::resume_ms(item));
                        }
                        self.shelves.push(shelf);
                    }
                    if self.selection.0 >= self.library_totals.len() {
                        self.browse(
                            if self.shelves.len() > self.library_totals.len() {
                                self.library_totals.len()
                            } else {
                                0
                            },
                            0,
                        );
                        // Keep the open title open while it is still in Continue Watching.
                        if let Some((key, details)) = open
                            && let Some(index) = self
                                .shelves
                                .get(self.selection.0)
                                .and_then(|s| s.items.iter().position(|i| i.key() == key))
                        {
                            self.browse(self.selection.0, index);
                            self.details = details;
                        }
                    }
                }
                Update::Details(details, surface) => {
                    if let Some(wake) = &self.wake {
                        surface.set_waker(wake.clone());
                    }
                    self.cinema = Cinema::new(surface, details);
                    self.panel = Panel::Closed;
                }
                Update::Setting(Setting::Speed(_)) => self.panel = Panel::Closed,
                Update::Setting(setting) => self.cinema.apply_setting(setting),
                Update::Room(room) => {
                    if self.room.room_id != room.room_id {
                        self.show_room_panel = !room.room_id.is_empty();
                        self.invitations = None;
                        self.rooms_request = Arc::new(());
                        self.joining = None;
                        self.creating_room = false;
                        self.docked = false;
                        if room.room_id.is_empty()
                            && matches!(self.screen, Screen::Home | Screen::Rooms)
                        {
                            self.refresh_rooms();
                        }
                    }
                    // The host started: everyone's player comes back to the front.
                    if self.room.phase == RoomPhase::Lobby && room.phase == RoomPhase::Started {
                        self.docked = false;
                    }
                    self.room = *room;
                }
                Update::Stopped => {
                    self.docked = false;
                    self.input = Input::Browse;
                    self.show_transport_overlay = false;
                    self.player = None;
                    self.cinema = Cinema::default();
                    self.panel = Panel::Closed;
                    self.browse(self.selection.0, self.selection.1);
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
        account: u64,
        mut catalog: Catalog,
        art: crate::artwork::ArtworkCache,
    ) {
        let mut pending = None;
        if self.account == Some(account) {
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
        self.sign_in = None;
        self.panel = Panel::Closed;
        self.input = Input::Browse;
        self.sidebar_page = SidebarPage::Main;
        self.invitations = None;
        self.rooms_request = Arc::new(());
        self.joining = None;
        self.library_pivot = LibraryPivot::Library;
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
        self.discover_ids = catalog.discover_ids;
        self.section_browse = Default::default();
        self.watchlist.clear();
        self.pinned_sources = catalog.pinned_sources.unwrap_or_default();
        self.pins_edited = false;
        self.pending_pin = None;
        self.opening = None;
        self.synopses = catalog.synopses;
        self.picked = None;
        self.watched = catalog.watched;
        self.art = art;
        self.server_name = catalog.server_name;
        self.user_name = catalog.user_name;
        self.shelves = catalog.shelves;
        self.guide = catalog.guide;
        self.library_totals = catalog.totals;
        self.screen = Screen::Home;
        self.status.clear();
        let first = self
            .shelves
            .iter()
            .position(|s| !s.items.is_empty() || self.shows.contains_key(&s.shelf_id))
            .unwrap_or(0);
        let first = self
            .shelves
            .iter()
            .position(|s| s.shelf_id == "recent")
            .unwrap_or(first);
        self.browse(first, 0);
    }

    /// The selected catalog item, whose details open: the live selection, or the demo title.
    #[must_use]
    pub fn featured_item(&self) -> Option<&MediaItem> {
        if !self.shelf_shows(self.selection.0).is_empty() {
            return self.picked.as_deref();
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

    pub(crate) fn featured_show(&self) -> Option<&crate::catalog::Show> {
        if self.picked.is_none() {
            self.shelf_shows(self.selection.0).get(self.selection.1)
        } else {
            None
        }
    }
    pub fn quality(&self) -> crate::quality::Quality {
        self.cinema.quality
    }
    pub fn is_live(&self) -> bool {
        !matches!(self.mode, Mode::Demo)
    }
    pub fn has_active_prompt(&self) -> bool {
        !self.status.is_empty() || !matches!(self.input, Input::Browse)
    }

    pub fn prompt(&self) -> String {
        match &self.input {
            Input::Playlist(_, _, title) => format!("New playlist  {title}_    Enter to create"),
            Input::Search(q) => format!("Search  {q}_    Enter to search"),
            Input::Pin(_, pin) => format!(
                "Plex Home PIN   {}_    Enter to switch",
                "•".repeat(pin.len())
            ),
            Input::Join(id) => format!("Room ID  {id}_    Enter to join"),
            Input::Browse => self.status.clone(),
        }
    }
    fn set_offset(&mut self, key: &str, offset: u64) {
        for item in self
            .shelves
            .iter_mut()
            .flat_map(|s| &mut s.items)
            .chain(self.picked.as_deref_mut())
            .filter(|i| i.key() == key)
        {
            match item {
                MediaItem::Movie(m) => m.view_offset_ms = offset,
                MediaItem::Tv(e) => e.view_offset_ms = offset,
                _ => {}
            }
        }
    }
    /// Applies a scrobble or unscrobble to every loaded copy of a title: its shelf tiles, the
    /// open details, and, for TV, the episode counts that decide the series' own state.
    fn apply_watched(&mut self, key: &str, watched: bool) {
        let episodes: Vec<(String, String)> = self
            .shelves
            .iter()
            .flat_map(|s| &s.items)
            .chain(self.picked.as_deref())
            .filter_map(|item| match item {
                MediaItem::Tv(ep) => Some((ep.rating_key.clone(), ep.series_rating_key.clone())),
                _ => None,
            })
            .collect();
        if let Some(show) = self.show_mut(key) {
            show.viewed_leaf_count = if watched { show.leaf_count } else { 0 };
            for (episode, _) in episodes.iter().filter(|(_, series)| series == key) {
                self.set_watched(episode, watched);
            }
        } else if self.set_watched(key, watched)
            && let Some((_, series)) = episodes.iter().find(|(episode, _)| episode == key)
            && let Some(show) = self.show_mut(series)
        {
            show.viewed_leaf_count = if watched {
                (show.viewed_leaf_count + 1).min(show.leaf_count)
            } else {
                show.viewed_leaf_count.saturating_sub(1)
            };
        }
    }

    fn show_mut(&mut self, key: &str) -> Option<&mut crate::catalog::Show> {
        self.shows.values_mut().flatten().find(|s| s.key == key)
    }

    /// Records a movie or episode mark and drops its resume point. Returns whether the mark changed.
    fn set_watched(&mut self, key: &str, watched: bool) -> bool {
        self.set_offset(key, 0);
        if watched {
            self.watched.insert(key.to_owned())
        } else {
            self.watched.remove(key)
        }
    }

    pub(crate) fn begin_search(&mut self) {
        self.panel = Panel::Closed;
        self.input = Input::Search(String::new());
    }
    pub(crate) fn search_text(&self) -> Option<&str> {
        if let Input::Search(q) = &self.input {
            Some(q)
        } else {
            None
        }
    }
    fn entry_position(&self, item: &MediaItem) -> Option<(usize, usize)> {
        if let MediaItem::Tv(ep) = item
            && let Some(position) = self.show_position(&ep.series_rating_key)
        {
            return Some(position);
        }
        let kind = item.media_kind();
        let mut candidates = self
            .shelves
            .iter()
            .enumerate()
            .filter(|(_, shelf)| shelf.shelf_id != "recent" && shelf.kind == kind);
        if let Some((tab, _)) = candidates
            .clone()
            .find(|(_, s)| s.items.iter().any(|i| i.key() == item.key()))
        {
            return Some((tab, 0));
        }
        // A child response may omit the series ID. Keep its episode on the selected poster.
        if candidates.clone().any(|(tab, _)| tab == self.selection.0) {
            return Some(self.selection);
        }
        candidates.next().map(|(tab, _)| (tab, 0))
    }

    pub(crate) fn choose_entry(&mut self, index: usize) {
        let Panel::List { entries, .. } = &self.panel else {
            return;
        };
        if let Some(entry) = entries.get(index).cloned() {
            self.open_entry(entry);
        }
    }

    /// Opens a folder's children in the picker, or a title's details.
    pub(crate) fn open_entry(&mut self, entry: Entry) {
        match entry {
            Entry::Folder { key, title } => self.send(Command::Children(key, title)),
            Entry::Playable(item, info) => {
                self.screen = Screen::Library(LibraryTab::Catalog);
                // The entry is the server's latest word on this title, in both directions.
                if info.watched {
                    self.watched.insert(item.key().to_owned());
                } else {
                    self.watched.remove(item.key());
                }
                let Some((tab, index)) = self.entry_position(&item) else {
                    return;
                };
                if !self.shelf_shows(tab).is_empty() {
                    self.browse(tab, index);
                    self.active_title = media_item_title(&item);
                    self.active_subtitle = media_item_subtitle(&item);
                    self.picked = Some(item);
                    self.details = true;
                    return;
                }
                let Some(shelf) = self.shelves.get_mut(tab) else {
                    return;
                };
                let index = if let Some(i) = shelf.items.iter().position(|i| i.key() == item.key())
                {
                    shelf.items[i] = *item;
                    i
                } else {
                    shelf.items.push(*item);
                    shelf.items.len() - 1
                };
                // The TV shelf keeps one poster per series. Show the episode
                // selected in the picker on that poster.
                let index = if let Some(MediaItem::Tv(ep)) = shelf.items.get(index)
                    && !ep.series_rating_key.is_empty()
                {
                    let first=shelf.items.iter().position(|item|matches!(item, MediaItem::Tv(other) if other.series_rating_key==ep.series_rating_key)).unwrap_or(index);
                    shelf.items.swap(first, index);
                    first
                } else {
                    index
                };
                self.panel = Panel::Closed;
                self.browse(tab, index);
                self.details = true;
            }
        }
    }

    /// Asks Plex for a new PIN, restarting the client if it was signed out.
    pub(crate) fn begin_sign_in(&mut self) {
        self.status.clear();
        if let Mode::SignedOut(client) = &self.mode {
            let Some(wake) = self.wake.clone() else {
                return;
            };
            self.mode = Mode::Online(Controller::start(client.clone(), None, wake));
        } else {
            self.send_online(Command::RetryPin);
        }
        self.sign_in = Some(SignIn::RequestingPin);
    }

    pub(crate) fn cancel_sign_in(&mut self) {
        self.status.clear();
        self.send_online(Command::CancelPin);
        self.sign_in = Some(SignIn::Idle);
    }

    pub fn toggle_theme(&mut self) {
        self.light_mode = !self.light_mode;
    }

    /// Render downloaded playback without opening a file or a native pipeline in headless mode.
    pub fn hydrate_offline_player(&mut self, title: String, telemetry: PlaybackTelemetry) {
        self.mode = Mode::Offline;
        self.show_transport_overlay = true;
        self.show_room_panel = false;
        self.player = Some((title, telemetry));
    }

    pub fn show_profiles(&mut self, users: Vec<crate::net::Profile>) {
        self.panel = Panel::Profiles(users);
    }

    pub fn show_invitations(&mut self, rooms: Vec<crate::net::Room>) {
        self.invitation_cursor = 0;
        self.invitations = Some(rooms);
    }

    pub fn show_friends(&mut self, mut users: Vec<crate::net::User>) {
        users.retain(|u| {
            !self
                .room
                .participants
                .iter()
                .any(|p| p.plex_user_id == u.id)
        });
        self.panel = Panel::Friends {
            users,
            selected: Default::default(),
        };
    }

    pub(crate) fn toggle_friend(&mut self, id: u64) {
        if let Panel::Friends { selected, .. } = &mut self.panel
            && !selected.remove(&id)
        {
            selected.insert(id);
        }
    }

    pub(crate) fn invite_selected(&mut self) {
        let Panel::Friends { users, selected } = std::mem::take(&mut self.panel) else {
            return;
        };
        if self.room.room_id.is_empty() {
            self.create_room(selected.into_iter().collect());
        } else if self.room.is_host() && !selected.is_empty() {
            self.send(Command::Invite(
                self.room.room_id.clone(),
                users
                    .into_iter()
                    .filter(|u| selected.contains(&u.id))
                    .collect(),
            ));
        }
    }

    pub(crate) fn create_room(&mut self, users: Vec<u64>) {
        self.panel = Panel::Closed;
        if let Some(item @ (MediaItem::Movie(_) | MediaItem::Tv(_))) = self.featured_item() {
            let item = Box::new(item.clone());
            self.status.clear();
            self.send(Command::Create(item, users));
            self.creating_room = self.status.is_empty();
        } else {
            self.status = "Choose a movie or episode first.".into();
        }
    }

    /// Watch Together on the open title: pick friends, then wait in the room's lobby. An open
    /// room comes back to the front instead.
    pub(crate) fn watch_together(&mut self) {
        if self.room.room_id.is_empty() {
            self.pick_friends();
        } else {
            self.show_room_panel = true;
            self.expand_player();
        }
    }

    /// Opens the friend picker at once and fills it when Plex answers.
    pub(crate) fn pick_friends(&mut self) {
        self.status.clear();
        self.panel = Panel::FriendsLoading;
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
                Command::Seek(target) => player.seek_ms(target.resolve(&t)),
                Command::Audio { volume, muted } => player.volume(volume, muted),
                Command::Configure(setting) => player.configure(setting).map(|()| {
                    self.panel = Panel::Closed;
                    self.cinema.apply_setting(setting);
                }),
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
            self.panel = Panel::Downloads;
            if self.downloads.rows.iter().any(|s| s.key == item.key()) {
                return;
            }
        }
        self.send_online(cmd);
    }
    fn send_online(&mut self, cmd: Command) {
        if let Mode::Online(controller) = &self.mode
            && controller.commands.send(cmd).is_err()
        {
            self.status = "Plex disconnected. Restart to sign in again.".into();
        }
    }
    pub fn browse(&mut self, tab: usize, index: usize) {
        if !self.is_live() {
            if let Some(shelf) = self.shelves.get(tab) {
                self.selection = (tab, index);
                self.active_kind = shelf.kind;
            }
            return;
        }
        let Some(shelf) = self.shelves.get(tab) else {
            return;
        };
        self.panel = Panel::Closed;
        self.selection = (tab, index);
        self.picked = None;
        self.details = false;
        self.focus = FocusTarget::ShelfTile {
            shelf_idx: tab,
            tile_idx: index,
        };
        self.active_kind = shelf.kind;
        if self.library_sort == LibrarySort::Year && self.active_kind != MediaKind::Movie {
            self.library_sort = LibrarySort::RecentlyAdded;
        }
        if let Some(show) = self.featured_show() {
            let title = show.title.clone();
            self.active_subtitle = show.summary.clone().unwrap_or_else(|| "TV Series".into());
            self.active_title = title;
        } else if let Some(item) = shelf.items.get(index) {
            self.active_kind = item.media_kind();
            self.active_title = media_item_title(item);
            self.active_subtitle = media_item_subtitle(item);
            if let MediaItem::LiveTv(channel) = item
                && let Some(show) = self
                    .guide
                    .iter()
                    .find(|a| a.channel_key == channel.channel_key && a.is_live)
            {
                self.active_subtitle = format!("{} · {}", channel.title, show.title);
            }
        } else {
            self.active_title = shelf.title.clone();
            self.active_subtitle = "No playable items on this server".into();
        }
        if self.screen == Screen::Library(LibraryTab::Catalog)
            && self.section_browse.index != Some(tab)
        {
            self.load_section();
        }
    }
    /// Item count for a Library shelf: the server total when known, else what is loaded.
    #[must_use]
    pub fn library_count(&self, shelf_idx: usize) -> usize {
        // Every show is loaded with the catalog, while a server total can count their episodes.
        let shows = self.shelf_shows(shelf_idx);
        if !shows.is_empty() {
            return shows.len();
        }
        let loaded = self.shelves.get(shelf_idx).map_or(0, |s| s.items.len());
        self.library_totals
            .get(shelf_idx)
            .copied()
            .unwrap_or_default()
            .max(loaded)
    }

    /// Tile indices of `shelf_idx` in display order. The Library grid applies
    /// [`Self::library_sort`]; Home shelves show the start of the server order, as on Web.
    #[must_use]
    pub fn tile_order(&self, shelf_idx: usize) -> Vec<usize> {
        let sorted = self.screen == Screen::Library(LibraryTab::Catalog);
        let limit = if self.screen == Screen::Home {
            HOME_TILES
        } else {
            usize::MAX
        };
        let shows = self.shelf_shows(shelf_idx);
        if !shows.is_empty() {
            let mut order: Vec<usize> = (0..shows.len().min(limit)).collect();
            if sorted && self.library_sort == LibrarySort::TitleAz {
                order.sort_by_cached_key(|&i| shows[i].title.to_lowercase());
            }
            return order;
        }
        let Some(shelf) = self.shelves.get(shelf_idx) else {
            return vec![];
        };
        let mut items = crate::catalog::shelf_display_items(shelf);
        if sorted && shelf.kind != MediaKind::LiveTv {
            match self.library_sort {
                LibrarySort::RecentlyAdded => {}
                LibrarySort::TitleAz => items.sort_by_cached_key(|(_, item)| sort_title(item)),
                LibrarySort::Year => items.sort_by_key(|(_, item)| match item {
                    MediaItem::Movie(m) => std::cmp::Reverse(m.year),
                    _ => std::cmp::Reverse(None),
                }),
            }
        }
        items.into_iter().map(|(i, _)| i).take(limit).collect()
    }

    /// Cycles the Library sort and keeps the selection on the first tile of the new order.
    pub fn cycle_library_sort(&mut self) {
        if self.active_kind == MediaKind::LiveTv {
            return;
        }
        self.library_sort = match self.library_sort.next() {
            LibrarySort::Year if self.active_kind != MediaKind::Movie => LibrarySort::RecentlyAdded,
            next => next,
        };
        let (tab, _) = self.selection;
        if let Some(&first) = self.tile_order(tab).first() {
            self.browse(tab, first);
        }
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

    pub(crate) fn discover_key(&self) -> Option<&str> {
        let key = match self.featured_item() {
            Some(MediaItem::Movie(movie)) => &movie.rating_key,
            Some(MediaItem::Tv(episode)) => &episode.series_rating_key,
            None => &self.featured_show()?.key,
            _ => return None,
        };
        self.discover_ids.get(key).map(String::as_str)
    }

    /// Where a Watchlist title is on this server, if it has it.
    pub(crate) fn watchlist_position(&self, item: &WatchlistItem) -> Option<(usize, usize)> {
        let matches = |key: &str| self.discover_ids.get(key) == Some(&item.rating_key);
        self.shelves.iter().enumerate().find_map(|(tab, shelf)| {
            self.shelf_shows(tab)
                .iter()
                .position(|show| matches(&show.key))
                .or_else(|| shelf.items.iter().position(|media| matches(media.key())))
                .map(|index| (tab, index))
        })
    }

    pub(crate) fn open_watchlist_item(&mut self, index: usize) {
        let Some(item) = self.watchlist.get(index) else {
            return;
        };
        if let Some((tab, index)) = self.watchlist_position(item) {
            self.browse(tab, index);
            self.details = true;
        } else {
            self.panel = Panel::Watchlist(item.clone());
        }
    }

    /// Asks for the posters of Watchlist titles whose own library poster cannot stand in.
    fn load_watchlist_tiles(&mut self) {
        let missing: Vec<_> = self
            .watchlist
            .iter()
            .filter(|item| self.watchlist_position(item).is_none())
            .filter_map(|item| {
                Some(TileRequest {
                    key: crate::artwork::discover_key(&item.rating_key),
                    kind: MediaKind::Movie,
                    path: item.thumb.clone()?,
                })
            })
            .filter(|tile| self.art.loaded(&tile.key, ArtSlot::Tile).is_none())
            .collect();
        if !missing.is_empty() {
            self.send_online(Command::WatchlistTiles(
                Arc::downgrade(&self.watchlist_request),
                missing,
            ));
        }
    }

    /// Asks for the hub, collection and playlist posters that no shelf has loaded.
    fn load_section_tiles(&mut self) {
        let Some(shelf) = self.section_browse.index.and_then(|i| self.shelves.get(i)) else {
            return;
        };
        let browse = &self.section_browse;
        let hubs = browse.hubs.iter().flatten().flat_map(|h| h.entries.iter());
        let hubs = hubs.filter_map(|entry| match entry {
            Entry::Playable(item, _) => Some(TileRequest {
                key: item.key().to_owned(),
                kind: item.media_kind(),
                path: references(item).thumb.clone()?,
            }),
            Entry::Folder { .. } => None,
        });
        let collections = browse.collections.iter().flatten().filter_map(|c| {
            Some(TileRequest {
                key: c.rating_key.clone(),
                kind: shelf.kind,
                path: c.thumb.clone()?,
            })
        });
        let playlists = browse.playlists.iter().flatten().filter_map(|p| {
            Some(TileRequest {
                key: p.rating_key.clone(),
                kind: p.playlist_type.kind(),
                path: p.composite.clone()?,
            })
        });
        let mut missing: Vec<TileRequest> = vec![];
        for tile in hubs.chain(collections).chain(playlists) {
            if self.art.loaded(&tile.key, ArtSlot::Tile).is_none()
                && !missing.iter().any(|m| m.key == tile.key)
            {
                missing.push(tile);
            }
        }
        if !missing.is_empty() {
            self.send_online(Command::Tiles(Arc::downgrade(&browse.request), missing));
        }
    }

    fn load_section(&mut self) {
        self.section_browse = SectionBrowse::empty();
        if self.screen == Screen::Library(LibraryTab::Catalog)
            && let Some(source) = self.section(self.selection.0).cloned()
        {
            self.section_browse = SectionBrowse {
                index: Some(self.selection.0),
                ..Default::default()
            };
            self.send_online(Command::Section(
                source,
                self.shelves[self.selection.0].kind,
                Arc::downgrade(&self.section_browse.request),
            ));
        }
    }

    pub(crate) fn new_playlist(&mut self) {
        if let Panel::AddToPlaylist(key, kind, _) = std::mem::take(&mut self.panel) {
            self.input = Input::Playlist(key, kind, String::new());
        }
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

    pub(crate) fn shelf_pin_state(&self, shelf_idx: usize) -> Option<bool> {
        Some(self.is_pinned(self.section(shelf_idx)?))
    }

    pub(crate) fn active_pin(&self) -> Option<bool> {
        self.shelf_pin_state(self.selection.0)
    }

    /// Whether a pin change for this shelf is still being saved to Plex.
    pub(crate) fn shelf_pin_pending(&self, shelf_idx: usize) -> bool {
        self.section(shelf_idx)
            .is_some_and(|source| self.pin_pending(source))
    }

    /// Pin or unpin a library on any server in the account's synced Plex sidebar.
    pub(crate) fn toggle_pin(&mut self, source: &Arc<PinnedSource>) {
        if self.pending_pin.is_some() {
            return;
        }
        let (Some(account), Mode::Online(controller)) = (self.account, &self.mode) else {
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

    pub(crate) fn toggle_library_pin(&mut self) {
        if self.screen != Screen::Library(LibraryTab::Catalog) {
            return;
        }
        if let Some(source) = self.section(self.selection.0).cloned() {
            self.toggle_pin(&source);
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

    /// Rating key a room is watching. A room on another server has no key here: the same number
    /// names an unrelated title on this one.
    fn room_key<'a>(&self, room: &'a crate::net::Room) -> Option<&'a str> {
        crate::net::room_rating_key(&room.source_uri, self.machine_id.as_deref()?).ok()
    }

    pub(crate) fn room_poster(&self, room: &crate::net::Room) -> rune::Pixels {
        self.art.loaded(&room.id, ArtSlot::Tile).unwrap_or_else(|| {
            let (key, kind) = self
                .room_shelf_title(room)
                .unwrap_or((&room.id, MediaKind::Movie));
            self.art.by_key(key, kind, ArtSlot::Tile)
        })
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

    #[must_use]
    pub fn item_watch_state(&self, item: &MediaItem) -> WatchState {
        let offset = crate::catalog::resume_ms(item);
        WatchState::new(offset == 0 && self.watched.contains(item.key()), offset > 0)
    }

    /// A series is watched once every episode is, and in progress from its first watched or
    /// started episode.
    #[must_use]
    pub fn show_watch_state(&self, show: &crate::catalog::Show) -> WatchState {
        let started = || {
            self.shelves.iter().flat_map(|s| &s.items).any(|item| {
                matches!(item, MediaItem::Tv(ep)
                    if ep.series_rating_key == show.key && ep.view_offset_ms > 0)
            })
        };
        WatchState::new(
            show.leaf_count > 0 && show.viewed_leaf_count >= show.leaf_count,
            show.viewed_leaf_count > 0 || started(),
        )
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
                    && (!shelf.items.is_empty() || self.section(i).is_some())
            })
            .collect();
        remaining.sort_by_key(|&i| library_rank(self.shelves[i].kind));
        tabs.extend(remaining);
        tabs
    }

    /// Shelves on Home, top to bottom: Continue Watching, Live TV, then each library, as on Web.
    #[must_use]
    pub fn home_shelves(&self) -> Vec<usize> {
        let mut order: Vec<_> = (0..self.shelves.len())
            .filter(|&i| !self.shelves[i].items.is_empty() || !self.shelf_shows(i).is_empty())
            .collect();
        order.sort_by_key(|&i| {
            let shelf = &self.shelves[i];
            (shelf.shelf_id != "recent", shelf.kind != MediaKind::LiveTv)
        });
        order
    }

    /// The Continue Watching episode a show's page resumes, if there is one.
    pub(crate) fn resume_episode(&self, show: &crate::catalog::Show) -> Option<&MediaItem> {
        let recent = self.shelves.iter().find(|s| s.shelf_id == "recent")?;
        recent
            .items
            .iter()
            .find(|item| matches!(item, MediaItem::Tv(ep) if ep.series_rating_key == show.key))
    }

    /// Whether the open title is in Continue Watching, or has a resume point that puts it there.
    pub(crate) fn in_continue_watching(&self, item: &MediaItem) -> bool {
        crate::catalog::resume_ms(item) > 0
            || self
                .shelves
                .iter()
                .filter(|s| s.shelf_id == "recent")
                .flat_map(|s| &s.items)
                .any(|recent| recent.key() == item.key())
    }

    /// Lists the open show's seasons, or the open episode's.
    pub(crate) fn open_episodes(&mut self) {
        let series = match (self.featured_show(), self.featured_item()) {
            (Some(show), _) => (show.key.clone(), show.title.clone()),
            (None, Some(MediaItem::Tv(ep))) if !ep.series_rating_key.is_empty() => {
                (ep.series_rating_key.clone(), ep.series_title.clone())
            }
            _ => return,
        };
        self.send(Command::Children(series.0, series.1));
    }

    /// Returns from a title's details to the page it was opened from.
    pub(crate) fn close_details(&mut self) {
        self.browse(self.selection.0, self.selection.1);
    }

    /// Home destination: returns the selection to Continue Watching when the server has one.
    pub fn open_home(&mut self) {
        self.screen = Screen::Home;
        self.sidebar_page = SidebarPage::Main;
        self.section_browse = Default::default();
        self.panel = Panel::Closed;
        match self.shelves.iter().position(|s| s.shelf_id == "recent") {
            Some(recent) => self.browse(recent, 0),
            None => self.details = false,
        }
        if self.room.room_id.is_empty() {
            self.refresh_rooms();
        }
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
                if self.section_browse.index != Some(tab) {
                    self.library_pivot = LibraryPivot::Library;
                }
                self.screen = Screen::Library(LibraryTab::Catalog);
                let first = self.tile_order(tab).first().copied().unwrap_or(0);
                self.browse(tab, first);
                self.details = false;
            }
            None => self.screen = Screen::Library(LibraryTab::Downloads),
        }
        self.panel = Panel::Closed;
    }

    pub fn open_downloads(&mut self) {
        self.screen = Screen::Library(LibraryTab::Downloads);
        self.details = false;
        self.panel = Panel::Closed;
    }

    pub fn open_rooms(&mut self) {
        self.screen = Screen::Rooms;
        if self.room.room_id.is_empty() {
            self.refresh_rooms();
        }
        self.panel = Panel::Closed;
        self.details = false;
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
        self.show_room_panel = true;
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

    /// Only the host can start a lobby, after all invited seats are ready.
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
        if let Some(show) = self.featured_show() {
            match self.resume_episode(show).cloned() {
                Some(episode) => self.play(episode),
                None => self.open_episodes(),
            }
            return;
        }
        if self.is_live() {
            if let Some(item) = self.featured_item().cloned() {
                self.play(item);
            }
        } else {
            self.select_tile(0, 0);
        }
    }

    fn play(&mut self, item: MediaItem) {
        if self.room.room_id.is_empty() {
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
                Key::Enter if matches!(sign_in, SignIn::Idle | SignIn::PinExpired) => {
                    self.begin_sign_in()
                }
                Key::Text(t) if t.eq_ignore_ascii_case("d") && !self.downloads.rows.is_empty() => {
                    self.panel = Panel::Downloads
                }
                _ => {}
            }
            return true;
        }
        if !matches!(self.input, Input::Browse) {
            match key {
                Key::Escape => self.input = Input::Browse,
                Key::Enter => match std::mem::take(&mut self.input) {
                    Input::Playlist(key, kind, title) if !title.trim().is_empty() => {
                        self.library_command(LibraryCommand::CreatePlaylist(key, kind, title))
                    }
                    Input::Pin(uuid, pin) => self.send(Command::Profile(uuid, Some(pin))),
                    Input::Search(query) if !query.trim().is_empty() => {
                        self.send(Command::Search(query))
                    }
                    Input::Join(id) if !id.trim().is_empty() => {
                        self.send(Command::Join(id.trim().to_owned()))
                    }
                    _ => {}
                },
                _ => {
                    if let Input::Pin(_, pin) = &mut self.input {
                        match key {
                            Key::Backspace => {
                                pin.pop();
                            }
                            Key::Text(t)
                                if pin.len() + t.len() <= 4
                                    && t.bytes().all(|b| b.is_ascii_digit()) =>
                            {
                                pin.push_str(t)
                            }
                            _ => {}
                        }
                    } else if let Input::Search(text)
                    | Input::Join(text)
                    | Input::Playlist(_, _, text) = &mut self.input
                    {
                        match key {
                            Key::Backspace => {
                                text.pop();
                            }
                            Key::Text(t) if text.len() + t.len() <= 512 => text.push_str(t),
                            _ => {}
                        }
                    }
                }
            }
            return true;
        }
        if !matches!(self.panel, Panel::Closed) {
            if *key == Key::Escape {
                self.panel = Panel::Closed;
                return true;
            }
            if let Panel::List {
                entries, cursor, ..
            } = &mut self.panel
            {
                match key {
                    Key::Up => *cursor = cursor.saturating_sub(1),
                    Key::Down => *cursor = (*cursor + 1).min(entries.len().saturating_sub(1)),
                    Key::Enter => {
                        let idx = *cursor;
                        self.choose_entry(idx);
                    }
                    _ => {}
                }
            }
            return true;
        }
        if self.screen == Screen::Rooms && self.room.room_id.is_empty() && self.player.is_none() {
            let count = self.invitations.as_ref().map_or(0, Vec::len);
            match key {
                Key::Up => {
                    self.invitation_cursor = self.invitation_cursor.saturating_sub(1);
                    return true;
                }
                Key::Down => {
                    self.invitation_cursor =
                        (self.invitation_cursor + 1).min(count.saturating_sub(1));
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
        let (tab, index) = self.selection;
        let in_room = !self.room.room_id.is_empty();
        match key {
            Key::Escape => {
                if self.details {
                    self.browse(tab, index)
                } else {
                    self.show_room_panel = false;
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx: tab,
                        tile_idx: index,
                    };
                }
            }
            Key::Text(t) => match t.to_ascii_lowercase().as_str() {
                "d" if !self.player_open() => self.panel = Panel::Downloads,
                "n" if !in_room => {
                    self.show_room_panel = true;
                    self.create_room(vec![]);
                }
                "i" if !in_room || self.room.is_host() => {
                    self.show_room_panel = true;
                    self.pick_friends();
                }
                "j" if !in_room => {
                    self.show_room_panel = true;
                    self.input = Input::Join(String::new());
                }
                "l" if in_room => self.send(Command::Leave),
                "a" | "s" if self.video_settings_available() => self.panel = Panel::Settings,
                "1" | "2" | "3" | "4" | "5" => {
                    if let Some(&tab) = self
                        .library_shelves()
                        .get(usize::from(t.as_bytes()[0] - b'1'))
                    {
                        self.open_library(Some(tab));
                    }
                }
                // Without details or a focus ring, nothing on screen says what would play.
                " " if self.player.is_none() && (self.details || self.focus_visible) => {
                    self.play_selected()
                }
                _ => return false,
            },
            Key::Tab if self.focus == FocusTarget::HeroCta => {
                self.browse(tab, index);
            }
            Key::Tab => self.cycle_region(),
            Key::Left if matches!(self.focus, FocusTarget::RoomSeat { .. }) => {
                self.browse(tab, index)
            }
            Key::Up if matches!(self.focus, FocusTarget::Transport(_)) => self.browse(tab, index),
            Key::Enter | Key::Left | Key::Right
                if matches!(self.focus, FocusTarget::Transport(_)) =>
            {
                return false;
            }
            Key::Enter if self.details => self.play_selected(),
            Key::Up | Key::Down | Key::Left | Key::Right if self.details => {}
            // Arrows and Enter move and open tiles, which only the Library view shows.
            Key::Left | Key::Right | Key::Enter
                if self.screen == Screen::Library(LibraryTab::Catalog)
                    && self.library_pivot != LibraryPivot::Library => {}
            Key::Up | Key::Down
                if matches!(
                    self.focus,
                    FocusTarget::ShelfTile { .. } | FocusTarget::HeroCta
                ) =>
            {
                let next = if self.screen == Screen::Library(LibraryTab::Catalog) {
                    step(&self.library_shelves(), tab, *key == Key::Down)
                } else {
                    step(&self.home_shelves(), tab, *key == Key::Down)
                };
                let first = self.tile_order(next).first().copied().unwrap_or(0);
                self.browse(next, first)
            }
            Key::Left | Key::Right if matches!(self.focus, FocusTarget::ShelfTile { .. }) => {
                let order = self.tile_order(tab);
                let pos = order.iter().position(|i| *i == index).unwrap_or(0);
                let next = if *key == Key::Left {
                    pos.saturating_sub(1)
                } else {
                    pos + 1
                };
                if let Some(&i) = order.get(next) {
                    self.browse(tab, i);
                }
            }
            _ => return false,
        }
        true
    }

    /// Returns a concise human-readable description of the active focus target.
    #[must_use]
    pub fn focus_label(&self) -> String {
        match self.focus {
            FocusTarget::HeroCta => String::from("Hero CTA: Play Featured"),
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => self
                .shelves
                .get(shelf_idx)
                .and_then(|s| s.items.get(tile_idx))
                .map(|item| format!("Tile: {}", media_item_title(item)))
                .unwrap_or_else(|| String::from("Shelf Tile")),
            FocusTarget::RoomSeat { seat_idx } => self
                .room
                .participants
                .get(seat_idx)
                .map(|p| format!("Room Seat: {}", p.display_name))
                .unwrap_or_else(|| String::from("Room Seat")),
            FocusTarget::Transport(ctrl) => format!("Transport: {}", ctrl.label()),
        }
    }

    /// Loads the selected media item into the playback surface and broadcasts a SyncPlay seek.
    pub fn select_tile(&mut self, shelf_idx: usize, tile_idx: usize) {
        if !self.shelf_shows(shelf_idx).is_empty() {
            self.browse(shelf_idx, tile_idx);
            self.details = true;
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
            self.details = true;
            return;
        }
        let duration = media_item_duration_ms(&item);
        let kind = item.media_kind();
        self.active_title = media_item_title(&item);
        self.active_subtitle = media_item_subtitle(&item);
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
        let next = target.resolve(&self.video.telemetry());
        let _ = self.video.seek_ms(next);
        let _ = self.room.local_seek(next);
    }

    pub fn toggle_sidebar(&mut self) {
        self.sidebar_collapsed = !self.sidebar_collapsed;
    }

    pub fn toggle_room_panel(&mut self) {
        if !self.is_offline() {
            self.show_room_panel = !self.show_room_panel;
            if self.show_room_panel && self.room.room_id.is_empty() {
                self.refresh_rooms();
            }
        }
    }

    #[must_use]
    pub fn audible_volume(&self) -> u8 {
        if self.muted { 0 } else { self.volume }
    }

    fn toggle_mute(&mut self) {
        self.set_volume(if self.muted { self.volume } else { 0 });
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
            FocusTarget::RoomSeat { .. } => {}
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
        if matches!(self.input, Input::Browse) && matches!(self.panel, Panel::Closed) {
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
        // Details are a page of buttons, which Tab walks through one by one.
        if *key == Key::Tab && self.details && matches!(self.panel, Panel::Closed) {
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
            FocusTarget::RoomSeat { seat_idx } => {
                let count = self.room.participants.len();
                if count == 0 {
                    self.focus = FocusTarget::HeroCta;
                } else if dir < 0 {
                    self.focus = FocusTarget::RoomSeat {
                        seat_idx: seat_idx.saturating_sub(1),
                    };
                } else if seat_idx + 1 < count {
                    self.focus = FocusTarget::RoomSeat {
                        seat_idx: seat_idx + 1,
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
            FocusTarget::HeroCta => {
                if dir > 0 && self.show_room_panel && !self.room.participants.is_empty() {
                    self.focus = FocusTarget::RoomSeat { seat_idx: 0 };
                }
            }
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
                } else if self.show_room_panel && !self.room.participants.is_empty() {
                    self.focus = FocusTarget::RoomSeat { seat_idx: 0 };
                }
            }
            FocusTarget::RoomSeat { .. } => {
                if dir < 0 && !self.shelves.is_empty() {
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx: 0,
                        tile_idx: 0,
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
                if self.show_room_panel && !self.room.participants.is_empty() {
                    FocusTarget::RoomSeat { seat_idx: 0 }
                } else if self.show_transport_overlay {
                    FocusTarget::Transport(TransportControl::PlayPause)
                } else {
                    FocusTarget::HeroCta
                }
            }
            FocusTarget::RoomSeat { .. } => {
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

/// Fills a section list with what the server sent. A failure leaves it empty, not loading.
fn settle<T>(
    slot: &mut Option<Vec<T>>,
    result: crate::net::Result<Vec<T>>,
) -> Option<crate::net::Error> {
    let (list, error) = match result {
        Ok(list) => (list, None),
        Err(error) => (vec![], Some(error)),
    };
    *slot = Some(list);
    error
}

/// The shelf after or before `tab` in `order`, staying put at either end.
fn step(order: &[usize], tab: usize, forward: bool) -> usize {
    let next = match (order.iter().position(|&i| i == tab), forward) {
        (None, _) => order.first(),
        (Some(p), true) => order.get(p + 1).or(order.get(p)),
        (Some(p), false) => order.get(p.saturating_sub(1)),
    };
    next.copied().unwrap_or(tab)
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

/// Human-readable subtitle metadata for any [`MediaItem`].
#[must_use]
pub fn media_item_subtitle(item: &MediaItem) -> String {
    match item {
        MediaItem::Movie(m) => format!(
            "{} · {}",
            m.year
                .map_or_else(|| String::from("Movie"), |y| y.to_string()),
            m.content_rating.as_deref().unwrap_or("Unrated")
        ),
        MediaItem::Tv(ep) => ep.title.clone(),
        MediaItem::LiveTv(ch) => format!(
            "{} · {}",
            ch.title,
            if ch.is_hd { "LIVE HD" } else { "LIVE" }
        ),
        MediaItem::Music(tr) if tr.artist_name.is_empty() => format!("{:?}", tr.codec),
        MediaItem::Music(tr) => format!("{} - {}", tr.artist_name, tr.album_title),
        MediaItem::Photo(ph) if ph.width == 0 => ph.mime_type.clone(),
        MediaItem::Photo(ph) => format!(
            "{}x{} {}",
            ph.width,
            ph.height,
            ph.camera_model.as_deref().unwrap_or("RAW")
        ),
    }
}

/// Returns completion progress percentage `0..=100` for progress bars on tiles.
#[must_use]
pub fn media_item_progress_pct(item: &MediaItem) -> u8 {
    match item {
        MediaItem::Movie(m) if m.duration_ms > 0 => {
            ((m.view_offset_ms.min(m.duration_ms) * 100) / m.duration_ms) as u8
        }
        MediaItem::Tv(ep) if ep.duration_ms > 0 => {
            ((ep.view_offset_ms.min(ep.duration_ms) * 100) / ep.duration_ms) as u8
        }
        MediaItem::LiveTv(_) => 100,
        _ => 0,
    }
}

/// Duration in milliseconds for transport timeline display.
#[must_use]
pub fn media_item_duration_ms(item: &MediaItem) -> u64 {
    match item {
        MediaItem::Movie(m) => m.duration_ms,
        MediaItem::Tv(ep) => ep.duration_ms,
        MediaItem::LiveTv(_) => 3_600_000,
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
                    streams: Vec::new(),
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
                    streams: Vec::new(),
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
                    streams: Vec::new(),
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
                    streams: Vec::new(),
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
mod tests {
    use super::*;
    #[test]
    fn removal_clears_resume_without_changing_watched_or_losing_focus()
    -> Result<(), Box<dyn std::error::Error>> {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (controller, commands, updates) = Controller::test_channels();
        let state = &mut rt.state;
        state.mode = Mode::Online(controller);
        state.show_room_panel = false;
        state.library_totals = state.shelves.iter().map(|s| s.items.len()).collect();
        let movie = state.shelves[0].items[0].clone();
        let key = movie.key().to_owned();
        state.watched.insert(key.clone());
        state.shelves.push(LibraryShelf {
            shelf_id: "recent".into(),
            title: "Continue Watching".into(),
            kind: MediaKind::Movie,
            items: vec![movie],
        });
        state.select_tile(state.shelves.len() - 1, 0);
        rt.frame(0.);
        rt.click("detail-more");
        rt.frame(0.);
        rt.click("remove-recent");
        assert!(
            matches!(commands.try_recv()?, Command::Library(_, LibraryCommand::RemoveRecent(k)) if k == key)
        );
        assert!(crate::catalog::resume_ms(rt.state.featured_item().ok_or("missing movie")?) > 0);
        updates
            .send(Update::RemovedRecent(key.clone()))
            .map_err(|_| "remove")?;
        rt.state.poll_live();
        assert!(rt.state.watched.contains(&key));
        assert!(rt.state.shelves.iter().all(|s| s.shelf_id != "recent"));
        assert_eq!(rt.state.selection, (0, 0));
        assert_eq!(
            crate::catalog::resume_ms(rt.state.featured_item().ok_or("missing selection")?),
            0
        );
        Ok(())
    }

    #[test]
    fn stale_section_and_watchlist_updates_do_not_repopulate_the_new_catalog()
    -> Result<(), Box<dyn std::error::Error>> {
        let mut state = DesktopState::new()?;
        let (controller, commands, updates) = Controller::test_channels();
        state.mode = Mode::Online(controller);
        let old = Arc::downgrade(&state.section_browse.request);
        state.load_section();
        let old_watchlist = Arc::downgrade(&state.watchlist_request);
        state.load_watchlist();
        let Command::Watchlist(current) = commands.try_recv()? else {
            return Err("watchlist request".into());
        };
        let items = |key: &str| {
            vec![WatchlistItem {
                rating_key: key.into(),
                kind: "movie".into(),
                title: "Orbit".into(),
                year: None,
                thumb: None,
            }]
        };
        updates
            .send(Update::Watchlist(current, Ok(items("current"))))
            .map_err(|_| "watchlist")?;
        updates
            .send(Update::Watchlist(old_watchlist, Ok(items("old"))))
            .map_err(|_| "stale watchlist")?;
        updates
            .send(Update::Section(
                old,
                SectionContent::Collections(Ok(vec![Collection {
                    rating_key: "901".into(),
                    title: "Old collection".into(),
                    child_count: Some(1),
                    thumb: None,
                }])),
            ))
            .map_err(|_| "stale collections")?;
        state.poll_live();
        assert!(
            state
                .section_browse
                .collections
                .iter()
                .flatten()
                .next()
                .is_none()
        );
        assert_eq!(state.watchlist[0].rating_key, "current");
        state.open_watchlist_item(0);
        assert!(matches!(state.panel, Panel::Watchlist(_)));
        Ok(())
    }

    #[test]
    fn room_navigation_and_lobby_controls_use_the_selected_seat()
    -> Result<(), Box<dyn std::error::Error>> {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (control, commands, updates) = Controller::test_channels();
        rt.state.mode = Mode::Online(control);
        rt.state.server_name = Some("Home".into());
        rt.state.room = WatchTogetherState::empty("desktop", &[]);
        rt.state.open_rooms();
        let Command::Rooms(request) = commands.try_recv()? else {
            return Err("expected a rooms request".into());
        };
        let rooms = serde_json::from_value(serde_json::json!([
            {"id":"one","title":"First Light"},{"id":"two","title":"Orbit"}
        ]))?;
        updates
            .send(Update::Rooms(request, Ok(rooms)))
            .map_err(|_| "rooms")?;
        rt.state.poll_live();
        rt.frame(0.);
        rt.state.handle_key(&Key::Down);
        rt.state.handle_key(&Key::Enter);
        assert!(matches!(commands.try_recv()?, Command::Join(id) if id=="two"));
        rt.click("join-room-0");
        assert!(matches!(commands.try_recv()?, Command::Join(id) if id=="one"));

        let mut room = WatchTogetherState::demo();
        room.phase = RoomPhase::Lobby;
        room.local_user_id = 1002;
        room.syncplay = SyncplayMachine::new("desktop", 0, true, 0, 0, DriftConfig::default());
        rt.state.room = room;
        rt.state.player = Some(("First Light".into(), rt.state.video.telemetry()));
        rt.state.handle_key(&Key::Enter);
        rt.state.handle_key(&Key::Text(" ".into()));
        assert!(commands.try_recv().is_err());
        rt.state.room.local_user_id = 1001;
        rt.state.room.participants[1].is_ready = false;
        rt.state.handle_key(&Key::Text(" ".into()));
        assert!(commands.try_recv().is_err());
        rt.state.room.participants[1].is_ready = true;
        rt.state.handle_key(&Key::Enter);
        assert!(matches!(commands.try_recv()?, Command::Pause(false)));

        rt.update(|s, _| s.show_room_panel = true);
        rt.frame(0.);
        rt.click("invite-friends");
        assert!(matches!(commands.try_recv()?, Command::Friends));
        updates
            .send(Update::Friends(serde_json::from_value(
                serde_json::json!([
                    {"id":1002,"title":"Maya"},{"id":3,"title":"Kim"},{"id":4,"title":"Jules"}
                ]),
            )?))
            .map_err(|_| "friends")?;
        rt.update(|state, _| {
            state.poll_live();
        });
        rt.frame(0.);
        assert!(rt.find("friend-1002").is_none());
        assert!(rt.find("friend-3").is_some());
        rt.click("friend-3");
        rt.frame(0.);
        rt.click("friend-4");
        rt.frame(0.);
        assert!(rt.find_by_role("button", "Send Invites (2)").is_ok());
        for key in [Key::Text("m".into()), Key::Right, Key::Text("l".into())] {
            rt.state.handle_key(&key);
        }
        assert!(commands.try_recv().is_err());
        rt.click("send-invites");
        let Command::Invite(id, users) = commands.try_recv()? else {
            return Err("missing invitations".into());
        };
        assert_eq!(id, rt.state.room.room_id);
        assert_eq!(users.iter().map(|u| u.id).collect::<Vec<_>>(), [3, 4]);
        rt.state.room.invited(&users);
        assert!(!rt.state.room_can_start());
        assert!(!rt.state.room.lobby.everyone_present());
        Ok(())
    }

    #[test]
    fn only_video_can_create_rooms_and_only_movies_offer_year_sort() {
        let mut state = DesktopState::demo();
        state.mode = Mode::Snapshot;
        state.room = WatchTogetherState::empty("desktop", &[]);
        let mixed = state.shelves[1].items.clone();
        state.shelves.truncate(1);
        for item in mixed {
            state.shelves.push(LibraryShelf {
                shelf_id: item.key().to_owned(),
                title: media_item_title(&item),
                kind: item.media_kind(),
                items: vec![item],
            });
        }
        state.open_library(Some(0));
        state.cycle_library_sort();
        state.cycle_library_sort();
        assert_eq!(state.library_sort, LibrarySort::Year);
        for i in 1..state.shelves.len() {
            state.open_library(Some(i));
            for _ in 0..3 {
                assert_ne!(state.library_sort, LibrarySort::Year);
                state.cycle_library_sort();
            }
            if state.active_kind != MediaKind::Tv {
                state.status.clear();
                state.handle_key(&Key::Text("n".into()));
                assert_eq!(state.status, "Choose a movie or episode first.");
            }
        }
    }

    #[test]
    fn episodes_without_series_ids_keep_the_selected_show_section() {
        let mut state = DesktopState::demo();
        state.mode = Mode::Snapshot;
        let mut episode = state.shelves[1].items.remove(0);
        let MediaItem::Tv(ep) = &mut episode else {
            panic!("expected a demo episode")
        };
        ep.series_rating_key.clear();
        let anime = state.shelves.len();
        state.shelves.push(LibraryShelf {
            shelf_id: "4".into(),
            title: "Anime".into(),
            kind: MediaKind::Tv,
            items: vec![],
        });
        state.shows.insert(
            "4".into(),
            vec![crate::catalog::Show {
                section_key: "4".into(),
                key: "series".into(),
                title: "Anime series".into(),
                thumb: None,
                art: None,
                summary: None,
                leaf_count: 0,
                viewed_leaf_count: 0,
            }],
        );
        state.browse(anime, 0);
        state.panel = Panel::List {
            entries: Arc::new(vec![Entry::Playable(
                Box::new(episode.clone()),
                crate::catalog::EpisodeInfo {
                    watched: false,
                    thumb: None,
                },
            )]),
            title: "Episodes".into(),
            thumbnails: Default::default(),
            cursor: 0,
        };
        state.choose_entry(0);
        assert_eq!(state.selection, (anime, 0));
        assert_eq!(state.featured_item(), Some(&episode));
    }

    #[test]
    fn search_results_open_details_from_non_catalog_screens() {
        let mut state = DesktopState::demo();
        state.mode = Mode::Snapshot;
        state.room = WatchTogetherState::empty("desktop", &[]);
        for screen in [Screen::Rooms, Screen::Library(LibraryTab::Downloads)] {
            for index in [0, 1] {
                state.screen = screen;
                let item = state.shelves[index].items[0].clone();
                let info = crate::catalog::EpisodeInfo {
                    watched: true,
                    thumb: None,
                };
                state.panel = Panel::List {
                    entries: std::sync::Arc::new(vec![Entry::Playable(
                        Box::new(item.clone()),
                        info,
                    )]),
                    title: "Results".into(),
                    thumbnails: Default::default(),
                    cursor: 0,
                };
                state.handle_key(&Key::Enter);
                assert_eq!(state.screen, Screen::Library(LibraryTab::Catalog));
                assert!(matches!(state.panel, Panel::Closed));
                assert!(state.details);
                assert_eq!(state.featured_item(), Some(&item));
            }
        }
    }

    #[test]
    fn expired_pin_can_be_retried_by_key_and_button() -> Result<(), Box<dyn std::error::Error>> {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (control, commands, updates) = Controller::test_channels();
        rt.state = DesktopState::interactive(Client::new(None)?);
        rt.state.mode = Mode::Online(control);
        for keyboard in [true, false] {
            updates
                .send(Update::SignIn(SignIn::PinExpired))
                .map_err(|_| "expired")?;
            rt.update(|s, _| {
                s.poll_live();
            });
            rt.frame(0.);
            assert!(rt.find("retry-pin").is_some());
            if keyboard {
                rt.state.handle_key(&Key::Enter);
            } else {
                rt.click("retry-pin");
            }
            assert!(matches!(commands.try_recv()?, Command::RetryPin));
            assert_eq!(rt.state.sign_in, Some(SignIn::RequestingPin));
        }
        Ok(())
    }

    #[test]
    fn search_shortcuts_respect_text_entry_and_help_captures_keys() {
        use rune::{KeyEvent, Mods};
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        rt.state.mode = Mode::Snapshot;
        rt.state.server_name = Some("Plex".into());
        rt.frame(0.);
        for (key, mods) in [
            (Key::Command('k'), Mods::CMD),
            (Key::Text("k".into()), Mods::CTRL),
            (Key::Text("/".into()), Mods::NONE),
        ] {
            rt.key(KeyEvent { key, mods });
            rt.frame(0.);
            assert_eq!(rt.state.search_text(), Some(""));
            rt.state.handle_key(&Key::Text("?".into()));
            assert_eq!(rt.state.search_text(), Some("?"));
            rt.state.handle_key(&Key::Escape);
        }
        let help = Key::Text("?".into());
        for dismiss in [Key::Escape, help.clone()] {
            rt.key(KeyEvent {
                key: help.clone(),
                mods: Mods::SHIFT,
            });
            rt.frame(0.);
            assert!(rt.find("keyboard-shortcuts").is_some());
            rt.state.handle_key(&Key::Text("m".into()));
            assert!(!rt.state.muted);
            rt.key(KeyEvent {
                key: dismiss,
                mods: Mods::NONE,
            });
            rt.frame(0.);
            assert!(rt.find("keyboard-shortcuts").is_none());
        }
        rt.state.handle_key(&Key::Text("m".into()));
        assert!(rt.state.muted);
    }

    #[test]
    fn offline_controls_switch_embedded_tracks_and_poll_captions()
    -> Result<(), Box<dyn std::error::Error>> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("local.mp4");
        let sub = dir.path().join("spanish.srt");
        std::fs::write(&sub, "1\n00:00:00,250 --> 00:00:04,000\nHola\n\n")?;
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=160x90:rate=24"])
                .args(["-f", "lavfi", "-i", "anullsrc"])
                .arg("-i")
                .arg(sub)
                .args(["-map", "0:v", "-map", "1:a", "-map", "1:a", "-map", "2:s"])
                .args(["-metadata:s:a:0", "language=eng"])
                .args(["-metadata:s:a:1", "language=spa"])
                .args(["-metadata:s:s:0", "language=spa"])
                .args([
                    "-t", "5", "-c:v", "libx264", "-c:a", "aac", "-c:s", "mov_text"
                ])
                .arg(&path)
                .status()?
                .success()
        );
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        rt.state.mode = Mode::Offline;
        rt.state.room = WatchTogetherState::empty("", &[]);
        rt.state.start_local(
            "Test".into(),
            url::Url::from_file_path(&path).map_err(|_| "local clip")?,
            None,
        )?;
        let start = std::time::Instant::now();
        while rt.state.local.as_ref().is_some_and(|l| !l.player.ready()) {
            assert!(start.elapsed().as_secs() < 6);
            std::thread::sleep(std::time::Duration::from_millis(10));
            rt.state.poll_local();
        }
        let streams = &rt.state.cinema.details.streams;
        assert_eq!(
            streams
                .iter()
                .map(crate::catalog::Stream::label)
                .collect::<Vec<_>>(),
            ["English", "Spanish", "Spanish"],
            "{}",
            rt.state.status
        );
        rt.frame(0.);
        rt.click("player-settings");
        rt.frame(0.);
        assert!(rt.find("sub-off").is_some());
        assert!(rt.find("quality-720").is_none());
        rt.click("stream-2");
        rt.frame(0.);
        assert_eq!(rt.state.cinema.audio, 1);
        rt.click("player-settings");
        rt.frame(0.);
        rt.click("stream-3");
        rt.frame(0.);
        assert_eq!(rt.state.cinema.subtitle, Some(0));
        rt.state.send(Command::Seek(SeekTarget::Absolute(500)));
        loop {
            rt.frame(0.);
            if rt.state.cinema.caption.as_deref() == Some("Hola")
                && rt.find("player-subtitle").is_some()
            {
                break;
            }
            assert!(start.elapsed().as_secs() < 6, "{}", rt.state.status);
            std::thread::sleep(std::time::Duration::from_millis(10));
        }
        rt.state.send(Command::Pause(true));
        rt.click("player-settings");
        rt.frame(0.);
        rt.click("sub-off");
        rt.frame(0.);
        assert_eq!(rt.state.cinema.subtitle, None);
        rt.state.poll_local();
        assert!(rt.state.cinema.caption.is_none());
        Ok(())
    }

    #[test]
    fn player_controls_wake_and_tracks_follow_plex_selection()
    -> Result<(), Box<dyn std::error::Error>> {
        let details = PlaybackDetails {
            streams: serde_json::from_value(serde_json::json!([
                {"id":1,"streamType":2,"language":"English"},
                {"id":2,"streamType":2,"language":"French","selected":1},
                {"id":3,"streamType":3,"language":"English","key":"/sidecar.vtt","forced":true},
                {"id":4,"streamType":3,"displayTitle":"English (MOV_TEXT)","hearingImpaired":1},
                {"id":5,"streamType":3,"displayTitle":"English (MOV_TEXT)","sdh":true,"selected":true}
            ]))?,
            ..Default::default()
        };
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        rt.state.cinema = Cinema::new(rune::NativeSurface::new(), details);
        rt.state.cinema.caption = Some("Still visible".into());
        rt.state.show_room_panel = false;
        let mut tel = rt.state.video.telemetry();
        tel.state = TransportState::Playing;
        rt.state.player = Some(("Test".into(), tel));
        rt.state.cinema.activity =
            Some(std::time::Instant::now() - std::time::Duration::from_secs(4));
        assert!(rt.state.update_chrome());
        rt.frame(0.);
        assert!(rt.find("player-fullscreen").is_none());
        assert!(rt.find("player-subtitle").is_some());
        rt.pointer_move(320., 240.);
        rt.frame(0.);
        assert!(rt.find("player-fullscreen").is_some());
        rt.click("player-fullscreen");
        assert!(rt.take_full_screen_request().is_some());
        rt.key(rune::KeyEvent {
            key: Key::Text("f".into()),
            mods: Default::default(),
        });
        rt.frame(0.);
        assert!(rt.take_full_screen_request().is_some());
        rt.click("player-settings");
        rt.frame(0.);
        let nodes = crate::headless::accessibility_dump(&rt).nodes;
        let checked: Vec<_> = nodes
            .iter()
            .filter(|(_, node)| node.toggled() == Some(rune::a11y::Toggled::True))
            .filter_map(|(_, node)| node.label())
            .collect();
        assert_eq!(checked, ["French", "English · SDH #2", "Original"]);
        let tree = rt.accessibility_json().to_string();
        assert!(tree.contains("English · Forced · External"));
        assert!(!tree.contains("MOV_TEXT"));
        Ok(())
    }

    fn show(key: &str, leaf_count: u64, viewed_leaf_count: u64) -> crate::catalog::Show {
        crate::catalog::Show {
            section_key: "shows".into(),
            key: key.into(),
            title: "Severance".into(),
            thumb: None,
            art: None,
            summary: None,
            leaf_count,
            viewed_leaf_count,
        }
    }

    #[test]
    fn episode_and_series_marks_keep_each_other_and_continue_watching_in_sync()
    -> Result<(), Box<dyn std::error::Error>> {
        let mut state = DesktopState::new()?;
        let Some(MediaItem::Tv(mut episode)) = state
            .shelves
            .iter()
            .flat_map(|s| &s.items)
            .find(|item| matches!(item, MediaItem::Tv(_)))
            .cloned()
        else {
            return Err("expected a demo episode".into());
        };
        episode.rating_key = "episode-1".into();
        episode.series_rating_key = "series".into();
        episode.view_offset_ms = 60_000;
        state.shelves = vec![LibraryShelf {
            shelf_id: "recent".into(),
            title: "Continue Watching".into(),
            kind: MediaKind::Tv,
            items: vec![MediaItem::Tv(episode)],
        }];
        state
            .shows
            .insert("shows".into(), vec![show("series", 2, 0)]);
        let states = |state: &DesktopState| {
            (
                state.item_watch_state(&state.shelves[0].items[0]),
                state.show_watch_state(&state.shows["shows"][0]),
            )
        };

        // A started episode puts its series in progress before any episode is finished.
        assert_eq!(
            states(&state),
            (WatchState::InProgress, WatchState::InProgress)
        );
        state.apply_watched("episode-1", true);
        assert_eq!(
            states(&state),
            (WatchState::Watched, WatchState::InProgress)
        );
        // A repeated mark does not count the same episode twice.
        state.apply_watched("episode-1", true);
        assert_eq!(state.shows["shows"][0].viewed_leaf_count, 1);
        state.apply_watched("series", true);
        assert_eq!(states(&state), (WatchState::Watched, WatchState::Watched));
        state.apply_watched("episode-1", false);
        assert_eq!(
            states(&state),
            (WatchState::Unwatched, WatchState::InProgress)
        );
        state.apply_watched("series", false);
        assert_eq!(
            states(&state),
            (WatchState::Unwatched, WatchState::Unwatched)
        );
        Ok(())
    }

    #[test]
    fn rooms_ignore_stale_replies_and_never_borrow_another_servers_poster()
    -> Result<(), Box<dyn std::error::Error>> {
        let mut state = DesktopState::new()?;
        let (controller, commands, updates) = Controller::test_channels();
        state.mode = Mode::Online(controller);
        state.server_name = Some("Home".into());
        state.machine_id = Some("here".into());
        state.room = WatchTogetherState::empty("desktop", &[]);
        let key = state.shelves[0].items[0].key().to_owned();
        let rooms = |ids: &[(&str, &str, &str)]| -> Result<Vec<crate::net::Room>, _> {
            serde_json::from_value(serde_json::Value::Array(
                ids.iter()
                    .map(|(id, server, key)| {
                        serde_json::json!({"id": id, "title": id, "sourceUri": format!(
                            "server://{server}/com.plexapp.plugins.library/library/metadata/{key}"
                        )})
                    })
                    .collect(),
            ))
        };

        state.refresh_rooms();
        let Command::Rooms(stale) = commands.try_recv()? else {
            return Err("expected a rooms request".into());
        };
        state.refresh_rooms();
        let Command::Rooms(current) = commands.try_recv()? else {
            return Err("expected a rooms request".into());
        };
        updates
            .send(Update::Rooms(stale, Ok(rooms(&[("old", "here", &key)])?)))
            .map_err(|_| "stale rooms")?;
        state.poll_live();
        assert!(state.rooms().is_empty());

        updates
            .send(Update::Rooms(
                current,
                Ok(rooms(&[
                    ("shelf", "here", &key),
                    ("elsewhere", "there", &key),
                    ("unloaded", "here", "9000"),
                ])?),
            ))
            .map_err(|_| "rooms")?;
        state.poll_live();
        let [shelf, elsewhere, _] = state.rooms() else {
            return Err("expected three rooms".into());
        };
        assert_eq!(
            state.room_shelf_title(shelf),
            Some((key.as_str(), MediaKind::Movie))
        );
        assert_eq!(state.room_shelf_title(elsewhere), None);
        // Only a title on this server that no shelf has loaded needs its poster fetched.
        assert!(matches!(
            commands.try_recv()?,
            Command::RoomPosters(_, missing) if missing == [("unloaded".into(), "9000".into())]
        ));

        // A second press on the same room waits for the first; a failure allows a retry.
        state.open_home_room(0);
        state.open_home_room(0);
        assert!(matches!(commands.try_recv()?, Command::Join(id) if id == "shelf"));
        assert!(commands.try_recv().is_err());
        assert!(state.is_joining(&state.rooms()[0]));
        updates
            .send(Update::Status("Room is full.".into()))
            .map_err(|_| "status")?;
        state.poll_live();
        assert!(!state.is_joining(&state.rooms()[0]));
        Ok(())
    }

    #[test]
    fn in_progress_items_and_shows_offer_both_mark_watched_and_mark_unwatched()
    -> Result<(), Box<dyn std::error::Error>> {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (controller, commands, updates) = Controller::test_channels();
        rt.state.mode = Mode::Online(controller);
        rt.state.show_room_panel = false;

        // Movie 0 (Blade Runner 2049) has view_offset_ms > 0 and is not fully watched.
        let in_progress_key = rt.state.shelves[0].items[0].key().to_owned();
        rt.state.select_tile(0, 0);
        rt.frame(0.);
        let open_menu = |rt: &mut rune::Runtime<DesktopState>| {
            rt.click("detail-more");
            rt.frame(0.);
        };
        assert!(rt.find("mark-watched").is_none());
        open_menu(&mut rt);
        assert!(rt.find("mark-watched").is_some());
        assert!(rt.find("mark-unwatched").is_some());

        rt.click("mark-unwatched");
        assert!(matches!(
            commands.try_recv()?,
            Command::Watched(ref k, false) if k == &in_progress_key
        ));
        updates
            .send(Update::Watched(in_progress_key.clone(), false))
            .map_err(|_| "unscrobble update")?;
        rt.update(|state, _| {
            state.poll_live();
        });
        rt.frame(0.);
        // Choosing an action closes the menu. Without progress, only Mark Watched is offered.
        assert!(matches!(rt.state.panel, Panel::Closed));
        open_menu(&mut rt);
        assert!(rt.find("mark-watched").is_some());
        assert!(rt.find("mark-unwatched").is_none());

        rt.click("mark-watched");
        assert!(matches!(
            commands.try_recv()?,
            Command::Watched(ref k, true) if k == &in_progress_key
        ));
        updates
            .send(Update::Watched(in_progress_key.clone(), true))
            .map_err(|_| "scrobble update")?;
        rt.update(|state, _| {
            state.poll_live();
        });
        rt.frame(0.);
        // Now fully watched: only Mark Unwatched is offered.
        open_menu(&mut rt);
        assert!(rt.find("mark-watched").is_none());
        assert!(rt.find("mark-unwatched").is_some());

        // Partially watched TV Show (3 of 10 episodes watched): BOTH actions are offered.
        rt.update(|state, _| {
            let show_shelf = state.shelves.len();
            state.shelves.push(LibraryShelf {
                shelf_id: "shows-sec".into(),
                title: "TV Shows".into(),
                kind: MediaKind::Tv,
                items: vec![],
            });
            state.shows.insert(
                "shows-sec".into(),
                vec![crate::catalog::Show {
                    section_key: "shows-sec".into(),
                    key: "show-10".into(),
                    title: "Severance".into(),
                    thumb: None,
                    art: None,
                    summary: None,
                    leaf_count: 10,
                    viewed_leaf_count: 3,
                }],
            );
            state.browse(show_shelf, 0);
            state.details = true;
        });
        rt.frame(0.);
        open_menu(&mut rt);
        assert!(rt.find("mark-watched").is_some());
        assert!(rt.find("mark-unwatched").is_some());

        updates
            .send(Update::Watched("show-10".into(), true))
            .map_err(|_| "show scrobble")?;
        rt.update(|state, _| {
            state.poll_live();
        });
        rt.frame(0.);
        assert!(rt.find("mark-watched").is_none());
        assert!(rt.find("mark-unwatched").is_some());
        Ok(())
    }

    #[test]
    fn a_code_that_arrives_after_cancel_stays_hidden() -> TestResult {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (control, commands, updates) = Controller::test_channels();
        rt.state = DesktopState::interactive(Client::new(None)?);
        rt.state.mode = Mode::Online(control);
        rt.frame(0.);
        // Signed out, the sign-in card replaces the whole shell.
        assert!(rt.find("sign-in-code-loading").is_some());
        assert!(rt.find("multiplex-sidebar").is_none());
        assert!(rt.find("live-status").is_none());

        deliver(
            &mut rt,
            &updates,
            Update::SignIn(SignIn::Pin("HJVP".into())),
        )?;
        assert!(rt.find("sign-in-code").is_some());
        let board = rune::clipboard::memory();
        rt.use_clipboard(&board);
        rt.click("sign-in-copy");
        rt.frame(0.);
        assert_eq!(board.content().as_ref().map(|c| c.text()), Some("HJVP"));
        assert_eq!(rt.take_url_requests().len(), 1);

        rt.click("sign-in-cancel");
        assert!(matches!(commands.try_recv()?, Command::CancelPin));
        deliver(
            &mut rt,
            &updates,
            Update::SignIn(SignIn::Pin("LATE".into())),
        )?;
        assert_eq!(rt.state.sign_in, Some(SignIn::Idle));
        rt.click("sign-in-start");
        assert!(matches!(commands.try_recv()?, Command::RetryPin));

        // A failure keeps its reason on screen while the next code is requested.
        deliver(&mut rt, &updates, Update::Status("Offline.".into()))?;
        deliver(&mut rt, &updates, Update::SignIn(SignIn::RequestingPin))?;
        assert!(rt.find("sign-in-error").is_some());
        deliver(&mut rt, &updates, Update::SignIn(SignIn::Connecting))?;
        assert!(rt.find("sign-in-error").is_none());
        Ok(())
    }

    #[test]
    fn watch_together_picks_friends_then_creates_a_room() -> TestResult {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (control, commands, updates) = Controller::test_channels();
        rt.state.mode = Mode::Online(control);
        rt.state.room = WatchTogetherState::empty("desktop", &[]);
        rt.state.show_room_panel = false;
        rt.state.select_tile(0, 0);
        rt.frame(0.);
        rt.click("detail-together");
        rt.frame(0.);
        assert!(matches!(commands.try_recv()?, Command::Friends));
        assert!(matches!(rt.state.panel, Panel::FriendsLoading));

        // Closing the picker early drops the list that was on its way.
        let friends = || serde_json::from_value(serde_json::json!([{"id":3,"title":"Kim"}]));
        rt.state.handle_key(&Key::Escape);
        deliver(&mut rt, &updates, Update::Friends(friends()?))?;
        assert!(matches!(rt.state.panel, Panel::Closed));

        rt.click("detail-together");
        deliver(&mut rt, &updates, Update::Friends(friends()?))?;
        assert!(rt.find_by_role("button", "Create Room").is_ok());
        rt.click("friend-3");
        rt.frame(0.);
        assert!(
            rt.find_by_role("button", "Create Room with 1 friend")
                .is_ok()
        );
        rt.click("send-invites");
        let created = commands
            .try_iter()
            .find_map(|cmd| match cmd {
                Command::Create(item, users) => Some((item.key().to_owned(), users)),
                _ => None,
            })
            .ok_or("room creation")?;
        assert_eq!(created, ("movie-blade-runner-2049".into(), vec![3]));
        assert!(rt.state.is_creating_room());
        deliver(&mut rt, &updates, Update::Status("Room failed.".into()))?;
        assert!(!rt.state.is_creating_room());
        Ok(())
    }

    #[test]
    fn closing_the_player_keeps_its_room_until_leave_room() -> TestResult {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (control, commands, updates) = Controller::test_channels();
        rt.state.mode = Mode::Online(control);
        let mut lobby = WatchTogetherState::demo();
        lobby.phase = RoomPhase::Lobby;
        rt.state.room = lobby.clone();
        let mut tel = rt.state.video.telemetry();
        tel.state = TransportState::Paused;
        rt.state.player = Some(("Blade Runner 2049".into(), tel));
        rt.frame(0.);
        assert!(rt.find("player-top-bar").is_some());

        rt.click("player-back");
        rt.frame(0.);
        assert!(commands.try_recv().is_err(), "closing sent a command");
        for key in ["multiplex-sidebar", "multiplex-room", "transport-expand"] {
            assert!(rt.find(key).is_some(), "missing {key}");
        }
        rt.click("transport-expand");
        rt.frame(0.);
        assert!(rt.find("player-top-bar").is_some());

        // The host's Start brings a docked player back for everyone.
        rt.state.handle_key(&Key::Escape);
        assert!(rt.state.is_docked());
        let mut started = lobby;
        started.phase = RoomPhase::Started;
        deliver(&mut rt, &updates, Update::Room(Box::new(started)))?;
        assert!(rt.state.player_open());

        rt.state.handle_key(&Key::Escape);
        rt.frame(0.);
        rt.click("room-leave");
        assert!(matches!(commands.try_recv()?, Command::Leave));
        // Without a room, closing does stop playback.
        let empty = WatchTogetherState::empty("", &[]);
        deliver(&mut rt, &updates, Update::Room(Box::new(empty)))?;
        rt.state.handle_key(&Key::Escape);
        assert!(commands.try_iter().any(|cmd| matches!(cmd, Command::Close)));
        Ok(())
    }

    #[test]
    fn home_leads_with_continue_watching_and_counts_shows_not_episodes() -> TestResult {
        let mut state = DesktopState::new()?;
        state.mode = Mode::Snapshot;
        let shelf = |id: &str, kind, items| LibraryShelf {
            shelf_id: id.into(),
            title: id.into(),
            kind,
            items,
        };
        let movie = state.shelves[0].items[0].clone();
        state.shelves = vec![
            shelf("movies", MediaKind::Movie, vec![movie.clone()]),
            shelf("empty", MediaKind::Movie, vec![]),
            shelf("shows", MediaKind::Tv, vec![]),
            shelf("live", MediaKind::LiveTv, vec![movie.clone()]),
            shelf("recent", MediaKind::Movie, vec![movie]),
        ];
        state.shows.insert(
            "shows".into(),
            vec![show("series", 9, 0), show("other", 2, 0)],
        );
        state.library_totals = vec![40, 0, 11, 1];
        assert_eq!(state.home_shelves(), [4, 3, 0, 2]);
        assert_eq!(state.library_count(2), 2);
        assert_eq!(state.library_count(0), 40);
        Ok(())
    }

    #[test]
    fn section_posters_are_requested_once_from_their_own_artwork() -> TestResult {
        let mut state = DesktopState::new()?;
        let (controller, commands, updates) = Controller::test_channels();
        state.mode = Mode::Online(controller);
        state.section_browse = SectionBrowse {
            index: Some(0),
            ..Default::default()
        };
        let request = Arc::downgrade(&state.section_browse.request);
        let list = |key: &str, thumb: Option<&str>| Collection {
            rating_key: key.into(),
            title: key.into(),
            child_count: None,
            thumb: thumb.map(Into::into),
        };
        updates
            .send(Update::Section(
                request,
                SectionContent::Collections(Ok(vec![
                    list("901", Some("/collection/901")),
                    list("902", None),
                ])),
            ))
            .map_err(|_| "collections")?;
        state.poll_live();
        let Command::Tiles(_, tiles) = commands.try_recv()? else {
            return Err("expected a tile request".into());
        };
        assert_eq!(
            tiles,
            [TileRequest {
                key: "901".into(),
                kind: MediaKind::Movie,
                path: "/collection/901".into(),
            }]
        );
        Ok(())
    }

    #[test]
    fn home_watch_together_row_renders_active_rooms_and_joins_on_click()
    -> Result<(), Box<dyn std::error::Error>> {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (controller, commands, updates) = Controller::test_channels();
        rt.state.mode = Mode::Online(controller);
        rt.state.server_name = Some("Home".into());
        rt.state.room = WatchTogetherState::empty("desktop", &[]);
        rt.state.show_room_panel = false;
        rt.frame(0.);
        assert!(rt.find("home-watch-together").is_none());

        let rooms: Vec<crate::net::Room> = serde_json::from_value(serde_json::json!([
            {
                "id": "room-alpha",
                "title": "Friday Sci-Fi",
                "sourceUri": "server://pms-home-theater-01/com.plexapp.plugins.library/library/metadata/movie-blade-runner-2049",
                "users": [
                    {"id": 1, "title": "Augie"},
                    {"id": 2, "title": "Maya"}
                ]
            }
        ]))?;
        updates
            .send(Update::Rooms(
                Arc::downgrade(&rt.state.rooms_request),
                Ok(rooms),
            ))
            .map_err(|_| "rooms update")?;
        rt.update(|state, _| {
            state.poll_live();
        });
        rt.frame(0.);
        assert!(rt.find("home-watch-together").is_some());
        assert!(rt.find("home-room-0").is_some());
        let tree = rt.accessibility_json().to_string();
        assert!(tree.contains("Friday Sci-Fi"));
        assert!(tree.contains("Augie and Maya"));

        rt.click("home-room-0");
        assert!(rt.state.show_room_panel);
        assert!(matches!(
            commands.try_recv()?,
            Command::Join(ref id) if id == "room-alpha"
        ));
        Ok(())
    }

    type TestResult = Result<(), Box<dyn std::error::Error>>;

    fn pin(machine: &str, key: &str, title: &str) -> PinnedSource {
        PinnedSource {
            machine_identifier: machine.into(),
            provider_identifier: "com.plexapp.plugins.library".into(),
            directory_id: key.into(),
            key: String::new(),
            source_type: "tv".into(),
            title: title.into(),
            server_friendly_name: machine.into(),
            is_full_owned_server: false,
            extra: Default::default(),
        }
    }

    fn library(machine: &str, key: &str, title: &str) -> ServerLibrary {
        ServerLibrary {
            source: Arc::new(pin(machine, key, title)),
            kind: MediaKind::Tv,
        }
    }

    /// `haus`, `cabin` and `attic`, with `active` connected. Its section 1 shares its key with
    /// libraries on the other servers, as real servers do.
    fn installed(active: usize, account: u64, open: Option<&str>) -> Update {
        let servers = [("Haus", "haus"), ("Cabin", "cabin"), ("Attic", "attic")];
        let (name, machine) = servers[active];
        Update::Library(Box::new(Installed {
            catalog: Catalog::with_sections(
                machine,
                name,
                &[("1", &format!("{name} One")), ("2", &format!("{name} Two"))],
            ),
            art: Default::default(),
            servers: servers.map(|(name, id)| Server::new(name, id)).into(),
            active: Some(active),
            account,
            open: open.map(Into::into),
        }))
    }

    type Requests = Vec<(std::sync::Weak<()>, String)>;

    /// Library-list requests sent since the last call, in order.
    fn listed(commands: &std::sync::mpsc::Receiver<Command>) -> Requests {
        commands
            .try_iter()
            .filter_map(|cmd| match cmd {
                Command::ServerLibraries(request, machine) => Some((request, machine)),
                _ => None,
            })
            .collect()
    }

    fn machines(requests: &Requests) -> Vec<&str> {
        requests.iter().map(|(_, m)| m.as_str()).collect()
    }

    type Live = (
        rune::Runtime<DesktopState>,
        std::sync::mpsc::Receiver<Command>,
        std::sync::mpsc::Sender<Update>,
    );

    /// Haus connected, Cabin listed, Attic unreachable.
    fn three_servers() -> Result<Live, Box<dyn std::error::Error>> {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (controller, commands, updates) = Controller::test_channels();
        rt.state.mode = Mode::Online(controller);
        rt.state.room = WatchTogetherState::empty("desktop", &[]);
        rt.state.show_room_panel = false;
        deliver(&mut rt, &updates, installed(0, 7, None))?;
        let requests = listed(&commands);
        assert_eq!(machines(&requests), ["cabin", "attic"]);
        for (request, machine) in requests {
            let result = if machine == "cabin" {
                Ok(vec![library("cabin", "1", "Anime")])
            } else {
                Err(crate::net::Error::Transport("/library/sections".into()))
            };
            deliver(
                &mut rt,
                &updates,
                Update::ServerLibraries(request, machine, result),
            )?;
        }
        Ok((rt, commands, updates))
    }

    fn deliver(
        rt: &mut rune::Runtime<DesktopState>,
        updates: &std::sync::mpsc::Sender<Update>,
        update: Update,
    ) -> TestResult {
        updates.send(update).map_err(|_| "update")?;
        rt.update(|state, _| {
            state.poll_live();
        });
        rt.frame(0.);
        Ok(())
    }

    #[test]
    fn more_lists_every_server_inline_and_retries_an_offline_one() -> TestResult {
        let (mut rt, commands, updates) = three_servers()?;
        rt.click("nav-more");
        rt.frame(0.);
        for key in [
            "nav-more-shelf-1",
            "nav-more-shelf-2",
            "nav-more-cabin-1",
            "sidebar-pin-1",
            "sidebar-pin-cabin-1",
            "sidebar-server-retry-2",
        ] {
            assert!(rt.find(key).is_some(), "missing {key}");
        }
        let tree = rt.accessibility_json().to_string();
        for text in ["Haus One", "Cabin", "Anime", "Attic is offline"] {
            assert!(tree.contains(text), "missing {text}");
        }
        assert!(!tree.contains("Other Servers"));

        rt.click("sidebar-server-retry-2");
        rt.frame(0.);
        assert!(rt.find("sidebar-server-retry-2").is_none());
        assert!(rt.find("sidebar-server-loading-2").is_some());
        let mut requests = listed(&commands);
        assert_eq!(machines(&requests), ["attic"]);
        let (request, machine) = requests.pop().ok_or("retry request")?;
        deliver(
            &mut rt,
            &updates,
            Update::ServerLibraries(request, machine, Ok(vec![library("attic", "5", "Records")])),
        )?;
        assert!(rt.find("nav-more-attic-5").is_some());
        Ok(())
    }

    #[test]
    fn pinning_on_another_server_syncs_its_exact_source_and_joins_the_main_sidebar() -> TestResult {
        let (mut rt, commands, updates) = three_servers()?;
        rt.click("nav-more");
        rt.frame(0.);
        rt.click("sidebar-pin-cabin-1");
        rt.frame(0.);
        let Command::SetPinned(source, true, 7) = commands.try_recv()? else {
            return Err("expected a pin for the signed-in account".into());
        };
        assert_eq!(
            (&*source.machine_identifier, &*source.directory_id),
            ("cabin", "1")
        );
        // The connected server's section 1 is another library, so only Cabin's row is saving.
        assert!(rt.state.pin_pending(&source));
        assert!(!rt.state.shelf_pin_pending(0));

        let saved = (*source).clone();
        deliver(
            &mut rt,
            &updates,
            Update::PinnedSources(source, Ok(vec![saved])),
        )?;
        assert!(rt.state.pinned_shelves().is_empty());
        rt.click("nav-back");
        rt.frame(0.);
        assert!(rt.find("nav-pin-cabin-1").is_some());
        assert!(rt.find("nav-pin-1").is_none());

        rt.click("nav-more");
        rt.frame(0.);
        rt.click("sidebar-pin-cabin-1");
        assert!(matches!(
            commands.try_recv()?,
            Command::SetPinned(source, false, 7) if source.machine_identifier == "cabin"
        ));
        Ok(())
    }

    #[test]
    fn opening_a_library_elsewhere_switches_servers_and_keeps_pins_and_lists() -> TestResult {
        let (mut rt, commands, updates) = three_servers()?;
        rt.state.pinned_sources = vec![pin("cabin", "1", "Anime"), pin("haus", "2", "Two")];
        rt.frame(0.);
        rt.click("nav-pin-cabin-1");
        rt.frame(0.);
        rt.click("nav-pin-cabin-1");
        let opened: Vec<_> = commands
            .try_iter()
            .filter_map(|cmd| match cmd {
                Command::OpenLibrary(source) => Some(source),
                _ => None,
            })
            .collect();
        assert_eq!(opened.len(), 1);
        assert!(rt.state.is_opening(&opened[0]));
        // The current server stays up until the other one connects.
        assert_eq!(rt.state.server_name.as_deref(), Some("Haus"));

        // The new catalog could not re-read the pins, so the ones on screen stay.
        deliver(&mut rt, &updates, installed(1, 7, Some("2")))?;
        assert_eq!(rt.state.server_name.as_deref(), Some("Cabin"));
        assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Catalog));
        assert_eq!(rt.state.shelves[rt.state.selection.0].shelf_id, "2");
        assert!(rt.state.opening.is_none());
        assert!(rt.find("nav-pin-1").is_some());
        assert!(rt.find("nav-pin-haus-2").is_some());
        // Haus was listed by its own catalog; only the offline server is asked again.
        assert_eq!(machines(&listed(&commands)), ["attic"]);

        // Another profile starts from nothing: no borrowed pins or library lists.
        deliver(&mut rt, &updates, installed(0, 8, None))?;
        assert!(rt.state.sidebar_pins().is_empty());
        assert_eq!(machines(&listed(&commands)), ["cabin", "attic"]);
        Ok(())
    }

    #[test]
    fn a_failed_or_missing_library_elsewhere_says_so_and_stale_lists_are_dropped() -> TestResult {
        let (mut rt, commands, updates) = three_servers()?;
        let anime = library("cabin", "1", "Anime").source;
        rt.state.open_elsewhere(&anime);
        deliver(&mut rt, &updates, Update::Status("Cabin timed out.".into()))?;
        assert!(!rt.state.is_opening(&anime));
        assert_eq!(rt.state.server_name.as_deref(), Some("Haus"));

        let stale = Arc::downgrade(&rt.state.servers_request);
        deliver(&mut rt, &updates, installed(1, 7, Some("99")))?;
        assert_eq!(rt.state.screen, Screen::Home);
        assert!(rt.state.status.contains("no longer on Cabin"));
        deliver(
            &mut rt,
            &updates,
            Update::ServerLibraries(
                stale,
                "attic".into(),
                Ok(vec![library("attic", "5", "Records")]),
            ),
        )?;
        assert!(matches!(rt.state.servers[2].libraries, Libraries::Loading));
        assert_eq!(machines(&listed(&commands)), ["attic"]);
        Ok(())
    }

    #[test]
    fn a_pin_saved_during_a_server_switch_outlives_the_pins_that_switch_read() -> TestResult {
        let (mut rt, _commands, updates) = three_servers()?;
        let source = library("cabin", "1", "Anime").source;
        rt.state.toggle_pin(&source);
        let saved = vec![(*source).clone()];
        deliver(&mut rt, &updates, Update::PinnedSources(source, Ok(saved)))?;
        let Update::Library(mut catalog) = installed(1, 7, None) else {
            return Err("library".into());
        };
        catalog.catalog.pinned_sources = Some(vec![]);
        deliver(&mut rt, &updates, Update::Library(catalog))?;
        assert_eq!(rt.state.pinned_shelves(), [0]);
        Ok(())
    }

    #[test]
    fn sidebar_uses_offcanvas_collapse_and_more_page_pins() -> Result<(), Box<dyn std::error::Error>>
    {
        let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
        let (controller, commands, _updates) = Controller::test_channels();
        rt.state.mode = Mode::Online(controller);
        rt.state.server_name = Some("Primary".into());
        rt.state.servers = vec![
            Server::new("Primary", "pms-home-theater-01"),
            Server::new("Backup", "backup"),
        ];
        rt.state.active_server = Some(0);
        rt.state.account = Some(1);
        let movie_source = Arc::new(PinnedSource {
            machine_identifier: "pms-home-theater-01".into(),
            provider_identifier: "com.plexapp.plugins.library".into(),
            directory_id: "shelf-movies".into(),
            key: String::new(),
            source_type: "movies".into(),
            title: "Movies & Cinema".into(),
            server_friendly_name: "Primary".into(),
            is_full_owned_server: true,
            extra: Default::default(),
        });
        let tv_source = Arc::new(PinnedSource {
            machine_identifier: "pms-home-theater-01".into(),
            provider_identifier: "com.plexapp.plugins.library".into(),
            directory_id: "shelf-tv-live".into(),
            key: String::new(),
            source_type: "tv".into(),
            title: "TV, Live TV, Music & Photos".into(),
            server_friendly_name: "Primary".into(),
            is_full_owned_server: true,
            extra: Default::default(),
        });
        rt.state
            .sections
            .insert("shelf-movies".into(), movie_source.clone());
        rt.state
            .sections
            .insert("shelf-tv-live".into(), tv_source.clone());
        rt.state.pinned_sources = vec![(*movie_source).clone()];
        rt.frame(0.);

        // Main sidebar shows Home, pinned libraries, and More (no standalone Rooms or Library).
        assert!(rt.find("multiplex-sidebar").is_some());
        assert!(rt.find("nav-home").is_some());
        assert!(rt.find("nav-pin-shelf-movies").is_some());
        assert!(rt.find("nav-more").is_some());
        assert!(rt.find("nav-rooms").is_none());
        assert!(rt.find("nav-library").is_none());

        // Off-canvas collapse hides the sidebar completely.
        rt.click("sidebar-toggle");
        rt.frame(0.);
        assert!(rt.state.sidebar_collapsed);
        assert!(rt.find("multiplex-sidebar").is_none());
        rt.click("sidebar-toggle");
        rt.frame(0.);
        assert!(!rt.state.sidebar_collapsed);
        assert!(rt.find("multiplex-sidebar").is_some());

        // More lists every library with a pin/unpin button, and servers still listing theirs.
        rt.click("nav-more");
        rt.frame(0.);
        assert_eq!(rt.state.sidebar_page, SidebarPage::All);
        assert!(rt.find("nav-back").is_some());
        assert!(rt.find("nav-more-shelf-shelf-movies").is_some());
        assert!(rt.find("nav-more-shelf-shelf-tv-live").is_some());
        assert!(rt.find("sidebar-pin-shelf-tv-live").is_some());
        assert!(rt.find("sidebar-server-loading-1").is_some());

        rt.click("sidebar-pin-shelf-tv-live");
        assert!(matches!(
            commands.try_recv()?,
            Command::SetPinned(ref source, true, 1) if source.directory_id == "shelf-tv-live"
        ));
        Ok(())
    }
}
