//! What the app asks of the worker, and what the worker tells it.
use super::{Flow, NextEpisode};
use crate::{
    artwork::{ArtRequest, ArtworkCache, first_page},
    catalog::{
        Appearances, Catalog, Category, Collection, FilterValue, Hub, ItemPage, LiveTv, Page,
        Person, PlaybackDetails, Playlist, PlaylistType, SearchPage, Watchlist,
    },
    downloads::{Control, Saved, Scope, Step, Wanted},
    in_window::Setting,
    metadata::Metadata,
    net::{Account, Client, Company, Error, PinnedSource, Profile, Result, Room, Session},
    places::{Known, Places},
    playback::{PlaybackTelemetry, SeekTarget},
    playback_defaults::{Pick, Picks, PlaybackDefaults},
    reach::Reaching,
    servers::{Server, ServerLibrary},
    state::{SignIn, WatchTogetherState},
};
use mpx_core_rs::{LibraryMeta, LibraryQuery};
use mpx_protocol::{EpgAiring, LibraryShelf, MediaItem, MediaKind};
use std::{
    collections::HashMap,
    sync::{Arc, Weak},
};

pub(crate) enum SectionContent {
    Hubs(Result<Vec<Hub>>),
    Collections(Result<Vec<Collection>>),
    Playlists(Result<Vec<Playlist>>),
    Categories(Result<Vec<Category>>),
}

impl SectionContent {
    /// Whether nobody answered.
    pub(super) fn is_lost(&self) -> bool {
        match self {
            Self::Hubs(Err(error))
            | Self::Collections(Err(error))
            | Self::Playlists(Err(error))
            | Self::Categories(Err(error)) => error.is_lost(),
            _ => false,
        }
    }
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
    /// Somebody search found.
    Person(Person),
}

/// Where to read something that is asked for.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum Look {
    /// Nothing of it shows yet: what was there last time comes first, and then what the server says.
    First,
    /// It shows already, so only the server has news.
    Again,
}

pub(crate) enum LibraryCommand {
    ChoosePlaylist(String, PlaylistType),
    CreatePlaylist(String, PlaylistType, String),
    AddToPlaylist(String, String),
    DeletePlaylist(String),
    RenamePlaylist(String, String),
    /// Moves an item of a playlist to follow another, or to the top.
    MovePlaylistItem(String, String, Option<String>),
    /// Takes one item out of a playlist.
    RemovePlaylistItem(String, String),
    SetWatchlist(String, bool),
    RemoveRecent(String),
}

pub(crate) enum Command {
    Play(Box<MediaItem>),
    /// Plays the song at this place in a list, and the others after it.
    PlaySongs(Vec<MediaItem>, usize),
    /// Every song of an artist, album after album.
    Songs(Weak<()>, String),
    /// What the person with this number is in, on the connected server.
    Person(Weak<()>, u64),
    /// Starts the song over, or goes to the one before it from its first seconds.
    Previous,
    Next,
    Dismiss,
    /// Whether the player of a room is on screen, or was closed to the library or the lobby.
    Watching(bool),
    Profiles,
    /// Switch to this Plex Home profile, with its PIN if it has one.
    Profile(Profile, Option<String>),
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
    /// Reads the friends for their pictures only, so a failure changes nothing on screen.
    Faces,
    Invite(String, Vec<crate::net::User>),
    Download(Box<MediaItem>),
    /// Starts one that failed over, by rating key.
    DownloadAgain(String),
    Sync(Vec<Saved>),
    Create(Box<MediaItem>, Vec<u64>),
    /// Searches every connected server.
    Search(Weak<()>, String),
    Section(Arc<PinnedSource>, MediaKind, Weak<()>, Look),
    /// A library's grid, in place of so many titles that show already. Without a query, the server's
    /// own types and sorts decide it.
    Grid(Weak<()>, Arc<PinnedSource>, Option<LibraryQuery>, usize),
    FilterValues(Weak<()>, String),
    HomeHubs(Weak<()>, Look),
    /// Reads Continue Watching again.
    Recent,
    /// One title with its credits and what is inside it.
    Item(Weak<()>, String, Look),
    /// The titles of a list, in place of so many that show already.
    List(Weak<()>, ListSource, usize),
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
    Watchlist(Weak<()>, Look),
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
    /// Leaves a room of the list that is not open.
    LeaveListed(String),
    Toggle,
    /// Asks for the stream again after it was lost, or while it does not come.
    Reopen,
    Seek(SeekTarget),
    Audio {
        volume: u8,
        muted: bool,
    },
    Ready(bool),
    Stop,
}

impl Command {
    /// Whether the viewer asks for something that only the server can do.
    pub(super) fn is_press_for_server(&self) -> bool {
        matches!(
            self,
            Self::Play(_)
                | Self::PlaySongs(..)
                | Self::PlayQueued(..)
                | Self::Songs(..)
                | Self::Next
                | Self::Create(..)
                | Self::Join(_)
                | Self::Download(_)
                | Self::DownloadAgain(_)
                | Self::Watched(..)
                | Self::Library(..)
        )
    }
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
    /// Whether it is what shows already, read again. The viewer stays where they are.
    pub renews: bool,
    /// Whether it is as it was last time, and nobody was asked yet.
    pub is_kept: bool,
    /// Where the viewer was in titles, as far as the server does not know it yet.
    pub places: Arc<Places>,
    /// Who was there last time, with one that is kept.
    pub company: Company,
}

impl Installed {
    pub(super) fn new(
        session: &Session,
        catalog: Catalog,
        open: Option<Opening>,
        renews: bool,
    ) -> Self {
        let company = if session.is_on_disk() {
            session.company_before()
        } else {
            Company::default()
        };
        // Views ask for the images they draw, so a library that was read never waits for artwork. What
        // is on disk takes no time, and comes with its first page complete.
        let art = if session.is_on_disk() {
            first_page(session, &catalog, &company)
        } else {
            ArtworkCache::default()
        };
        Self {
            catalog,
            art,
            company,
            places: session.places().clone(),
            servers: session.servers.iter().map(Server::of).collect(),
            active: session.server_index(&session.endpoint.machine_identifier),
            account: session.user.clone(),
            open,
            renews,
            is_kept: session.is_on_disk(),
        }
    }
}

pub(crate) enum Update {
    Status(String),
    /// Something the viewer asked for did not work.
    Failed(Error),
    /// The server does not answer, and what is done about that. `None` once it does again.
    Gone(Option<Box<Reaching>>),
    /// Whether the server has to convert the title that plays, whatever its subtitles are.
    Converted(bool),
    /// Tracks the viewer picked now play.
    Picked(Pick),
    Downloads(Scope, Vec<Saved>, ArtworkCache),
    Progress(Scope, Wanted, Step, Control),
    Downloaded(Scope, Result<Saved>),
    /// A download whose place is settled, and what the server has of the title since.
    Synced(Saved, Option<Known>),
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
    Faces(Vec<crate::net::User>),
    Dismissed,
    /// The title that was to play does, or an error said why it does not.
    PlayAnswered,
    /// How the room goes on to its next episode.
    NextEpisode(NextEpisode),
    /// The list of rooms may have changed.
    RoomsChanged,
    Library(Box<Installed>),
    /// A server verified after the library was already on screen.
    Server(Server),
    /// Libraries of the server with this machine identifier.
    ServerLibraries(Weak<()>, String, Result<Vec<ServerLibrary>>),
    PinnedSources(Arc<PinnedSource>, Result<Vec<PinnedSource>>),
    SignedOut(Client),
    /// plex.tv takes the sign-in no more.
    Refused,
    /// Another Plex Home profile is signed in, whose server is still to be found.
    Switched,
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
    Xml(Weak<()>, Result<tempfile::NamedTempFile>),
    Guide(Weak<()>, Result<LiveTv>),
    /// What plays next, in order.
    Queue(Vec<MediaItem>),
    Person(Weak<()>, Result<Appearances>),
    /// The songs that were asked for.
    Songs(Weak<()>, Result<Vec<Metadata>>),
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
    /// Whether the picture moves.
    Flow(Flow),
    /// The player closed, with the title this far.
    Left(String, u64),
    /// Whether Plex cannot be told how far the title has played.
    Unsaved(bool),
    Stopped,
}
