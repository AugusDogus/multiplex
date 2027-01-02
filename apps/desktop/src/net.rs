//! Plex account, server discovery and Watch Together REST. Tokens stay scoped to
//! either the account services or the identity-verified PMS.
use std::sync::{
    Arc, Mutex, MutexGuard, PoisonError,
    atomic::{AtomicBool, Ordering},
    mpsc::{Receiver, RecvTimeoutError, channel},
};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use mpx_core_rs::{rank_connections, verify_endpoint};
use mpx_protocol::{
    ConnectionProtocol, ConnectionSchemePolicy, MediaKind, PlexServerResource, ServerConnection,
    VerifiedEndpoint, lenient,
};
use serde::{Deserialize, Serialize, de::DeserializeOwned};
use serde_json::{Map, Value, json};
use thiserror::Error;
use ureq::{
    Agent, RequestExt,
    http::{Request, Response},
};
use url::{Url, form_urlencoded};
use uuid::Uuid;

use crate::reach::{Choice, Unreached, Why};

#[derive(Debug, Error)]
pub enum Error {
    #[error(
        "Cannot access multiplex/session.json. Check your config directory and file permissions."
    )]
    Credentials,
    #[error(
        "What Multiplex keeps of your libraries could not be removed, so you are still signed in. Check the permissions of multiplex in your cache directory, then sign out again."
    )]
    Wipe,
    #[error("Use a loopback emulator origin such as http://127.0.0.1:32401")]
    Origin,
    /// No answer. The request it was for is in the value, for whoever looks into it.
    #[error("Plex did not answer. Check your connection, then try again.")]
    Transport(String),
    #[error("{}", refusal(*.1))]
    Status(String, u16),
    #[error(
        "This channel could not be tuned. The server said: {0} Check the DVR in Plex settings, then try again."
    )]
    Tune(String),
    #[error("Plex sent something that Multiplex does not understand. Try again later.")]
    Invalid(String),
    #[error("That server cannot be reached from here. Check that it is on, then try again.")]
    Discovery,
    #[error("Your Plex server cannot be reached from here. Check that it is on, then try again.")]
    Unreached(Box<crate::reach::Unreached>),
    #[error("Use a room ID containing letters, digits, underscores or hyphens")]
    RoomId,
    #[error(
        "This title cannot be played. Its server may not have it any more, or not share it with you."
    )]
    Media,
    #[error(
        "Could not read the Plex subtitle file. Check the connection and verify the file is valid text no larger than 8 MiB."
    )]
    SubtitleRead,
    #[error(
        "This Watch Together room has ended, or you are not invited to it. Ask the host for a new link."
    )]
    RoomGone,
    /// What plays did not become a room. It plays on alone.
    #[error("The room was not made. {0}")]
    RoomNotMade(Box<Error>),
    #[error("The connection to the room failed. Leave and join again.")]
    Socket,
    #[error(
        "Watch Together skipped a message it could not read. You are still in the room. Leave and rejoin if playback drifts apart."
    )]
    Frame,
    #[error("This Plex sign-in expired before it was finished. Nothing was saved. Sign in again.")]
    PinExpired,
    #[error("The room has not started yet. Press Start in its lobby once it is connected.")]
    Lobby,
    #[error("Only the room host can invite friends.")]
    NotHost,
    #[error("Use a four-digit Plex Home PIN")]
    ProfilePin,
    /// plex.tv refused the PIN of the profile with this name.
    #[error(
        "Plex did not accept that PIN for {0}. You are still signed in as before. Check the PIN, then try again."
    )]
    PinRefused(String),
    #[error("Solo playback speed is unavailable in a Watch Together room")]
    RoomSpeed,
    #[error(transparent)]
    Download(#[from] crate::downloads::DownloadError),
    #[error(transparent)]
    Playback(#[from] crate::playback::PlaybackError),
    #[error("Could not switch tracks. {cause} {}", track_switch_impact(*.playback, *.plex))]
    TrackSwitch {
        #[source]
        cause: Box<Error>,
        playback: TrackPlayback,
        plex: PlexTracks,
    },
}
pub type Result<T> = std::result::Result<T, Error>;

impl Error {
    pub(crate) fn is_canceled(&self) -> bool {
        matches!(
            self,
            Self::Download(crate::downloads::DownloadError::Canceled)
        )
    }

    /// Whether nobody was there to answer, rather than somebody who refused. A server that is starting
    /// answers everything with 503.
    pub(crate) fn is_lost(&self) -> bool {
        matches!(
            self,
            Self::Transport(_) | Self::Unreached(_) | Self::Status(_, 502..=504)
        )
    }
}

/// What a status means to the viewer.
const fn refusal(status: u16) -> &'static str {
    match status {
        401 | 403 => {
            "Plex did not allow that. Your access may have changed. Ask the server's owner, or sign in again."
        }
        404 => "Plex does not have that any more. It may have been removed.",
        429 => "Plex is getting too many requests. Wait a minute, then try again.",
        500.. => "Plex has a problem right now. Try again in a moment.",
        _ => "Plex refused the request. Try again in a moment.",
    }
}

/// What Plex calls this app, in its device list and on its sign-in page.
const PRODUCT: &str = "Multiplex";

/// Player state after a failed track switch.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TrackPlayback {
    /// The old stream never stopped.
    Kept,
    /// The player dropped the old stream before the new one failed to load.
    Stopped,
}

/// The part selection PMS holds after a failed track switch.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PlexTracks {
    /// PMS holds the committed selection.
    Committed,
    /// PMS refused the restore and still holds the failed pick.
    Drifted,
}

fn track_switch_impact(playback: TrackPlayback, plex: PlexTracks) -> &'static str {
    match (playback, plex) {
        (TrackPlayback::Kept, PlexTracks::Committed) => {
            "Playback continues on your previous track."
        }
        (TrackPlayback::Kept, PlexTracks::Drifted) => {
            "Playback continues on your previous track. Plex still has the new track saved; Multiplex restores yours before the next transcode."
        }
        (TrackPlayback::Stopped, PlexTracks::Committed) => {
            "Playback stopped. Start it again to continue on your previous track."
        }
        (TrackPlayback::Stopped, PlexTracks::Drifted) => {
            "Playback stopped and Plex still has the new track saved. Choose your track again after restarting."
        }
    }
}

pub(crate) fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as u64
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Pin {
    pub id: u64,
    pub code: String,
    auth_token: Option<String>,
    pub expires_in: Option<u64>,
}

#[derive(Clone, Deserialize, Serialize)]
pub struct User {
    #[serde(default, deserialize_with = "lenient::text")]
    pub uuid: Option<String>,
    #[serde(deserialize_with = "lenient::whole_number")]
    pub id: u64,
    #[serde(default, deserialize_with = "lenient::text")]
    pub title: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub username: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub thumb: Option<String>,
}

/// The signed-in Plex account, as the user menu shows it.
#[derive(Clone, Debug, Default, Deserialize, Serialize)]
#[serde(rename_all = "camelCase", default)]
pub struct Account {
    #[serde(deserialize_with = "lenient::whole_number")]
    pub id: u64,
    #[serde(deserialize_with = "lenient::text")]
    pub uuid: Option<String>,
    #[serde(alias = "title", deserialize_with = "lenient::text")]
    friendly_title: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    username: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    pub email: Option<String>,
    #[serde(deserialize_with = "lenient::text")]
    pub thumb: Option<String>,
    #[serde(deserialize_with = "lenient::object")]
    subscription: Option<Subscription>,
    #[serde(deserialize_with = "lenient::text")]
    subscription_description: Option<String>,
}

#[derive(Clone, Debug, Default, Deserialize, Serialize)]
#[serde(default)]
struct Subscription {
    #[serde(deserialize_with = "lenient::flag")]
    active: bool,
}

impl Account {
    pub fn name(&self) -> &str {
        self.friendly_title
            .as_deref()
            .or(self.username.as_deref())
            .unwrap_or("Viewer")
    }

    /// The Plex Pass the account has: `Lifetime Plex Pass`.
    pub fn pass(&self) -> Option<&str> {
        let is_active = self.subscription.as_ref().is_some_and(|s| s.active);
        is_active.then(|| {
            self.subscription_description
                .as_deref()
                .unwrap_or("Plex Pass")
        })
    }
}

#[derive(Clone, Deserialize, Serialize)]
pub struct Profile {
    #[serde(deserialize_with = "lenient::name")]
    pub uuid: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub protected: bool,
    #[serde(default, deserialize_with = "lenient::text")]
    pub thumb: Option<String>,
}

#[derive(Deserialize)]
struct Friend {
    #[serde(rename = "idRaw", deserialize_with = "lenient::whole_number")]
    id: u64,
    #[serde(default, rename = "id", deserialize_with = "lenient::text")]
    uuid: Option<String>,
    #[serde(default, rename = "displayName", deserialize_with = "lenient::text")]
    title: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    username: Option<String>,
    #[serde(default, deserialize_with = "lenient::text")]
    avatar: Option<String>,
    #[serde(default, deserialize_with = "lenient::flag")]
    guest: bool,
}

#[derive(Deserialize)]
struct HomeIdentity {
    #[serde(deserialize_with = "lenient::whole_number")]
    id: u64,
    #[serde(default, deserialize_with = "lenient::text")]
    uuid: Option<String>,
    #[serde(default, deserialize_with = "lenient::flag")]
    guest: bool,
}

fn merge_friends(
    xml: Result<Vec<Friend>>,
    community: Result<Vec<Friend>>,
    home: &[HomeIdentity],
) -> Result<Vec<User>> {
    let friends = match (xml, community) {
        (Ok(mut xml), Ok(community)) => {
            xml.extend(community);
            xml
        }
        (Ok(friends), Err(_)) | (Err(_), Ok(friends)) => friends,
        (Err(error), Err(_)) => return Err(error),
    };
    // A Home guest can also appear in Community without the guest flag.
    let mut excluded: std::collections::HashSet<_> =
        friends.iter().filter(|f| f.guest).map(|f| f.id).collect();
    for guest in home.iter().filter(|p| p.guest) {
        excluded.insert(guest.id);
        if let Some(uuid) = &guest.uuid {
            excluded.extend(
                friends
                    .iter()
                    .filter(|f| f.uuid.as_ref() == Some(uuid))
                    .map(|f| f.id),
            );
        }
    }
    Ok(friends
        .into_iter()
        .filter(|f| f.id > 0 && excluded.insert(f.id))
        .map(|f| User {
            id: f.id,
            uuid: f.uuid,
            title: f.title.filter(|s| !s.is_empty()),
            username: f.username,
            thumb: f.avatar,
        })
        .collect())
}

fn friends_xml(xml: &str) -> Result<Vec<Friend>> {
    let invalid = || Error::Invalid("friends list".into());
    let doc = roxmltree::Document::parse(xml).map_err(|_| invalid())?;
    if !doc.root_element().has_tag_name("MediaContainer") {
        return Err(invalid());
    }
    let friends = doc
        .root_element()
        .children()
        .filter(|n| n.has_tag_name("User"));
    // Somebody without a number cannot be invited.
    Ok(friends
        .filter_map(|n| {
            Some(Friend {
                guest: matches!(n.attribute("guest"), Some("1" | "true")),
                uuid: n.attribute("uuid").map(str::to_owned),
                id: n
                    .attribute("id")
                    .and_then(|v| v.parse().ok())
                    .filter(|v| *v > 0)?,
                title: n
                    .attribute("title")
                    .filter(|s| !s.is_empty())
                    .map(str::to_owned),
                username: n.attribute("username").map(str::to_owned),
                avatar: n.attribute("thumb").map(str::to_owned),
            })
        })
        .collect())
}

impl User {
    pub fn name(&self) -> &str {
        self.title
            .as_deref()
            .or(self.username.as_deref())
            .unwrap_or("Viewer")
    }
}

#[derive(Clone, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct Room {
    #[serde(deserialize_with = "lenient::name")]
    pub id: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    pub source_uri: String,
    #[serde(default, deserialize_with = "members")]
    pub users: Vec<User>,
    #[serde(default, deserialize_with = "lenient::text")]
    pub syncplay_host: Option<String>,
    #[serde(default, deserialize_with = "lenient::number")]
    pub syncplay_port: Option<u16>,
    /// The account that made the room.
    #[serde(default, deserialize_with = "lenient::number")]
    pub created_by: Option<u64>,
    /// When it was made, in seconds.
    #[serde(default, deserialize_with = "lenient::number")]
    pub starts_at: Option<f64>,
}

/// Whoever has no name that can be shown is in the room all the same: it must not look abandoned.
fn members<'de, D: serde::Deserializer<'de>>(d: D) -> std::result::Result<Vec<User>, D::Error> {
    let mut users: Vec<User> = lenient::list(d)?;
    for user in &mut users {
        if user.title.is_none() && user.username.is_none() {
            user.title = Some("Someone".into());
        }
    }
    Ok(users)
}

impl Room {
    /// A room everybody but the account `user` has left. Plex keeps listing it to the last one in it
    /// until they leave too, or it expires. In one that somebody else made there is nothing to join.
    fn is_abandoned(&self, user: u64) -> bool {
        self.created_by.is_some_and(|host| host != user) && self.users.iter().all(|u| u.id == user)
    }
}

const LIBRARY_PROVIDER: &str = "com.plexapp.plugins.library";
const USER_SETTINGS: &str = "/api/v2/user?includeSubscriptions=1&includeProviders=1&includeSettings=1&includeSharedSettings=1";
const SHARED_SETTINGS: &str = "/api/v2/user/settings?sharedSettings=1";

#[derive(Clone, Debug, Deserialize, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct PinnedSource {
    #[serde(deserialize_with = "lenient::name")]
    pub machine_identifier: String,
    #[serde(deserialize_with = "lenient::name")]
    pub provider_identifier: String,
    #[serde(rename = "directoryID", deserialize_with = "lenient::name")]
    pub directory_id: String,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    pub key: String,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    pub source_type: String,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    pub title: String,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    pub server_friendly_name: String,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub is_full_owned_server: bool,
    #[serde(flatten)]
    pub extra: Map<String, Value>,
}

impl PinnedSource {
    fn library_type(kind: &str) -> &str {
        match kind {
            "movie" => "movies",
            "show" => "tv",
            "artist" => "music",
            other => other,
        }
    }

    fn library_key(kind: &str, machine: &str, directory: &str) -> String {
        format!("source--{kind}--{machine}--{LIBRARY_PROVIDER}--{directory}")
    }

    /// The kind this pin was saved as, for listing it before its server answers.
    pub(crate) fn media_kind(&self) -> Option<MediaKind> {
        match self.source_type.as_str() {
            "movies" | "movie" => Some(MediaKind::Movie),
            "tv" | "show" => Some(MediaKind::Tv),
            "music" | "artist" => Some(MediaKind::Music),
            "photo" | "photos" => Some(MediaKind::Photo),
            "livetv" => Some(MediaKind::LiveTv),
            _ => None,
        }
    }

    // A caller can re-pin a source read from an older client.
    fn sidebar_value(&self) -> Value {
        let mut pin = json!(self);
        if self.provider_identifier == LIBRARY_PROVIDER && !self.source_type.is_empty() {
            let kind = Self::library_type(&self.source_type);
            pin["sourceType"] = json!(kind);
            pin["key"] = json!(Self::library_key(
                kind,
                &self.machine_identifier,
                &self.directory_id
            ));
        }
        pin
    }

    pub(crate) fn same_source(&self, other: &Self) -> bool {
        self.machine_identifier == other.machine_identifier
            && self.provider_identifier == other.provider_identifier
            && self.directory_id == other.directory_id
    }
}

fn invalid_settings() -> Error {
    Error::Invalid("Plex sidebar settings".into())
}

// Keep the original document, including sources from providers with a different schema.
// Only missing settings may be initialized. Never replace an unreadable value on save.
fn experience(user: &Value) -> Result<Map<String, Value>> {
    let settings = user["settings"].as_array().ok_or_else(invalid_settings)?;
    let matches: Vec<_> = settings
        .iter()
        .filter(|s| s["id"] == "experience")
        .collect();
    if matches.len() > 1 {
        return Err(invalid_settings());
    }
    let mut data = match matches.first() {
        Some(entry) if entry["type"] == "json" => {
            serde_json::from_str(entry["value"].as_str().ok_or_else(invalid_settings)?)
                .map_err(|_| invalid_settings())?
        }
        Some(_) => return Err(invalid_settings()),
        None => Map::new(),
    };
    let sidebar = data
        .entry("sidebarSettings")
        .or_insert_with(|| json!({}))
        .as_object_mut()
        .ok_or_else(invalid_settings)?;
    sidebar
        .entry("hasCompletedSetup")
        .or_insert(Value::Bool(true));
    sidebar
        .entry("pinnedSources")
        .or_insert_with(|| json!([]))
        .as_array()
        .ok_or_else(invalid_settings)?;
    Ok(data)
}

fn pinned_sources(data: &Map<String, Value>) -> Vec<PinnedSource> {
    data["sidebarSettings"]["pinnedSources"]
        .as_array()
        .into_iter()
        .flatten()
        .filter_map(|source| PinnedSource::deserialize(source).ok())
        .collect()
}

pub(crate) fn room_rating_key<'a>(uri: &'a str, machine_id: &str) -> Result<&'a str> {
    let (server, path) = uri
        .strip_prefix("server://")
        .and_then(|source| source.split_once('/'))
        .ok_or(Error::Media)?;
    if server.is_empty() || server != machine_id {
        return Err(Error::Media);
    }
    path.strip_prefix(LIBRARY_PROVIDER)
        .and_then(|rest| rest.strip_prefix('/'))
        .unwrap_or(path)
        .strip_prefix("library/metadata/")
        .filter(|key| !key.is_empty() && !key.contains(['/', '\\', '?', '#']))
        .ok_or(Error::Media)
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Resource {
    #[serde(deserialize_with = "lenient::name")]
    client_identifier: String,
    #[serde(default, deserialize_with = "lenient::text")]
    name: Option<String>,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    provides: String,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    product_version: String,
    #[serde(default, deserialize_with = "lenient::flag")]
    owned: bool,
    #[serde(default, deserialize_with = "lenient::text")]
    access_token: Option<String>,
    #[serde(default, deserialize_with = "lenient::list")]
    connections: Vec<ServerConnection>,
}

/// The devices an account knows, servers among them.
#[derive(Deserialize)]
#[serde(transparent)]
struct Resources(#[serde(deserialize_with = "lenient::rows")] Vec<Resource>);

const SESSION_IDENTIFIER: &str = "X-Plex-Session-Identifier";

/// A channel Plex tuned for this device. It holds one of the server's tuners until it is reported
/// stopped. `id` is what the tune, the stream and every report call it.
#[derive(Clone)]
pub(crate) struct Tuned {
    pub url: Url,
    pub key: String,
    rating_key: String,
    pub id: Uuid,
}

/// How many requests the app sends one server at once.
pub(crate) const PARALLEL_REQUESTS: usize = 4;

#[derive(Clone)]
pub struct Client {
    agent: Agent,
    emulator: Option<String>,
    /// Whether it approves its own PINs, as only the emulator's can be.
    self_approving: bool,
    pub(crate) device: String,
    pub(crate) credentials: Option<crate::credentials::Store>,
    /// What servers are still to hear.
    places: crate::places::Shelf,
    /// Where what was opened is kept. Only the interactive app does that.
    cache: Option<crate::cache::Root>,
    /// How long a server may take to say who it is.
    identity_limit: Duration,
}

#[derive(Clone)]
pub struct VerifiedServerCandidate {
    pub endpoint: VerifiedEndpoint,
    owned: bool,
    token: String,
}

impl VerifiedServerCandidate {
    /// Whose it is and how it is reached: `Owned · Local`, `Shared · Relay`. One that was not asked yet
    /// says only the first.
    pub(crate) fn about(&self) -> String {
        let whose = if self.owned { "Owned" } else { "Shared" };
        let connection = &self.endpoint.connection;
        let how = match connection {
            _ if connection.uri.is_empty() => return whose.into(),
            _ if connection.relay => "Relay",
            _ if connection.local => "Local",
            _ => "Remote",
        };
        format!("{whose} · {how}")
    }
}

/// Servers still being probed when sign-in finished, by their place in the account's list. One
/// that could not be verified arrives as `None`.
pub(crate) type LateServers = Receiver<(usize, Option<VerifiedServerCandidate>)>;

/// How long a verified address waits for a better-ranked one that is still being probed.
const BETTER_ADDRESS_GRACE: Duration = Duration::from_millis(300);

/// What an address costs to use: direct HTTPS, then a bandwidth-capped relay, then plain HTTP.
fn address_class(connection: &ServerConnection) -> u8 {
    match (connection.is_https(), connection.relay) {
        (true, false) => 0,
        (true, true) => 1,
        (false, _) => 2,
    }
}

/// The address to use out of `ranked`, best first, as each probe answers with its rank. A verified
/// address wins once nothing better is pending, or after `grace` when what is pending is only
/// ranked higher within its own class. A relay or plain HTTP never wins over a pending better class.
fn best_address<T>(
    ranked: &[ServerConnection],
    probes: &Receiver<(usize, Option<T>)>,
    grace: Duration,
) -> Option<T> {
    let mut pending = vec![true; ranked.len()];
    let mut best: Option<(usize, T, Instant)> = None;
    loop {
        let wait = match &best {
            None => None,
            Some((rank, _, since)) => {
                let class = address_class(&ranked[*rank]);
                let mut better = (0..*rank).filter(|i| pending[*i]).peekable();
                if better.peek().is_none() {
                    break;
                }
                better
                    .all(|i| address_class(&ranked[i]) == class)
                    .then(|| grace.saturating_sub(since.elapsed()))
            }
        };
        let answer = match wait {
            Some(left) => probes.recv_timeout(left),
            None => probes.recv().map_err(|_| RecvTimeoutError::Disconnected),
        };
        let Ok((rank, verified)) = answer else {
            break;
        };
        pending[rank] = false;
        if let Some(verified) = verified
            && best.as_ref().is_none_or(|(current, ..)| rank < *current)
        {
            // Moving up within a class keeps the time already waited.
            let since = best
                .as_ref()
                .filter(|(i, ..)| address_class(&ranked[*i]) == address_class(&ranked[rank]))
                .map_or_else(Instant::now, |(.., since)| *since);
            best = Some((rank, verified, since));
        }
    }
    best.map(|(_, verified, _)| verified)
}

/// Waits until it is known which of `count` servers opens, and returns those verified by then.
/// They are in order of preference, so only the ones ahead of the first that answered still matter,
/// and `last_used`, which opens again when it can.
fn first_servers<T>(
    answers: &Receiver<(usize, Option<T>)>,
    count: usize,
    last_used: Option<usize>,
) -> Vec<T> {
    let mut known: Vec<Option<Option<T>>> = (0..count).map(|_| None).collect();
    while last_used.is_some_and(|index| known[index].is_none())
        || known
            .iter()
            .find(|answer| !matches!(answer, Some(None)))
            .is_some_and(Option::is_none)
    {
        let Ok((index, server)) = answers.recv() else {
            break;
        };
        known[index] = Some(server);
    }
    known.into_iter().flatten().flatten().collect()
}

/// How long a request may take before the server is doubted.
const LONG: Duration = Duration::from_secs(4);

/// How the requests to one server fare, for whoever looks after it.
#[derive(Default)]
pub(crate) struct Pulse(Mutex<Beat>);

#[derive(Default)]
struct Beat {
    /// Whether the last one to end found nobody there.
    is_lost: bool,
    /// Whether the server was looked for and is not there. Nothing is asked of it then.
    is_gone: bool,
    /// When those under way began, and whether the server was doubted for them already.
    waiting: Vec<(Instant, bool)>,
}

impl Pulse {
    fn beat(&self) -> MutexGuard<'_, Beat> {
        self.0.lock().unwrap_or_else(PoisonError::into_inner)
    }

    fn follow<T>(&self, request: impl FnOnce() -> Result<T>) -> Result<T> {
        let began = Instant::now();
        self.beat().waiting.push((began, false));
        let answer = request();
        let mut beat = self.beat();
        if let Some(place) = beat.waiting.iter().position(|(since, _)| *since == began) {
            beat.waiting.swap_remove(place);
        }
        beat.is_lost = answer.as_ref().is_err_and(Error::is_lost);
        answer
    }

    /// The server was looked for, and answers or does not.
    pub(crate) fn found(&self, answers: bool) {
        let mut beat = self.beat();
        beat.is_lost = !answers;
        beat.is_gone = !answers;
    }

    pub(crate) fn is_gone(&self) -> bool {
        self.beat().is_gone
    }

    pub(crate) fn is_lost(&self) -> bool {
        self.beat().is_lost
    }

    /// Whether there is a reason to ask the server if it is there. A request that takes long is one
    /// only once.
    pub(crate) fn is_in_doubt(&self, now: Instant) -> bool {
        let mut beat = self.beat();
        let mut is_slow = false;
        for (since, is_known) in &mut beat.waiting {
            if !*is_known && now.saturating_duration_since(*since) >= LONG {
                *is_known = true;
                is_slow = true;
            }
        }
        beat.is_lost || is_slow
    }
}

#[derive(Clone)]
pub struct Session {
    pub servers: Vec<VerifiedServerCandidate>,
    pulse: Arc<Pulse>,
    places: Arc<crate::places::Places>,
    client: Client,
    pub user: Account,
    pub endpoint: VerifiedEndpoint,
    account_token: String,
    server_token: String,
    /// What was read of this server before.
    kept: Option<Arc<crate::cache::Kept>>,
    /// Whether that answers, and nobody else: the server was not found yet, or is not asked.
    is_on_disk: bool,
}

/// What a picture from a public image host is kept under.
fn face_name(thumb: &str) -> String {
    format!("public:{thumb}")
}

const VISIT: &str = "visit";
const PINS: &str = "pins";
const ROOMS: &str = "rooms";
const FRIENDS: &str = "friends";
const PROFILES: &str = "profiles";

/// Who the viewer watches with, and the profiles beside theirs.
#[derive(Default)]
pub(crate) struct Company {
    /// `None` for what was never read.
    pub rooms: Option<Vec<Room>>,
    pub friends: Option<Vec<User>>,
    pub profiles: Vec<Profile>,
}

/// Whose library it was, and on which server.
#[derive(Deserialize, Serialize)]
struct Visit {
    user: Account,
    server_name: String,
    servers: Vec<VisitedServer>,
}

#[derive(Deserialize, Serialize)]
struct VisitedServer {
    machine: String,
    name: String,
    owned: bool,
}

/// Whether what is at `path` is worth keeping: pages, but neither searches nor what a player asks.
/// What is on television now is not true for long.
fn is_kept(path: &str) -> bool {
    ["/library/", "/hubs", "/playlists"]
        .iter()
        .any(|folder| path.starts_with(folder))
        && !path.starts_with("/hubs/search")
        && !path.contains("includeMarkers=")
}

impl Client {
    pub fn new(emulator: Option<&str>) -> Result<Self> {
        let emulator = emulator
            .map(|value| {
                let url = Url::parse(value).map_err(|_| Error::Origin)?;
                if !matches!(url.scheme(), "http" | "https")
                    || !matches!(url.host_str(), Some("127.0.0.1" | "localhost" | "[::1]"))
                    || !url.username().is_empty()
                    || url.password().is_some()
                    || url.path() != "/"
                    || url.query().is_some()
                    || url.fragment().is_some()
                {
                    return Err(Error::Origin);
                }
                Ok(url.origin().ascii_serialization())
            })
            .transpose()?;
        let agent = Agent::config_builder()
            .https_only(emulator.is_none())
            .max_redirects(0)
            .http_status_as_error(false)
            .timeout_global(Some(Duration::from_secs(10)))
            // Fewer, and every round of parallel requests opens a connection again.
            .max_idle_connections_per_host(PARALLEL_REQUESTS)
            .build()
            .into();
        Ok(Self {
            agent,
            self_approving: emulator.is_some(),
            emulator,
            credentials: None,
            places: Default::default(),
            cache: None,
            device: Uuid::new_v4().to_string(),
            identity_limit: crate::reach::identity_limit(0),
        })
    }

    fn base<'a>(&'a self, live: &'a str) -> &'a str {
        self.emulator.as_deref().unwrap_or(live)
    }

    fn request(
        &self,
        method: &str,
        base: &str,
        path: &str,
        token: Option<&str>,
        body: Option<Value>,
    ) -> Result<ureq::Body> {
        // Query strings may contain a Home PIN.
        let operation = path.split('?').next().unwrap_or(path);
        let failed = || Error::Transport(operation.to_owned());
        let mut request = Request::builder()
            .method(method)
            .uri(format!("{base}{path}"))
            .header(
                "Accept",
                if path == "/api/users" {
                    "application/xml"
                } else if path.starts_with("/photo/:/transcode?") {
                    "image/jpeg, image/png, image/webp"
                } else {
                    "application/json"
                },
            )
            .header("Content-Type", "application/json")
            .header(
                "X-Plex-Product",
                if matches!(path, USER_SETTINGS | SHARED_SETTINGS) {
                    "Plex Web"
                } else {
                    PRODUCT
                },
            )
            .header("X-Plex-Version", env!("CARGO_PKG_VERSION"))
            // Live PMS answers a transcode request from "linux" or "macos" with HTTP 400, whatever
            // platform its query names.
            .header(
                "X-Plex-Platform",
                if path.starts_with("/video/:/transcode/") {
                    "Web"
                } else {
                    std::env::consts::OS
                },
            )
            .header("X-Plex-Device", "Desktop")
            .header("X-Plex-Device-Name", "Multiplex Desktop")
            .header("X-Plex-Client-Identifier", &self.device);
        if path == SHARED_SETTINGS {
            request = request.header("X-Plex-Session-Identifier", Uuid::new_v4().to_string());
        }
        if let Some(token) = token {
            request = request.header("X-Plex-Token", token);
        }
        let request = request
            .body(body.map(|v| v.to_string()).unwrap_or_default())
            .map_err(|_| failed())?;
        // Probe ranked candidates quickly without shortening normal PMS requests. PMS answers a tune
        // once the tuner delivers, which can take well over ten seconds.
        let limit = match path {
            "/identity" => Some(self.identity_limit),
            _ if operation.starts_with("/livetv/dvrs/") && operation.ends_with("/tune") => {
                Some(Duration::from_secs(30))
            }
            _ => None,
        };
        let response = match limit {
            Some(limit) => request
                .with_agent(&self.agent)
                .configure()
                .timeout_global(Some(limit))
                .run(),
            None => self.agent.run(request),
        }
        .map_err(|_| failed())?;
        if !response.status().is_success() {
            return Err(Error::Status(
                operation.to_owned(),
                response.status().as_u16(),
            ));
        }
        Ok(response.into_body())
    }

    fn get<T: DeserializeOwned>(&self, base: &str, path: &str, token: Option<&str>) -> Result<T> {
        parse(path, self.request("GET", base, path, token, None)?)
    }

    /// A PIN for [`Self::sign_in_page`]. Its code is long and nobody types it. Made where that page
    /// looks it up: plex.tv has no IPv6 address, so a PIN made there can seem to come from another
    /// device, and the page then warns of an attack.
    pub fn pin(&self) -> Result<Pin> {
        self.request(
            "POST",
            self.base("https://clients.plex.tv"),
            "/api/v2/pins?strong=true",
            None,
            None,
        )?
        .read_json()
        .map_err(|_| Error::Invalid("PIN".into()))
    }

    /// Plex's own page to sign in on with `pin`. It sends the browser to `forward` afterwards.
    pub(crate) fn sign_in_page(&self, pin: &Pin, forward: Option<&str>) -> String {
        let mut query = form_urlencoded::Serializer::new(String::new());
        query
            .append_pair("clientID", &self.device)
            .append_pair("code", &pin.code)
            .append_pair("context[device][product]", PRODUCT);
        if let Some(forward) = forward {
            query.append_pair("forwardUrl", forward);
        }
        format!("https://app.plex.tv/auth#?{}", query.finish())
    }

    pub fn approve_local(&self, pin: &Pin) -> Result<()> {
        let origin = self.emulator.as_deref().ok_or(Error::Origin)?;
        self.request(
            "POST",
            origin,
            &format!("/emulate/pins/{}/approve", pin.id),
            None,
            None,
        )?;
        Ok(())
    }

    pub fn poll(&self, pin: &Pin) -> Result<Option<Session>> {
        self.poll_token(pin)?
            .map(|token| self.connect_with_token(&token))
            .transpose()
    }

    /// The account token, once the PIN is approved. Plex hands it over only here, so keep it
    /// before anything else can fail.
    pub(crate) fn poll_token(&self, pin: &Pin) -> Result<Option<String>> {
        let plex = self.base("https://clients.plex.tv");
        let query = form_urlencoded::Serializer::new(String::new())
            .append_pair("code", &pin.code)
            .finish();
        let response: Pin = match self.get(plex, &format!("/api/v2/pins/{}?{query}", pin.id), None)
        {
            Err(Error::Status(_, 404 | 410)) => return Err(Error::PinExpired),
            response => response?,
        };
        if response.id != pin.id || response.code != pin.code {
            return Err(Error::Invalid("PIN".into()));
        }
        let Some(token) = response.auth_token.filter(|s| !s.is_empty()) else {
            if response.expires_in == Some(0) {
                return Err(Error::PinExpired);
            }
            return Ok(None);
        };
        Ok(Some(token))
    }

    /// Signs in and waits for every server the account can reach.
    pub fn connect_with_token(&self, token: &str) -> Result<Session> {
        let (mut session, late) = self.connect(token, None)?;
        session.wait_for_servers(&late);
        Ok(session)
    }

    /// Gives each server longer to say who it is, for one that is only slow.
    pub(crate) fn with_identity_limit(mut self, limit: Duration) -> Self {
        self.identity_limit = limit;
        self
    }

    /// Signs in on `wanted` when the account lists it, else on the first server in the account's
    /// list that can be reached. The rest arrive as they are verified. If `wanted` cannot be reached
    /// this fails, and says which others can: moving to one is the viewer's choice.
    pub(crate) fn connect(
        &self,
        token: &str,
        wanted: Option<&str>,
    ) -> Result<(Session, LateServers)> {
        let (user, resources) = std::thread::scope(|scope| {
            let user = scope.spawn(|| self.account(token));
            let resources = self.get(
                self.base("https://plex.tv"),
                "/api/v2/resources?includeHttps=1&includeRelay=1&includeIPv6=1",
                Some(token),
            );
            let user = user.join();
            (
                user.unwrap_or_else(|_| Err(Error::Invalid("account".into()))),
                resources,
            )
        });
        let user = user?;
        let Resources(mut resources) = resources?;
        resources.sort_by_key(|resource| !resource.owned);
        let policy = if self.emulator.is_some() {
            ConnectionSchemePolicy::AllowExplicitLanHttp
        } else {
            ConnectionSchemePolicy::HttpsOnly
        };
        let mut unique_servers: Vec<PlexServerResource> = vec![];
        for resource in resources {
            if !resource.provides.split(',').any(|s| s == "server")
                || resource.client_identifier.is_empty()
                || unique_servers
                    .iter()
                    .any(|s| s.machine_identifier == resource.client_identifier)
            {
                continue;
            }
            unique_servers.push(PlexServerResource {
                name: resource
                    .name
                    .unwrap_or_else(|| resource.client_identifier.clone()),
                machine_identifier: resource.client_identifier,
                product_version: resource.product_version,
                owned: resource.owned,
                access_token: resource.access_token,
                connections: resource.connections,
            });
        }
        // Probe every server at once, off this thread, so an unreachable one never stalls sign-in.
        let wanted = unique_servers
            .iter()
            .position(|server| Some(server.machine_identifier.as_str()) == wanted);
        let mut choices: Vec<_> = unique_servers
            .iter()
            .map(|server| Choice {
                machine_id: server.machine_identifier.clone(),
                name: server.name.clone(),
                reachable: false,
            })
            .collect();
        let count = unique_servers.len();
        let (found, late) = channel();
        let mut answered = vec![];
        for (index, server) in unique_servers.into_iter().enumerate() {
            let (client, token, found) = (self.clone(), token.to_owned(), found.clone());
            let answers = Arc::new(AtomicBool::new(false));
            answered.push(answers.clone());
            std::thread::spawn(move || {
                let _ = found.send((index, client.verify_server(server, policy, token, &answers)));
            });
        }
        drop(found);
        let mut servers = first_servers(&late, count, wanted);
        let open = match wanted {
            Some(index) => {
                let id = &choices[index].machine_id;
                servers
                    .iter()
                    .find(|s| s.endpoint.machine_identifier == *id)
            }
            None => servers.first(),
        };
        let Some(open) = open.cloned() else {
            // Which of the others can be reached is worth the wait now.
            servers.extend(late.iter().filter_map(|(_, server)| server));
            for choice in &mut choices {
                choice.reachable = servers
                    .iter()
                    .any(|s| s.endpoint.machine_identifier == choice.machine_id);
            }
            let index = wanted.unwrap_or(0);
            let why = match answered.get(index) {
                None => Why::NoServers,
                Some(answers) if answers.load(Ordering::Acquire) => Why::ServerError,
                Some(_) => Why::Server,
            };
            return Err(Unreached {
                why,
                server: choices
                    .get(index)
                    .map(|s| (s.machine_id.clone(), s.name.clone())),
                servers: choices,
            }
            .into());
        };
        let mut session = Session {
            client: self
                .clone()
                .with_identity_limit(crate::reach::identity_limit(0)),
            user,
            pulse: Arc::default(),
            places: Arc::default(),
            endpoint: open.endpoint,
            server_token: open.token,
            account_token: token.to_owned(),
            servers,
            kept: None,
            is_on_disk: false,
        };
        session.places = session.open_places();
        session.kept = session.cache_folder();
        Ok((session, late))
    }

    fn account(&self, token: &str) -> Result<Account> {
        self.get(
            self.base("https://clients.plex.tv"),
            "/api/v2/user",
            Some(token),
        )
    }

    /// Who is signed in, and the Plex Home profiles there are.
    pub(crate) fn home(&self, token: &str) -> Result<(Account, Vec<Profile>)> {
        Ok((self.account(token)?, self.home_users(token)?))
    }

    fn home_users<T: DeserializeOwned>(&self, token: &str) -> Result<Vec<T>> {
        #[derive(Deserialize)]
        #[serde(untagged, bound = "T: DeserializeOwned")]
        enum Profiles<T> {
            Home {
                #[serde(deserialize_with = "lenient::rows")]
                users: Vec<T>,
            },
            #[serde(deserialize_with = "lenient::rows")]
            List(Vec<T>),
        }
        let (Profiles::Home { users } | Profiles::List(users)) = self.get(
            self.base("https://plex.tv"),
            "/api/v2/home/users",
            Some(token),
        )?;
        Ok(users)
    }

    /// Signs in to another Plex Home profile, and gives its sign-in.
    pub(crate) fn profile_token(
        &self,
        token: &str,
        profile: &Profile,
        pin: Option<&str>,
    ) -> Result<String> {
        let uuid = &profile.uuid;
        if uuid.is_empty()
            || !uuid
                .bytes()
                .all(|c| c.is_ascii_alphanumeric() || b"-_".contains(&c))
        {
            return Err(Error::Invalid("profile identifier".into()));
        }
        let mut path = format!("/api/v2/home/users/{uuid}/switch");
        if let Some(pin) = pin {
            if pin.len() != 4 || !pin.bytes().all(|b| b.is_ascii_digit()) {
                return Err(Error::ProfilePin);
            }
            path.push_str("?pin=");
            path.push_str(pin);
        }
        #[derive(Deserialize)]
        struct Login {
            #[serde(rename = "authToken", alias = "authenticationToken")]
            token: String,
        }
        let login = self
            .request(
                "POST",
                self.base("https://plex.tv"),
                &path,
                Some(token),
                None,
            )
            .map_err(|error| match error {
                Error::Status(_, 400 | 401 | 403 | 422) if pin.is_some() => {
                    Error::PinRefused(profile.title.clone())
                }
                error => error,
            })?
            .read_json::<Login>()
            .map_err(|_| Error::Invalid("profile switch".into()))?;
        if login.token.is_empty() {
            return Err(Error::Invalid("profile token".into()));
        }
        Ok(login.token)
    }

    /// Carries no Plex token or client identifier.
    pub(crate) fn public_image(&self, thumb: &str) -> Result<Vec<u8>> {
        let url = match self.emulator.as_deref() {
            Some(origin) => {
                let base = Url::parse(origin).map_err(|_| Error::Media)?;
                base.join(thumb)
                    .ok()
                    .filter(|url| url.origin() == base.origin())
            }
            None => Url::parse(thumb).ok().filter(|url| url.scheme() == "https"),
        }
        .ok_or(Error::Media)?;
        let failed = || Error::Transport("artwork".into());
        let response = self
            .agent
            .get(url.as_str())
            .config()
            // plex.tv keeps the pictures of people elsewhere. Nothing secret goes along.
            .max_redirects(3)
            .build()
            .call()
            .map_err(|_| failed())?;
        if !response.status().is_success() {
            return Err(failed());
        }
        response
            .into_body()
            .with_config()
            .limit(8 * 1024 * 1024)
            .read_to_vec()
            .map_err(|_| Error::Invalid("artwork".into()))
    }

    /// Probes a server's addresses at once and settles on one whose machine ID matches. Probes left
    /// behind end on their own timeout.
    fn verify_server(
        &self,
        server: PlexServerResource,
        policy: ConnectionSchemePolicy,
        account_token: String,
        answers: &Arc<AtomicBool>,
    ) -> Option<VerifiedServerCandidate> {
        let ranked: Vec<_> = rank_connections(&server, &server.machine_identifier, policy)
            .ok()?
            .into_iter()
            .filter_map(|candidate| {
                let mut conn = candidate.connection;
                conn.uri = conn.uri.trim_end_matches('/').to_owned();
                if self
                    .emulator
                    .as_ref()
                    .is_some_and(|origin| origin != &conn.uri)
                    || !Url::parse(&conn.uri)
                        .is_ok_and(|u| u.origin().ascii_serialization() == conn.uri)
                {
                    return None;
                }
                Some(conn)
            })
            .collect();
        let (verified, probes) = channel();
        for (rank, conn) in ranked.iter().cloned().enumerate() {
            let (client, verified, answers) = (self.clone(), verified.clone(), answers.clone());
            let (name, expected) = (server.name.clone(), server.machine_identifier.clone());
            std::thread::spawn(move || {
                let _ =
                    verified.send((rank, client.probe(name, conn, &expected, policy, &answers)));
            });
        }
        drop(verified);
        Some(VerifiedServerCandidate {
            endpoint: best_address(&ranked, &probes, BETTER_ADDRESS_GRACE)?,
            owned: server.owned,
            token: server.access_token.unwrap_or(account_token),
        })
    }

    fn probe(
        &self,
        name: String,
        conn: ServerConnection,
        expected: &str,
        policy: ConnectionSchemePolicy,
        answers: &AtomicBool,
    ) -> Option<VerifiedEndpoint> {
        let start = Instant::now();
        let identity = self.get::<Value>(&conn.uri, "/identity", None);
        // Something is there, only not as it should be.
        if matches!(identity, Err(Error::Status(..))) {
            answers.store(true, Ordering::Release);
        }
        let identity = identity.ok()?;
        let observed = identity["MediaContainer"]["machineIdentifier"].as_str()?;
        let latency = start.elapsed().as_millis() as u32;
        verify_endpoint(name, conn, observed, expected, policy, latency, now_ms()).ok()
    }

    pub fn with_credentials(self) -> Result<Self> {
        let store = crate::credentials::Store::new(self.emulator.as_deref())?;
        let mut client = self.with_store(store);
        client.cache = crate::cache::Root::new();
        Ok(client)
    }

    pub(crate) fn with_store(mut self, store: crate::credentials::Store) -> Self {
        // Without a folder to keep it in, this launch is a device of its own.
        if let Ok(device) = store.device() {
            self.device = device;
        }
        self.credentials = Some(store);
        self
    }

    pub(crate) fn persist(&self, token: &str) -> Result<()> {
        if let Some(store) = &self.credentials {
            store.update(Some(token))?;
        }
        Ok(())
    }

    /// Forgets the sign-in, everything that was read with it, and what its servers were still to hear.
    pub(crate) fn forget(&self) -> Result<()> {
        if let Some(cache) = &self.cache {
            cache.wipe().map_err(|_| Error::Wipe)?;
        }
        if let Some(store) = &self.credentials {
            let dir = crate::downloads::places_of(self.origin())?;
            self.places.forget(Some(&dir))?;
            store.update(None)?;
        }
        Ok(())
    }

    /// Keeps what is opened in `dir`.
    #[cfg(test)]
    pub(crate) fn with_cache_in(mut self, dir: &std::path::Path) -> Self {
        self.cache = Some(crate::cache::Root::at(dir.to_owned()));
        self
    }

    pub(crate) fn cache(&self) -> Option<&crate::cache::Root> {
        self.cache.as_ref()
    }

    /// The account and server of `login` as they were open last, without asking anybody.
    pub(crate) fn open_kept(
        &self,
        token: &str,
        login: &crate::downloads::Login,
    ) -> Option<Session> {
        let kept = Arc::new(self.cache.as_ref()?.of(&login.scope));
        let visit: Visit = kept.parse(VISIT)?;
        let endpoint = |machine: &str, name: &str| VerifiedEndpoint {
            machine_identifier: machine.to_owned(),
            server_name: name.to_owned(),
            // Nothing is asked of it.
            connection: ServerConnection {
                uri: String::new(),
                protocol: ConnectionProtocol::Https,
                address: String::new(),
                port: None,
                local: false,
                relay: false,
                ipv6: false,
            },
            latency_ms: 0,
            verified_at_ms: 0,
        };
        let servers = visit.servers.iter().map(|server| VerifiedServerCandidate {
            endpoint: endpoint(&server.machine, &server.name),
            owned: server.owned,
            token: String::new(),
        });
        let mut session = Session {
            servers: servers.collect(),
            pulse: Arc::default(),
            places: Arc::default(),
            client: self.clone(),
            user: visit.user,
            endpoint: endpoint(&login.scope.server, &visit.server_name),
            account_token: token.to_owned(),
            server_token: String::new(),
            kept: Some(kept),
            is_on_disk: true,
        };
        session.places = session.open_places();
        // One that says it is somebody else's is not shown.
        (crate::downloads::Scope::new(&session) == login.scope).then_some(session)
    }

    pub(crate) fn origin(&self) -> &str {
        self.emulator.as_deref().unwrap_or("plex.tv")
    }
    pub(crate) fn is_self_approving(&self) -> bool {
        self.self_approving
    }
    /// Waits for someone to sign in, as on live Plex, on a fixture's origin.
    #[cfg(test)]
    pub(crate) fn approved_by_a_person(mut self) -> Self {
        self.self_approving = false;
        self
    }
    pub fn is_emulator(&self) -> bool {
        self.emulator.is_some()
    }
}

/// The most that is read of one answer.
const LONGEST: u64 = 64 * 1024 * 1024;

fn parse<T: DeserializeOwned>(path: &str, body: ureq::Body) -> Result<T> {
    body.into_with_config()
        .limit(LONGEST)
        .read_json()
        .map_err(|_| Error::Invalid(path.to_owned()))
}

fn rating_action(action: &str, key: &str) -> Result<String> {
    crate::catalog::validate_key(key)?;
    Ok(format!("/actions/{action}?ratingKey={key}"))
}

fn syncplay_host_allowed(host: &str) -> bool {
    (host.ends_with(".plex.tv") || host.ends_with(".syncplay.plex.services"))
        && host
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b".-".contains(&c))
}

impl Session {
    /// Adds every server that was still being probed when sign-in finished.
    pub(crate) fn wait_for_servers(&mut self, late: &LateServers) {
        let mut found: Vec<_> = late.iter().collect();
        found.sort_by_key(|(index, _)| *index);
        self.servers
            .extend(found.into_iter().filter_map(|(_, server)| server));
    }

    /// Resolve media exclusively against previously verified servers and their own tokens.
    pub(crate) fn room_source<'a>(&self, uri: &'a str) -> Result<(usize, &'a str)> {
        self.servers
            .iter()
            .enumerate()
            .find_map(|(index, server)| {
                room_rating_key(uri, &server.endpoint.machine_identifier)
                    .ok()
                    .map(|key| (index, key))
            })
            .ok_or(Error::Media)
    }

    /// Where this viewer was in titles, as far as the server does not know it yet.
    pub(crate) fn places(&self) -> &Arc<crate::places::Places> {
        &self.places
    }
    fn open_places(&self) -> Arc<crate::places::Places> {
        let scope = crate::downloads::Scope::new(self);
        let is_kept = self.client.credentials.is_some();
        self.client.places.of(&scope, is_kept)
    }
    fn cache_folder(&self) -> Option<Arc<crate::cache::Kept>> {
        let scope = crate::downloads::Scope::new(self);
        Some(Arc::new(self.client.cache.as_ref()?.of(&scope)))
    }

    /// Whether this app keeps files of its own, as only the interactive one does.
    pub(crate) fn keeps_files(&self) -> bool {
        self.client.credentials.is_some()
    }

    pub(crate) fn is_on_disk(&self) -> bool {
        self.is_on_disk
    }

    /// This server as it was read before.
    pub(crate) fn as_kept(&self) -> Option<Self> {
        self.kept.is_some().then(|| Self {
            is_on_disk: true,
            ..self.clone()
        })
    }

    fn tokens(&self) -> [&str; 2] {
        [&self.account_token, &self.server_token]
    }

    /// What was kept under `name`.
    pub(crate) fn read_kept<T: DeserializeOwned>(&self, name: &str) -> Result<T> {
        let kept = self.kept.as_ref().and_then(|kept| kept.parse(name));
        kept.ok_or_else(|| Error::Transport(name.to_owned()))
    }

    /// Reads an answer, and keeps it under `name`.
    fn keep<T: DeserializeOwned>(&self, name: &str, body: ureq::Body) -> Result<T> {
        let invalid = || Error::Invalid(name.to_owned());
        let Some(kept) = &self.kept else {
            return parse(name, body);
        };
        let bytes = body.into_with_config().limit(LONGEST).read_to_vec();
        let bytes = bytes.map_err(|_| invalid())?;
        let value = serde_json::from_slice(&bytes).map_err(|_| invalid())?;
        kept.write_json(name, &bytes, &self.tokens());
        Ok(value)
    }

    /// Keeps something that is not the answer to one request of the server, for the next time.
    pub(crate) fn keep_value(&self, name: &str, value: &impl Serialize) {
        if let Some(kept) = &self.kept {
            kept.write_value(name, value, &self.tokens());
        }
    }

    /// Keeps whose library this is, to open it before anybody answers the next time.
    fn remember_visit(&self) {
        let Some(kept) = self.kept.as_ref().filter(|_| !self.is_on_disk) else {
            return;
        };
        let servers = self.servers.iter().map(|server| VisitedServer {
            machine: server.endpoint.machine_identifier.clone(),
            name: server.endpoint.server_name.clone(),
            owned: server.owned,
        });
        let visit = Visit {
            user: self.user.clone(),
            server_name: self.endpoint.server_name.clone(),
            servers: servers.collect(),
        };
        kept.write_value(VISIT, &visit, &self.tokens());
    }

    pub(crate) fn remember_downloads(&self) -> Result<()> {
        self.remember_visit();
        if self.client.credentials.is_some() {
            crate::downloads::Scope::new(self).remember(
                &self.account_token,
                &self.endpoint.server_name,
                Some(self.user.name()),
            )?;
        }
        Ok(())
    }
    pub(crate) fn persist(&self) -> Result<()> {
        self.client.persist(&self.account_token)
    }
    pub(crate) fn sign_out(&self) -> Result<()> {
        self.client.forget()
    }
    pub(crate) fn library_source(&self, key: String, kind: &str, title: String) -> PinnedSource {
        let source_type = PinnedSource::library_type(kind);
        let machine = &self.endpoint.machine_identifier;
        PinnedSource {
            key: PinnedSource::library_key(source_type, machine, &key),
            source_type: source_type.into(),
            machine_identifier: machine.clone(),
            provider_identifier: LIBRARY_PROVIDER.into(),
            directory_id: key,
            title,
            server_friendly_name: self.endpoint.server_name.clone(),
            is_full_owned_server: self.servers.iter().any(|s| {
                s.owned && s.endpoint.machine_identifier == self.endpoint.machine_identifier
            }),
            extra: Map::new(),
        }
    }

    fn fetch_experience(&self) -> Result<Map<String, Value>> {
        let user = self.client.get(
            self.client.base("https://clients.plex.tv"),
            USER_SETTINGS,
            Some(&self.account_token),
        )?;
        experience(&user)
    }

    pub fn fetch_pinned_sources(&self) -> Result<Vec<PinnedSource>> {
        if self.is_on_disk {
            return self.read_kept(PINS);
        }
        let pins = pinned_sources(&self.fetch_experience()?);
        self.keep_pins(&pins);
        Ok(pins)
    }

    fn keep_pins(&self, pins: &[PinnedSource]) {
        if let Some(kept) = &self.kept {
            kept.write_value(PINS, &pins, &self.tokens());
        }
    }

    /// Apply the requested state to a fresh read, even if another client changed the pins.
    pub fn toggle_pinned_source(
        &self,
        source: &PinnedSource,
        pinned: bool,
    ) -> Result<Vec<PinnedSource>> {
        let mut data = self.fetch_experience()?;
        let sidebar = data
            .get_mut("sidebarSettings")
            .ok_or_else(invalid_settings)?;
        let pins = sidebar["pinnedSources"]
            .as_array_mut()
            .ok_or_else(invalid_settings)?;
        let matches = |p: &Value| {
            p["machineIdentifier"] == source.machine_identifier
                && p["providerIdentifier"] == source.provider_identifier
                && p["directoryID"] == source.directory_id
        };
        if pins.iter().any(matches) == pinned {
            return Ok(pinned_sources(&data));
        }
        if pinned {
            pins.push(source.sidebar_value());
        } else {
            pins.retain(|p| !matches(p));
        }
        let updated = pinned_sources(&data);
        let settings = json!([{
            "id":"experience", "type":"json", "value":Value::Object(data).to_string(), "hidden":true
        }]);
        self.client.request(
            "POST",
            self.client.base("https://clients.plex.tv"),
            SHARED_SETTINGS,
            Some(&self.account_token),
            Some(json!({"value":settings.to_string()})),
        )?;
        self.keep_pins(&updated);
        Ok(updated)
    }

    pub fn profiles(&self) -> Result<Vec<Profile>> {
        let profiles: Vec<Profile> = self.client.home_users(&self.account_token)?;
        self.keep_value(PROFILES, &profiles);
        Ok(profiles)
    }

    pub fn switch_profile(&self, profile: &Profile, pin: Option<&str>) -> Result<Self> {
        let token = self
            .client
            .profile_token(&self.account_token, profile, pin)?;
        self.client.connect_with_token(&token)
    }

    pub fn friends(&self) -> Result<Vec<User>> {
        let friends = self.read_friends()?;
        self.keep_value(FRIENDS, &friends);
        Ok(friends)
    }

    /// The rooms, friends and Plex Home profiles as they were read last, which needs nobody's answer.
    pub(crate) fn company_before(&self) -> Company {
        Company {
            rooms: self.read_kept(ROOMS).ok(),
            friends: self.read_kept(FRIENDS).ok(),
            profiles: self.read_kept(PROFILES).unwrap_or_default(),
        }
    }

    fn read_friends(&self) -> Result<Vec<User>> {
        std::thread::scope(|scope| {
            let community = scope.spawn(|| self.community_friends());
            let home = scope.spawn(|| self.client.home_users::<HomeIdentity>(&self.account_token));
            let xml = self.plex_friends();
            merge_friends(
                xml,
                community
                    .join()
                    .unwrap_or_else(|_| Err(Error::Invalid("Community friends".into()))),
                &home.join().ok().and_then(Result::ok).unwrap_or_default(),
            )
        })
    }

    fn community_friends(&self) -> Result<Vec<Friend>> {
        #[derive(Deserialize)]
        struct Response {
            data: Data,
        }
        #[derive(Deserialize)]
        struct Data {
            #[serde(rename = "allFriendsV2", deserialize_with = "lenient::rows")]
            friends: Vec<Connection>,
        }
        #[derive(Deserialize)]
        struct Connection {
            #[serde(deserialize_with = "lenient::subject")]
            user: Friend,
        }
        let path = if self.client.is_emulator() {
            "/community/api"
        } else {
            "/api"
        };
        let query = "query GetAllFriends { allFriendsV2 { user { avatar displayName id username idRaw } createdAt } }";
        let response = self
            .client
            .request(
                "POST",
                self.client.base("https://community.plex.tv"),
                path,
                Some(&self.account_token),
                Some(json!({ "query": query })),
            )?
            .read_json::<Response>()
            .map_err(|_| Error::Invalid("Community friends".into()))?;
        Ok(response
            .data
            .friends
            .into_iter()
            .map(|edge| edge.user)
            .collect())
    }

    fn plex_friends(&self) -> Result<Vec<Friend>> {
        let body = self
            .client
            .request(
                "GET",
                self.client.base("https://plex.tv"),
                "/api/users",
                Some(&self.account_token),
                None,
            )?
            .with_config()
            .limit(4 * 1024 * 1024)
            .read_to_string()
            .map_err(|_| Error::Invalid("friends list".into()))?;
        friends_xml(&body)
    }

    pub(crate) fn subtitle_text(&self, key: &str) -> Result<String> {
        self.media_url(key)?;
        self.pms_request("GET", key)?
            .with_config()
            .limit(8 * 1024 * 1024)
            .read_to_string()
            .map_err(|_| Error::SubtitleRead)
    }
    /// The file of a part, or what is left of `from.1` from `from.0` on.
    pub(crate) fn download_file(
        &self,
        key: &str,
        from: Option<(u64, &crate::downloads::Version)>,
    ) -> Result<Response<ureq::Body>> {
        let url = self.media_url(key)?;
        if !url.path().starts_with("/library/parts/")
            || url.path().ends_with(".m3u8")
            || url.query().is_some()
            || url.fragment().is_some()
        {
            return Err(crate::downloads::DownloadError::Source.into());
        }
        let failed = || Error::Transport("media download".into());
        let request = Request::builder()
            .uri(url.as_str())
            .header("X-Plex-Token", &self.server_token)
            .header("X-Plex-Client-Identifier", self.device())
            .header("Accept-Encoding", "identity");
        let request = match from {
            Some((at, _)) => request.header("Range", format!("bytes={at}-")),
            None => request,
        };
        let request = request.body(()).map_err(|_| failed())?;
        let response = self.pulse.follow(|| {
            let response = request
                .with_agent(&self.client.agent)
                .configure()
                .timeout_global(Some(Duration::from_secs(24 * 60 * 60)))
                .timeout_recv_response(Some(Duration::from_secs(30)))
                .run()
                .map_err(|_| failed())?;
            let status = response.status().as_u16();
            if status != if from.is_some() { 206 } else { 200 } {
                return Err(Error::Status("media download".into(), status));
            }
            Ok(response)
        })?;
        if let Some((at, version)) = from
            && !version.goes_on(at, response.headers())
        {
            // The file is another one by now, or this is another piece of it.
            return Err(Error::Invalid("media download".into()));
        }
        if response
            .headers()
            .get("content-type")
            .and_then(|v| v.to_str().ok())
            .is_some_and(|v| {
                !(v.starts_with("video/") || v.starts_with("application/octet-stream"))
            })
        {
            return Err(crate::downloads::DownloadError::Source.into());
        }
        Ok(response)
    }

    /// Index in `servers` of the server with this machine identifier.
    pub(crate) fn server_index(&self, machine: &str) -> Option<usize> {
        self.servers
            .iter()
            .position(|s| s.endpoint.machine_identifier == machine)
    }

    pub fn switched(&self, index: usize) -> Result<Self> {
        let choice = self.servers.get(index).ok_or(Error::Discovery)?;
        let is_same = choice.endpoint.machine_identifier == self.endpoint.machine_identifier;
        let mut session = Self {
            endpoint: choice.endpoint.clone(),
            server_token: choice.token.clone(),
            ..self.clone()
        };
        if !is_same {
            session.pulse = Arc::default();
            session.places = session.open_places();
            session.kept = session.cache_folder();
        }
        Ok(session)
    }
    pub(crate) fn select_streams(
        &self,
        part: u64,
        audio_stream_id: Option<u64>,
        subtitle_stream_id: Option<u64>,
    ) -> Result<()> {
        let mut query = url::form_urlencoded::Serializer::new(String::new());
        if let Some(id) = audio_stream_id {
            query.append_pair("audioStreamID", &id.to_string());
        }
        if let Some(id) = subtitle_stream_id {
            query.append_pair("subtitleStreamID", &id.to_string());
        }
        // A title split over several files has one part for each.
        query.append_pair("allParts", "1");
        let path = format!("/library/parts/{part}?{}", query.finish());
        self.pms_request("PUT", &path)?;
        Ok(())
    }
    pub(crate) fn stop_transcode(&self, session: Uuid) -> Result<()> {
        let path = format!("/video/:/transcode/universal/stop?session={session}");
        match self.pms_request("GET", &path) {
            // PMS already ended it, as it does with one left paused.
            Ok(_) | Err(Error::Status(_, 404)) => Ok(()),
            Err(error) => Err(error),
        }
    }
    fn report(&self, operation: &str, params: &[(&str, &str)]) -> Result<()> {
        let query = url::form_urlencoded::Serializer::new(String::new())
            .extend_pairs(params)
            .finish();
        self.pms_request("GET", &format!("/:/{operation}?{query}"))?;
        Ok(())
    }
    pub fn timeline(
        &self,
        rating_key: &str,
        state: &str,
        time_ms: u64,
        duration_ms: u64,
    ) -> Result<()> {
        if !matches!(state, "playing" | "paused" | "stopped" | "buffering") {
            return Err(Error::Invalid("timeline state".into()));
        }
        self.report(
            "timeline",
            &[
                ("ratingKey", rating_key),
                ("key", &format!("/library/metadata/{rating_key}")),
                ("state", state),
                ("time", &time_ms.to_string()),
                ("duration", &duration_ms.to_string()),
            ],
        )
    }
    pub fn scrobble(&self, key: &str) -> Result<()> {
        self.watched("scrobble", key)
    }
    pub fn unscrobble(&self, key: &str) -> Result<()> {
        self.watched("unscrobble", key)
    }
    fn watched(&self, op: &str, key: &str) -> Result<()> {
        self.report(
            op,
            &[("key", key), ("identifier", "com.plexapp.plugins.library")],
        )
    }

    pub(crate) fn pms_request(&self, method: &str, path: &str) -> Result<ureq::Body> {
        // Whoever asks would wait for nothing.
        if self.is_on_disk || self.pulse.is_gone() {
            let operation = path.split('?').next().unwrap_or(path);
            return Err(Error::Transport(operation.to_owned()));
        }
        let uri = &self.endpoint.connection.uri;
        let token = Some(&*self.server_token);
        self.pulse
            .follow(|| self.client.request(method, uri, path, token, None))
    }

    /// This server as one that does not answer. Whether the others do is not known.
    pub(crate) fn unreached(&self, why: Why) -> Unreached {
        let choice = |server: &VerifiedServerCandidate| Choice {
            machine_id: server.endpoint.machine_identifier.clone(),
            name: server.endpoint.server_name.clone(),
            reachable: false,
        };
        Unreached {
            why,
            server: Some((
                self.endpoint.machine_identifier.clone(),
                self.endpoint.server_name.clone(),
            )),
            servers: self.servers.iter().map(choice).collect(),
        }
    }

    /// What opens the account anew.
    pub(crate) fn sign_in(&self) -> (&Client, &str) {
        (&self.client, &self.account_token)
    }

    pub(crate) fn pulse(&self) -> &Pulse {
        &self.pulse
    }

    /// Asks the server whether it is there, apart from everything else that it is asked. It has
    /// `limit` to say who it is.
    pub(crate) fn answers(&self, limit: Duration) -> std::result::Result<(), Why> {
        let client = self.client.clone().with_identity_limit(limit);
        let uri = &self.endpoint.connection.uri;
        let why = |error| match error {
            Error::Status(_, 401) => Why::Refused,
            Error::Status(..) => Why::ServerError,
            _ => Why::Server,
        };
        let identity: Value = client.get(uri, "/identity", None).map_err(why)?;
        let machine = identity["MediaContainer"]["machineIdentifier"].as_str();
        if machine != Some(&self.endpoint.machine_identifier) {
            return Err(Why::Server);
        }
        // One that is starting can say who it is before it can do anything else.
        let token = Some(&*self.server_token);
        let libraries = client.request("GET", uri, "/library/sections", token, None);
        libraries.map(drop).map_err(why)
    }

    pub fn remove_from_continue_watching(&self, key: &str) -> Result<()> {
        let path = rating_action("removeFromContinueWatching", key)?;
        self.pms_request("PUT", &path)?;
        Ok(())
    }

    pub fn watchlist(&self) -> Result<Vec<crate::catalog::WatchlistItem>> {
        #[derive(Deserialize)]
        struct Response {
            #[serde(rename = "MediaContainer")]
            page: Page,
        }
        #[derive(Deserialize)]
        #[serde(rename_all = "camelCase")]
        struct Page {
            #[serde(default, deserialize_with = "lenient::number")]
            offset: Option<usize>,
            #[serde(default, deserialize_with = "lenient::number")]
            size: Option<usize>,
            #[serde(default, deserialize_with = "lenient::number")]
            total_size: Option<usize>,
            #[serde(default, rename = "Metadata", deserialize_with = "lenient::places")]
            items: Vec<Option<crate::catalog::WatchlistItem>>,
        }

        const PAGE_SIZE: usize = 50;
        const MAX_PAGES: usize = 10;
        let (mut items, mut start) = (Vec::new(), 0);
        for _ in 0..MAX_PAGES {
            let path = format!(
                "/library/sections/watchlist/all?X-Plex-Container-Start={start}&X-Plex-Container-Size={PAGE_SIZE}"
            );
            let name = format!("discover:{path}");
            let Response { page } = if self.is_on_disk {
                self.read_kept(&name)?
            } else {
                let discover = self.client.base("https://discover.provider.plex.tv");
                let token = Some(&*self.account_token);
                self.keep(
                    &name,
                    self.client.request("GET", discover, &path, token, None)?,
                )?
            };
            if page.offset.is_some_and(|offset| offset != start)
                || page.size.is_some_and(|size| size != page.items.len())
            {
                return Err(Error::Invalid(path));
            }
            if page.items.is_empty() {
                break;
            }
            let wanted = page.items.into_iter().take(PAGE_SIZE * MAX_PAGES - start);
            start += wanted.len();
            items.extend(wanted.flatten());
            if start == PAGE_SIZE * MAX_PAGES || page.total_size.is_none_or(|total| start >= total)
            {
                break;
            }
        }
        Ok(items)
    }

    pub fn set_watchlist(&self, key: &str, add: bool) -> Result<()> {
        let action = if add {
            "addToWatchlist"
        } else {
            "removeFromWatchlist"
        };
        self.client.request(
            "PUT",
            self.client.base("https://discover.provider.plex.tv"),
            &rating_action(action, key)?,
            Some(&self.account_token),
            None,
        )?;
        Ok(())
    }

    pub(crate) fn pms<T: DeserializeOwned>(&self, path: &str) -> Result<T> {
        if self.is_on_disk {
            return self.read_kept(path);
        }
        let body = self.pms_request("GET", path)?;
        if is_kept(path) {
            self.keep(path, body)
        } else {
            parse(path, body)
        }
    }
    /// Tunes a channel under the name `id`. Tuning it again on this device returns the same session.
    pub(crate) fn tune(&self, dvr: &str, channel: &str, id: Uuid) -> Result<Tuned> {
        let segment = |value: &str| {
            if matches!(value, "" | "." | "..") {
                return Err(Error::Media);
            }
            Ok(url::form_urlencoded::byte_serialize(value.as_bytes()).collect::<String>())
        };
        let path = format!(
            "/livetv/dvrs/{}/channels/{}/tune",
            segment(dvr)?,
            segment(channel)?
        );
        let ask = || {
            let path = format!("{path}?{SESSION_IDENTIFIER}={id}");
            self.pms_request("POST", &path)
        };
        // A disk waking up can outlast one request. Asking again takes no second tuner.
        let mut answer = ask().or_else(|error| match error {
            Error::Transport(_) | Error::Status(_, 500..) => ask(),
            error => Err(error),
        })?;
        let response: Value = answer
            .read_json()
            .map_err(|_| Error::Invalid(path.clone()))?;
        // The live session is inside the subscription Plex opened for it. A refusal is also a 200,
        // with only a message.
        let program =
            response.pointer("/MediaContainer/MediaSubscription/0/MediaGrabOperation/0/Metadata");
        let field = |name: &str| program.and_then(|p| p.get(name)).and_then(Value::as_str);
        let key = field("key").ok_or_else(|| {
            let why = response
                .pointer("/MediaContainer/message")
                .and_then(Value::as_str);
            Error::Tune(why.unwrap_or("nothing about why.").to_owned())
        })?;
        // Only the transcoder streams a live session. The part's own playlist is a 404.
        let mut url = self.hls_path(
            key,
            crate::quality::Quality::Original,
            Uuid::new_v4(),
            crate::quality::Subtitles::Off,
        )?;
        // PMS serves no media to a name the channel was not tuned with.
        url.query_pairs_mut()
            .append_pair(SESSION_IDENTIFIER, &id.to_string());
        let tuned = Tuned {
            url,
            key: key.to_owned(),
            rating_key: field("ratingKey").unwrap_or(channel).to_owned(),
            id,
        };
        if let Err(error) = self.prime_transcode(&tuned.url) {
            self.release(&tuned)?;
            return Err(error);
        }
        Ok(tuned)
    }

    /// Tells Plex how a tuned channel is doing.
    pub(crate) fn live_timeline(
        &self,
        tuned: &Tuned,
        state: &str,
        time_ms: u64,
        duration_ms: u64,
    ) -> Result<()> {
        self.report(
            "timeline",
            &[
                ("ratingKey", &tuned.rating_key),
                ("key", &tuned.key),
                ("state", state),
                ("time", &time_ms.to_string()),
                // Plex takes no report without a duration.
                ("duration", &duration_ms.max(1).to_string()),
                (SESSION_IDENTIFIER, &tuned.id.to_string()),
            ],
        )
    }

    /// Hands the tuner of `tuned` back, which Plex otherwise holds for minutes.
    pub(crate) fn release(&self, tuned: &Tuned) -> Result<()> {
        self.live_timeline(tuned, "stopped", 0, 1)
    }

    pub(crate) fn emulator_origin(&self) -> Option<&str> {
        self.client.emulator.as_deref()
    }
    pub fn device(&self) -> &str {
        &self.client.device
    }
    /// The same session, with its rooms on another emulator.
    #[cfg(test)]
    pub(crate) fn with_rooms_at(&self, origin: &str) -> Self {
        let mut session = self.clone();
        session.client.emulator = Some(origin.into());
        session
    }
    pub(crate) fn socket(&self, room: &Room) -> Result<(String, Option<&str>)> {
        if let Some(base) = &self.client.emulator {
            return Ok((
                format!("{}/ws", base.replacen("http", "ws", 1)),
                Some(&self.account_token),
            ));
        }
        let host = room.syncplay_host.as_deref().unwrap_or("syncplay.plex.tv");
        if !syncplay_host_allowed(host) {
            return Err(Error::Socket);
        }
        Ok((
            format!("wss://{host}:{}/ws", room.syncplay_port.unwrap_or(443)),
            None,
        ))
    }
    fn media_url(&self, key: &str) -> Result<Url> {
        if self.is_on_disk {
            return Err(Error::Transport("media".into()));
        }
        let base = Url::parse(&self.endpoint.connection.uri).map_err(|_| Error::Media)?;
        let url = base.join(key).map_err(|_| Error::Media)?;
        if !key.starts_with('/')
            || key.starts_with("//")
            || url.origin() != base.origin()
            || key.contains('\\')
        {
            return Err(Error::Media);
        }
        Ok(url)
    }

    /// A picture that was kept, or else what `fetch` brings, which is kept for the next time. A server
    /// gives a picture that changes another address.
    fn picture(&self, name: &str, fetch: impl FnOnce() -> Result<Vec<u8>>) -> Result<Vec<u8>> {
        let is_picture = |bytes: &[u8]| image::guess_format(bytes).is_ok();
        let kept = self.kept.as_deref();
        if let Some(bytes) = kept.and_then(|kept| kept.read(name)) {
            if is_picture(&bytes) {
                return Ok(bytes);
            }
            kept.into_iter().for_each(|kept| kept.drop(name));
        }
        let bytes = fetch()?;
        if let Some(kept) = kept
            && is_picture(&bytes)
        {
            kept.write(name, &bytes);
        }
        Ok(bytes)
    }

    /// A picture of at least this size. With `see_through` it keeps its transparent parts, which the
    /// server fills otherwise.
    pub fn fetch_image(
        &self,
        path: &str,
        width: u32,
        height: u32,
        see_through: bool,
    ) -> Result<Vec<u8>> {
        let format = if see_through { "&format=png" } else { "" };
        self.picture(&format!("picture:{width}x{height}{format}:{path}"), || {
            self.request_image(path, width, height, format)
        })
    }

    fn request_image(&self, path: &str, width: u32, height: u32, format: &str) -> Result<Vec<u8>> {
        let source = self.media_url(path)?;
        if source
            .query_pairs()
            .any(|(key, _)| key.eq_ignore_ascii_case("X-Plex-Token"))
        {
            return Err(Error::Media);
        }
        let encoded = url::form_urlencoded::byte_serialize(path.as_bytes()).collect::<String>();
        let transcode = format!(
            "/photo/:/transcode?width={width}&height={height}&minSize=1&upscale=1{format}&url={encoded}"
        );
        self.pms_request("GET", &transcode)?
            .with_config()
            .limit(8 * 1024 * 1024)
            .read_to_vec()
            .map_err(|_| Error::Invalid("artwork".into()))
    }

    /// A Watchlist poster or a person's avatar. Both link to public image hosts, so the request
    /// carries no Plex token or client identifier.
    pub(crate) fn fetch_public_image(&self, thumb: &str) -> Result<Vec<u8>> {
        self.picture(&face_name(thumb), || self.client.public_image(thumb))
    }

    /// Whether [`Self::fetch_public_image`] has this one on disk.
    pub(crate) fn has_face(&self, thumb: &str) -> bool {
        let kept = self.kept.as_ref();
        kept.is_some_and(|kept| kept.has(&face_name(thumb)))
    }

    /// An item's raw Plex XML, saved to a private file that goes away with the handle. A link to
    /// the server would leave its token in the browser's history.
    pub(crate) fn xml(&self, key: &str) -> Result<tempfile::NamedTempFile> {
        let mut url = self.media_url(&crate::catalog::metadata_path(key)?)?;
        url.query_pairs_mut()
            .extend_pairs([("includeChapters", "1"), ("includeMarkers", "1")]);
        let failed = || Error::Transport("Plex XML".into());
        let response = self
            .client
            .agent
            .get(url.as_str())
            .header("Accept", "application/xml")
            .header("X-Plex-Token", &self.server_token)
            .call()
            .map_err(|_| failed())?;
        if !response.status().is_success() {
            return Err(failed());
        }
        let body = response
            .into_body()
            .with_config()
            .limit(8 * 1024 * 1024)
            .read_to_vec()
            .map_err(|_| failed())?;
        let mut file = tempfile::Builder::new()
            .prefix("multiplex-")
            .suffix(".xml")
            .tempfile()
            .map_err(|_| failed())?;
        std::io::Write::write_all(&mut file, &body).map_err(|_| failed())?;
        Ok(file)
    }

    pub(crate) fn stream(&self, key: &str) -> Result<Url> {
        let mut url = self.media_url(key)?;
        let params: Vec<_> = url
            .query_pairs()
            .filter(|(name, _)| {
                !name.eq_ignore_ascii_case("X-Plex-Token")
                    && !name.eq_ignore_ascii_case("waitForSegments")
            })
            .map(|(k, v)| (k.into_owned(), v.into_owned()))
            .collect();
        url.set_query(None);
        url.query_pairs_mut().extend_pairs(params);
        if url.path().ends_with(".m3u8") {
            url.query_pairs_mut()
                .append_pair("waitForSegments", "1")
                .append_pair("X-Plex-Client-Identifier", self.device());
        }
        url.query_pairs_mut()
            .append_pair("X-Plex-Token", &self.server_token);
        Ok(url)
    }

    fn room_request(&self, method: &str, path: &str, body: Option<Value>) -> Result<ureq::Body> {
        self.client.request(
            method,
            self.client.base("https://together.plex.tv"),
            path,
            Some(&self.account_token),
            body,
        )
    }
    pub fn rooms(&self) -> Result<Vec<Room>> {
        #[derive(Deserialize)]
        struct Rooms {
            #[serde(deserialize_with = "lenient::rows")]
            rooms: Vec<Room>,
        }
        let mut rooms = self
            .room_request("GET", "/rooms", None)?
            .read_json::<Rooms>()
            .map_err(|_| Error::Invalid("room list".into()))?
            .rooms;
        rooms.retain(|room| !room.is_abandoned(self.user.id));
        self.keep_value(ROOMS, &rooms);
        Ok(rooms)
    }
    pub fn create(&self, title: &str, key: &str, users: &[u64]) -> Result<Room> {
        let body = json!({"title":title,"sourceUri":self.source(key),"users":users});
        self.room_request("POST", "/rooms", Some(body))?
            .read_json()
            .map_err(|_| Error::Invalid("room".into()))
    }
    pub(crate) fn source(&self, key: &str) -> String {
        format!(
            "server://{}/{LIBRARY_PROVIDER}/library/metadata/{key}",
            self.endpoint.machine_identifier
        )
    }
    pub fn room(&self, id: &str) -> Result<Room> {
        self.room_request("GET", &room_path(id)?, None)?
            .read_json()
            .map_err(|_| Error::Invalid("room".into()))
    }
    pub fn join(&self, id: &str) -> Result<Room> {
        // Live Plex joins an invited seat with Hello. The emulator registers membership first.
        let room = if self.client.is_emulator() {
            self.room_request("POST", &format!("{}/join", room_path(id)?), None)
                .and_then(|mut body| body.read_json().map_err(|_| Error::Invalid("room".into())))
        } else {
            self.room(id)
        };
        room.map_err(|error| match error {
            Error::Status(_, 403 | 404) => Error::RoomGone,
            error => error,
        })
    }
    pub fn invite_users(&self, room_id: &str, users: &[u64]) -> Result<()> {
        self.room_request(
            "POST",
            &format!("{}/invite", room_path(room_id)?),
            Some(json!({"users": users})),
        )?;
        Ok(())
    }
    /// Takes this account out of a room for good, whoever made it. The others keep the room, which
    /// ends with the last of them. Whoever is out already is told 403 or 404.
    pub fn leave(&self, id: &str) -> Result<()> {
        match self.room_request("DELETE", &room_path(id)?, None) {
            Ok(_) | Err(Error::Status(_, 403 | 404)) => Ok(()),
            Err(error) => Err(error),
        }
    }
}
/// The link Copy Room Link gives out, which [`room_url_id`] reads back.
pub fn room_link(id: &str) -> String {
    format!("https://multiplex.gg/room/{id}")
}

/// A title's page in Plex Web, which every Plex account with access to the server can open.
pub fn share_link(machine: &str, key: &str) -> String {
    let path = format!("/library/metadata/{key}");
    let query = url::form_urlencoded::Serializer::new(String::new())
        .append_pair("key", &path)
        .finish();
    format!("https://app.plex.tv/desktop/#!/server/{machine}/details?{query}")
}

pub fn room_url_id(url: &str) -> Result<String> {
    let parsed = Url::parse(url).map_err(|_| Error::RoomId)?;
    if parsed.query().is_some()
        || parsed.fragment().is_some()
        || !parsed.username().is_empty()
        || parsed.password().is_some()
        || parsed.port().is_some()
        || url.contains(['\\', '%'])
    {
        return Err(Error::RoomId);
    }
    let path = parsed.path();
    let id = match (parsed.scheme(), parsed.host_str()) {
        ("multiplex", Some("room")) => path.strip_prefix('/'),
        ("https", Some("multiplex.gg")) => path
            .strip_prefix("/room/")
            .or_else(|| path.strip_prefix("/r/")),
        _ => None,
    }
    .ok_or(Error::RoomId)?;
    if !url.ends_with(parsed.path()) || url.contains("/../") || url.contains("/./") {
        return Err(Error::RoomId);
    }
    room_path(id)?;
    Ok(id.to_owned())
}

fn room_path(id: &str) -> Result<String> {
    if id.is_empty()
        || !id
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"-_".contains(&c))
    {
        return Err(Error::RoomId);
    }
    Ok(format!("/rooms/{id}"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_picture_that_plex_keeps_elsewhere_is_found_there()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        use std::io::{BufRead, BufReader, Write};
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        std::thread::spawn(move || {
            for mut socket in listener.incoming().flatten() {
                let mut asked = String::new();
                let mut lines = BufReader::new(&socket);
                let _ = lines.read_line(&mut asked);
                let mut rest = String::from("-");
                while !rest.trim().is_empty() {
                    rest.clear();
                    let _ = lines.read_line(&mut rest);
                }
                let answer = if asked.starts_with("GET /users/robin/avatar ") {
                    "HTTP/1.1 302 Found\r\nLocation: /pictures/1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                } else {
                    "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nConnection: close\r\n\r\nface"
                };
                let _ = socket.write_all(answer.as_bytes());
            }
        });
        let picture = Client::new(Some(&origin))?.public_image("/users/robin/avatar")?;
        assert_eq!(picture, b"face");
        Ok(())
    }

    #[test]
    fn library_pins_use_plex_web_source_types_and_keys() {
        for (section, expected) in [
            ("movie", "movies"),
            ("show", "tv"),
            ("artist", "music"),
            ("photo", "photo"),
            ("livetv", "livetv"),
        ] {
            let kind = PinnedSource::library_type(section);
            assert_eq!(kind, expected);
            assert_eq!(
                PinnedSource::library_key(kind, "pms", "4"),
                format!("source--{expected}--pms--com.plexapp.plugins.library--4")
            );
        }
    }

    #[test]
    fn experience_preserves_opaque_sources_and_initializes_only_missing_settings() -> Result<()> {
        let user = |value: Value| json!({"settings":[{"id":"experience","type":"json","value":value.to_string()}]});
        let first = experience(&json!({"settings":[]}))?;
        assert_eq!(
            first["sidebarSettings"],
            json!({"hasCompletedSetup":true,"pinnedSources":[]})
        );
        let data = json!({"sidebarSettings":{"hasCompletedSetup":false,"pinnedSources":[
            {"machineIdentifier":"pms","providerIdentifier":LIBRARY_PROVIDER,"directoryID":"4","sourceType":"show","title":"Anime","extra":[1]},
            {"sourceType":"discovery","unknown":true},
            {"machineIdentifier":"pms","providerIdentifier":LIBRARY_PROVIDER,"directoryID":"2","sourceType":"show","title":"TV Shows"}
        ]}});
        let parsed = experience(&user(data.clone()))?;
        let sources = pinned_sources(&parsed);
        assert_eq!(
            sources.iter().map(|s| s.title.as_str()).collect::<Vec<_>>(),
            ["Anime", "TV Shows"]
        );
        assert_eq!(sources[0].extra["extra"], json!([1]));
        let repinned = sources[0].sidebar_value();
        assert_eq!(repinned["sourceType"], "tv");
        assert_eq!(
            repinned["key"],
            "source--tv--pms--com.plexapp.plugins.library--4"
        );
        assert_eq!(repinned["extra"], json!([1]));
        assert_eq!(Value::Object(parsed), data);
        for invalid in [
            json!({}),
            json!({"settings":[{"id":"experience","type":"json","value":"{"}]}),
            user(json!({"sidebarSettings":null})),
            user(json!({"sidebarSettings":{"pinnedSources":{}}})),
        ] {
            assert!(experience(&invalid).is_err());
        }
        Ok(())
    }

    #[test]
    fn invite_links_and_friends_are_validated() -> Result<()> {
        for url in [
            "multiplex://room/r_1",
            "https://MULTIPLEX.GG/r/r_1",
            &room_link("r_1"),
        ] {
            assert_eq!(room_url_id(url)?, "r_1");
        }
        for url in [
            "https://multiplex.gg.example/r/a",
            "multiplex://room/../a",
            "multiplex://room/a?x",
            "multiplex://room/",
        ] {
            assert!(room_url_id(url).is_err());
        }
        let friends = merge_friends(
            friends_xml(
                r#"<MediaContainer><User id="7" title="A &amp; B"/><User id="8" username="test"/></MediaContainer>"#,
            ),
            Ok(vec![]),
            &[],
        )?;
        assert_eq!(friends[0].name(), "A & B");
        assert_eq!(friends[1].name(), "test");
        // Somebody without a number hides nobody else, and what is no list of friends is an error.
        let odd = r#"<MediaContainer><User id="bad"/><User id="9" title="Lee"/></MediaContainer>"#;
        let friends: Vec<_> = friends_xml(odd)?.into_iter().map(|f| f.id).collect();
        assert_eq!(friends, [9]);
        assert!(friends_xml("<Error/>").is_err());
        Ok(())
    }
    #[test]
    fn invitees_exclude_guests_across_sources_and_survive_one_failure()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let xml = || {
            friends_xml(
                r#"<MediaContainer><User id="1" guest="1"/><User id="2" title="Lee"/><User id="3" uuid="guest"/></MediaContainer>"#,
            )
        };
        let community = || {
            serde_json::from_value::<Vec<Friend>>(json!([
                {"idRaw":1}, {"idRaw":"2"}, {"idRaw":"4","displayName":"Sam"}, {"idRaw":5}
            ]))
        };
        let home = serde_json::from_value::<Vec<HomeIdentity>>(json!([
            {"id":5,"guest":true,"uuid":"guest"}, {"id":2,"guest":false}
        ]))?;
        let ids = |users: Vec<User>| users.into_iter().map(|u| u.id).collect::<Vec<_>>();
        assert_eq!(ids(merge_friends(xml(), Ok(community()?), &home)?), [2, 4]);
        let failed = || Err(Error::Transport("unavailable".into()));
        assert_eq!(ids(merge_friends(xml(), failed(), &home)?), [2]);
        assert_eq!(
            ids(merge_friends(failed(), Ok(community()?), &home)?),
            [1, 2, 4]
        );
        assert!(merge_friends(failed(), failed(), &home).is_err());
        Ok(())
    }

    #[test]
    fn an_unanswered_address_only_holds_up_a_worse_class()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let address = |name: &str, protocol: &str, relay: bool| {
            serde_json::from_value::<ServerConnection>(json!({
                "uri":format!("{protocol}://{name}"), "protocol":protocol, "address":name,
                "port":1, "local":protocol == "http", "relay":relay
            }))
        };
        let ranked = [
            address("lan", "https", false)?,
            address("remote", "https", false)?,
            address("relay", "https", true)?,
            address("plain", "http", false)?,
        ];
        let (none, long) = (Duration::ZERO, Duration::from_secs(60));
        // The answers in order, with every other probe left hanging unless `ended`.
        let pick = |answers: &[(usize, bool)], grace: Duration, ended: bool| {
            let (tx, probes) = channel();
            for &(rank, verified) in answers {
                let _ = tx.send((rank, verified.then_some(rank)));
            }
            let hanging = (!ended).then_some(tx);
            let picked = best_address(&ranked, &probes, grace);
            drop(hanging);
            picked
        };
        // Nothing better is pending: no wait at all.
        assert_eq!(pick(&[(0, true)], long, false), Some(0));
        assert_eq!(pick(&[(0, false), (1, true)], long, false), Some(1));
        // A dead LAN address costs the grace, not its timeout. One that answers in time still wins.
        assert_eq!(pick(&[(1, true)], none, false), Some(1));
        assert_eq!(pick(&[(1, true), (0, true)], long, false), Some(0));
        // The relay and plain HTTP outlast any grace while something better may still answer.
        for (worse, better) in [(2, 1), (3, 1), (3, 2)] {
            let (tx, probes) = channel();
            tx.send((worse, Some(worse)))?;
            let late = std::thread::spawn(move || {
                std::thread::sleep(Duration::from_millis(50));
                (0..better).try_for_each(|rank| tx.send((rank, None)))?;
                tx.send((better, Some(better)))
            });
            assert_eq!(best_address(&ranked, &probes, none), Some(better));
            late.join().map_err(|_| "late probe")??;
        }
        // They still win when everything better failed, and nothing wins when all did.
        assert_eq!(
            pick(&[(2, true), (0, false), (1, false)], long, false),
            Some(2)
        );
        assert_eq!(
            pick(&[(0, false), (1, false), (2, false)], long, true),
            None
        );
        Ok(())
    }

    #[test]
    fn sign_in_waits_only_for_servers_that_could_open_first() {
        let first = |answers: &[(usize, bool)], last_used: Option<usize>| {
            let (tx, late) = channel();
            for &(index, verified) in answers {
                let _ = tx.send((index, verified.then_some(index)));
            }
            // The third server never answers.
            let servers = first_servers(&late, 3, last_used);
            drop(tx);
            (servers, late.try_iter().count())
        };
        // The preferred server is enough. The next one is still there to collect later.
        assert_eq!(first(&[(0, true), (1, true)], None), (vec![0], 1));
        // One that answers sooner does not take its place.
        assert_eq!(first(&[(1, true), (0, true)], None), (vec![0, 1], 0));
        assert_eq!(first(&[(0, false), (1, true)], None), (vec![1], 0));
        // The server used last is waited for, reachable or not.
        assert_eq!(first(&[(0, true), (1, true)], Some(1)), (vec![0, 1], 0));
        assert_eq!(first(&[(0, true), (1, false)], Some(1)), (vec![0], 0));
    }

    #[test]
    fn each_server_lists_its_libraries_with_its_own_token()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        use std::io::{BufRead, BufReader, Write};
        // One request, answered with a single library titled after the server.
        let serve = |title: &'static str| -> std::io::Result<_> {
            let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
            let uri = format!("http://{}", listener.local_addr()?);
            let peer = std::thread::spawn(move || -> std::io::Result<String> {
                let (mut stream, _) = listener.accept()?;
                let mut request = String::new();
                let mut reader = BufReader::new(&stream);
                while reader.read_line(&mut request)? > 0 && !request.ends_with("\r\n\r\n") {}
                let body = json!({"MediaContainer":{"Directory":[
                    {"key":"1","type":"show","title":title},
                    {"key":"1","type":"show","title":"Duplicate"},
                    {"key":"2","type":"unsupported"},
                    {"key":"3","type":"artist"}
                ]}})
                .to_string();
                write!(
                    stream,
                    "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                    body.len()
                )?;
                Ok(request.to_ascii_lowercase())
            });
            Ok((uri, peer))
        };
        let (haus, haus_peer) = serve("Haus shows")?;
        let (cabin, cabin_peer) = serve("Cabin shows")?;
        let candidate = |id: &str, uri: &str| -> serde_json::Result<VerifiedServerCandidate> {
            Ok(VerifiedServerCandidate {
                endpoint: VerifiedEndpoint {
                    machine_identifier: id.into(),
                    server_name: id.into(),
                    connection: serde_json::from_value(json!({
                        "uri":uri, "protocol":"http", "address":"127.0.0.1", "port":1,
                        "local":true, "relay":false
                    }))?,
                    latency_ms: 0,
                    verified_at_ms: 0,
                },
                owned: id == "haus",
                token: format!("{id}-token"),
            })
        };
        let servers = vec![candidate("haus", &haus)?, candidate("cabin", &cabin)?];
        let session = Session {
            client: Client::new(Some(&haus))?,
            user: serde_json::from_value(json!({"id":1}))?,
            pulse: Arc::default(),
            places: Arc::default(),
            endpoint: servers[0].endpoint.clone(),
            server_token: servers[0].token.clone(),
            account_token: "account".into(),
            servers,
            kept: None,
            is_on_disk: false,
        };
        let index = session.server_index("cabin").ok_or("cabin")?;
        let listed = session.switched(index)?.libraries()?;
        let sources: Vec<_> = listed
            .iter()
            .map(|l| (&*l.source.directory_id, &*l.source.title, l.kind))
            .collect();
        assert_eq!(
            sources,
            [
                ("1", "Cabin shows", MediaKind::Tv),
                ("3", "Music", MediaKind::Music)
            ]
        );
        assert_eq!(listed[0].source.machine_identifier, "cabin");
        assert!(!listed[0].source.is_full_owned_server);
        assert_eq!(listed[0].source.media_kind(), Some(MediaKind::Tv));
        assert_eq!(session.libraries()?[0].source.title, "Haus shows");

        for (peer, own) in [(haus_peer, "haus-token"), (cabin_peer, "cabin-token")] {
            let request = peer.join().map_err(|_| "peer")??;
            assert!(request.starts_with("get /library/sections "));
            assert!(request.contains(&format!("x-plex-token: {own}\r\n")));
        }
        Ok(())
    }

    #[test]
    fn syncplay_only_accepts_plex_hosts() {
        assert!(syncplay_host_allowed("pop-atl00.syncplay.plex.services"));
        assert!(syncplay_host_allowed("syncplay.plex.tv"));
        for host in [
            "evil.plex.services",
            "syncplay.plex.services.evil.example",
            "evil.example/path.syncplay.plex.services",
            "evil.example#.plex.tv",
        ] {
            assert!(!syncplay_host_allowed(host));
        }
    }

    #[test]
    fn room_sources_match_only_library_items_on_the_verified_server() -> Result<()> {
        for uri in [
            "server://pms/com.plexapp.plugins.library/library/metadata/101",
            "server://pms/library/metadata/101",
        ] {
            assert_eq!(room_rating_key(uri, "pms")?, "101");
        }
        for uri in [
            "server://other/library/metadata/101",
            "server://pms/other/library/metadata/101",
            "server://pms/library/metadata/",
            "server://pms/library/metadata/101/children",
        ] {
            assert!(matches!(room_rating_key(uri, "pms"), Err(Error::Media)));
        }
        Ok(())
    }

    #[test]
    fn the_sign_in_page_names_this_device_and_the_way_back() -> Result<()> {
        let mut client = Client::new(None)?;
        client.device = "this device".into();
        let pin = Pin {
            id: 1,
            code: "a+b/c".to_owned(),
            auth_token: None,
            expires_in: None,
        };
        let plain = "https://app.plex.tv/auth#?clientID=this+device&code=a%2Bb%2Fc\
                     &context%5Bdevice%5D%5Bproduct%5D=Multiplex";
        assert_eq!(client.sign_in_page(&pin, None), plain);
        assert_eq!(
            client.sign_in_page(&pin, Some("http://127.0.0.1:4000/signed-in")),
            format!("{plain}&forwardUrl=http%3A%2F%2F127.0.0.1%3A4000%2Fsigned-in")
        );
        Ok(())
    }

    #[test]
    fn plaintext_is_scoped_to_explicit_loopback_emulators() -> Result<()> {
        for invalid in [
            "http://plex.tv",
            "http://127.0.0.1@plex.tv",
            "http://localhost/path",
            "file:///tmp/data",
        ] {
            assert!(matches!(Client::new(Some(invalid)), Err(Error::Origin)));
        }
        let live = Client::new(None)?;
        assert!(!live.is_emulator());
        let pin = Pin {
            id: 1,
            code: "TEST".to_owned(),
            auth_token: None,
            expires_in: None,
        };
        assert!(matches!(live.approve_local(&pin), Err(Error::Origin)));
        assert!(matches!(room_path("../pins"), Err(Error::RoomId)));
        Ok(())
    }
}
