//! SyncPlay 1.6.4. Wire positions are fractional seconds. Local state uses
//! milliseconds. Only explicit user actions raise a claim.
use mpx_core_rs::{
    Authority, LobbyMachine, RoomListing, SeatName, Standstill, SyncplayAction, SyncplayEvent,
    SyncplayMachine, SyncplayOutcome,
    succession::{Seat, Seated},
};
use mpx_protocol::{DriftConfig, LobbyStartPolicy, Participant};
use serde::Deserialize;
use serde_json::{Value, json};
use std::{
    collections::{BTreeMap, HashMap},
    io::ErrorKind,
    net::TcpStream,
    time::{Duration, Instant},
};
use tungstenite::{
    Message, WebSocket, client::IntoClientRequest, client_tls_with_config,
    protocol::WebSocketConfig, stream::MaybeTlsStream,
};
use url::Url;

use crate::{
    net::{Error, Result, Room, Session, User, now_ms},
    state::{Connection, RoomPhase, WatchTogetherState},
};

#[derive(Deserialize)]
enum Frame {
    Hello {
        username: Option<String>,
    },
    State {
        #[serde(rename = "commandId")]
        command: Option<u64>,
        playstate: Playstate,
        #[serde(rename = "ignoringOnTheFly")]
        counters: Option<Counters>,
        ping: Option<Value>,
    },
    Set {
        user: Option<HashMap<String, Presence>>,
        ready: Option<Ready>,
    },
    List(HashMap<String, HashMap<String, Ready>>),
    Ping(Value),
    Pong(Value),
    Error(serde::de::IgnoredAny),
}
#[derive(Default, Deserialize)]
struct Counters {
    client: Option<u64>,
    server: Option<u64>,
}
#[derive(Deserialize)]
struct Playstate {
    paused: bool,
    position: f64,
    #[serde(rename = "setBy")]
    author: Option<String>,
}
#[derive(Deserialize)]
struct Presence {
    event: Option<PresenceEvent>,
}
#[derive(Deserialize)]
struct PresenceEvent {
    left: Option<bool>,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Ready {
    username: Option<String>,
    is_ready: Option<bool>,
}

fn bare(name: &str) -> &str {
    SeatName::bare(name)
}
fn identity(name: &str) -> Option<(u64, String)> {
    SeatName::read(name).map(|seat| (seat.account, seat.device))
}
/// Whether two plain names are one person's. Older apps join with the username, "viewer36", of
/// someone the room lists as "Viewer 36".
fn is_same_person(a: &str, b: &str) -> bool {
    let key = |name| {
        let letters = bare(name).chars().filter(|c| !c.is_whitespace());
        letters.flat_map(char::to_lowercase).collect::<String>()
    };
    key(a) == key(b)
}

// Frames of the real server carry no command, only counters. A client counter acknowledges our own
// claim, also when the server sends that change to everybody with its own counter. Any other server
// counter means a peer changed playback, and anything else is a tick.
fn resolve_revision(
    machine: &SyncplayMachine,
    command: Option<u64>,
    sender: Option<String>,
    counters: &Counters,
) -> Option<(u64, String)> {
    if let Some(id) = command {
        return Some((id, sender.unwrap_or_else(|| "server".into())));
    }
    let current = machine.snapshot().command_id;
    let ack = counters.client.unwrap_or_default();
    let local = machine.local_device_id();
    let ours = ack > 0 && sender.as_deref() == Some(local);
    if counters.server.unwrap_or_default() > 0 && !ours {
        return Some((
            current.saturating_add(1),
            sender.unwrap_or_else(|| "server".into()),
        ));
    }
    if ack > 0 && ack != current {
        return None;
    }
    if machine.authority() == Authority::Claimed {
        if ack > 0 && sender.is_none() {
            return Some((current, local.to_owned()));
        }
        // An ordinary tick in flight before our seek cannot settle the claim, not even one that
        // names us for an earlier change.
        if ack == 0 {
            return None;
        }
    }
    Some((current, sender.unwrap_or_else(|| "server".into())))
}

enum Liveness {
    Waiting,
    Probe,
    Expired,
}

struct LivenessWatchdog {
    idle_ping: Duration,
    pong_timeout: Duration,
    last_rx: Instant,
    probe_sent: Option<Instant>,
}

impl LivenessWatchdog {
    fn new(idle_ping_ms: u64, pong_timeout_ms: u64) -> Self {
        Self {
            idle_ping: Duration::from_millis(idle_ping_ms),
            pong_timeout: Duration::from_millis(pong_timeout_ms),
            last_rx: Instant::now(),
            probe_sent: None,
        }
    }

    fn received(&mut self) {
        self.last_rx = Instant::now();
        self.probe_sent = None;
    }

    // Only probe after an empty read. A busy worker may already have a reply queued.
    fn on_idle(&mut self) -> Liveness {
        let now = Instant::now();
        if let Some(sent) = self.probe_sent {
            if now.duration_since(sent) >= self.pong_timeout {
                return Liveness::Expired;
            }
        } else if now.duration_since(self.last_rx) >= self.idle_ping {
            self.probe_sent = Some(now);
            return Liveness::Probe;
        }
        Liveness::Waiting
    }
}

/// The socket endpoint, already validated by Session, selects the wire dialect.
pub struct Frames {
    emulator: bool,
}

impl Frames {
    pub fn for_host(host: &str) -> Self {
        Self {
            emulator: matches!(host, "localhost" | "127.0.0.1" | "[::1]"),
        }
    }

    pub fn hello(&self, room: &str, user: u64, device: &str) -> Value {
        let username = json!({"userID":user.to_string(),"deviceIdentifier":device,"deviceName":"Multiplex Desktop"}).to_string();
        json!({"Hello":{"version":"1.6.4","room":{"name":room},"username":username}})
    }

    pub fn ready(&self, value: bool) -> Value {
        json!({"Set":{"ready":{"isReady":value}}})
    }

    pub fn after_hello(&self, source: &str, now: u64) -> Vec<Value> {
        let mut frames = vec![json!({"List":{}})];
        if !source.is_empty() {
            let name = json!({"ads":{"playing":false},"uri":source}).to_string();
            frames.push(json!({"Set":{"file":{"name":name}}}));
        }
        if self.emulator {
            frames.push(json!({"Ping":now}));
        }
        frames
    }

    pub fn pong(&self, value: Value) -> Option<Value> {
        self.emulator.then(|| json!({"Pong":value}))
    }

    pub fn control(
        &self,
        command: u64,
        position_ms: u64,
        paused: bool,
        seek: bool,
        now: u64,
    ) -> Value {
        let mut frame = json!({"State":{
            "playstate":{"paused":paused,"position":position_ms as f64/1000.0,"doSeek":seek,"setBy":null},
            "ignoringOnTheFly":{"client":command,"server":0},"ping":{"clientLatencyCalculation":now as f64/1000.0}}});
        if self.emulator {
            frame["State"]["commandId"] = json!(command);
        }
        frame
    }

    /// A claim that is also the acknowledgement of a server change, see [`Self::acknowledge`].
    fn acknowledge_with(
        &self,
        claim: &SyncplayMachine,
        server: u64,
        ping: Value,
        now: u64,
    ) -> Value {
        let claim = claim.snapshot();
        let mut frame = self.control(claim.command_id, claim.position_ms, claim.paused, true, now);
        frame["State"]["ignoringOnTheFly"]["server"] = json!(server);
        if ping.is_object() {
            let stamp = frame["State"]["ping"].take();
            frame["State"]["ping"] = ping;
            frame["State"]["ping"]["clientLatencyCalculation"] =
                stamp["clientLatencyCalculation"].clone();
        }
        frame
    }

    pub fn acknowledge(
        &self,
        position: f64,
        paused: bool,
        server: u64,
        mut ping: Value,
        now: u64,
    ) -> Result<Value> {
        if !ping.is_object() {
            return Err(Error::Frame);
        }
        ping["clientLatencyCalculation"] = json!(now as f64 / 1000.0);
        Ok(
            json!({"State":{"playstate":{"position":position,"paused":paused,"doSeek":false},
            "ignoringOnTheFly":{"client":0,"server":server},"ping":ping}}),
        )
    }
}

/// Network delay to the SyncPlay server, measured from the pings both sides stamp. Milliseconds.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
struct Latency {
    /// The last round trip; the server needs it to judge its own delay.
    round_trip: f64,
    average: f64,
    /// How old a frame is by the time it arrives.
    forward: f64,
}

impl Latency {
    const AVERAGE_WEIGHT: f64 = 0.85;
    /// A longer round trip is a clock change or a stale stamp, not a network.
    const MAX_ROUND_TRIP: f64 = 60_000.0;

    /// SyncPlay's own estimate: half the average round trip, plus any extra the server does not see.
    fn measure(self, ping: &Value, now: u64) -> Self {
        let stamp = |key: &str| ping.get(key).and_then(Value::as_f64).filter(|s| *s >= 0.0);
        let (Some(sent), Some(server)) = (
            stamp("clientLatencyCalculation").filter(|s| *s > 0.0),
            stamp("serverRtt"),
        ) else {
            return self;
        };
        let round_trip = now as f64 - sent * 1000.0;
        if !(0.0..=Self::MAX_ROUND_TRIP).contains(&round_trip) {
            return self;
        }
        let average = if self.average == 0.0 {
            round_trip
        } else {
            self.average * Self::AVERAGE_WEIGHT + round_trip * (1.0 - Self::AVERAGE_WEIGHT)
        };
        Self {
            round_trip,
            average,
            forward: average / 2.0 + (round_trip - server * 1000.0).max(0.0),
        }
    }

    /// The server's ping to echo, with our round trip once there is one.
    fn answer(self, mut ping: Value) -> Value {
        if self.round_trip > 0.0 && ping.is_object() {
            ping["clientRtt"] = json!(self.round_trip / 1000.0);
        }
        ping
    }
}

pub struct Syncplay {
    ws: Option<WebSocket<MaybeTlsStream<TcpStream>>>,
    pub state: WatchTogetherState,
    frames: Frames,
    /// The room as Plex listed it.
    listing: RoomListing,
    watchdog: LivenessWatchdog,
    before_claim: Option<SyncplayMachine>,
    latency: Latency,
    pub last_pong: Option<u64>,
    last_ready: Option<bool>,
    /// Whether anybody in the room has a picture.
    standstill: Standstill,
}

impl WatchTogetherState {
    pub fn empty(device: &str, users: &[User]) -> Self {
        let host = users.first().map_or(0, |u| u.id);
        let now = now_ms();
        Self {
            phase: RoomPhase::Offline,
            room_id: String::new(),
            room_title: "Watch Together".into(),
            participants: users
                .iter()
                .map(|u| participant(u.id, u.name(), u.id == host))
                .collect(),
            syncplay: SyncplayMachine::new(device, 0, true, 0, now, DriftConfig::default()),
            lobby: LobbyMachine::new(
                LobbyStartPolicy::AllInvitedPresent,
                host,
                users.iter().map(|u| u.id),
            ),
            connections: BTreeMap::new(),
            local_user_id: 0,
            last_drift_ms: 0,
            clock_ms: now,
            arriving: false,
            stands: false,
        }
    }
    pub(crate) fn invited(&mut self, users: &[User]) {
        for user in users {
            if !self.participants.iter().any(|p| p.plex_user_id == user.id) {
                self.lobby.invite(user.id);
                self.participants
                    .push(participant(user.id, user.name(), false));
            }
        }
    }
    fn presence(&mut self, name: &str, present: bool, ready: Option<bool>) {
        let (id, device) = if let Some(pair) = identity(name) {
            pair
        } else if let Some(p) = self
            .participants
            .iter()
            .find(|p| p.display_name == name || p.device_id == name)
            .or_else(|| {
                self.participants.iter().find(|p| {
                    is_same_person(&p.display_name, name) || bare(&p.device_id) == bare(name)
                })
            })
        {
            (p.plex_user_id, name.to_owned())
        } else {
            // Non-Plex peers may use plain usernames. Keep them distinct from Plex IDs.
            (u64::MAX - self.participants.len() as u64, name.to_owned())
        };
        let index = self
            .participants
            .iter()
            .position(|p| p.plex_user_id == id)
            .unwrap_or_else(|| {
                self.participants.push(participant(
                    id,
                    // An account the room does not list, or a name made for apps to read.
                    if name.starts_with('{') {
                        "Viewer"
                    } else {
                        name
                    },
                    false,
                ));
                self.participants.len() - 1
            });
        if present {
            let connection = self
                .connections
                .entry(name.to_owned())
                .or_insert(Connection {
                    user_id: id,
                    is_ready: None,
                });
            connection.is_ready = ready.or(connection.is_ready);
        } else {
            self.connections.remove(name);
        }
        // Someone is here while any of their devices is, and ready once all of those are.
        let mut devices = self.connections.values().filter(|c| c.user_id == id);
        let here = devices.clone().next().is_some();
        let seat = &mut self.participants[index];
        seat.device_id = device;
        seat.is_present = here;
        seat.is_ready = here && devices.all(|c| c.is_ready == Some(true));
        self.lobby.set_presence(id, here, self.clock_ms);
    }
}
fn participant(id: u64, name: &str, is_host: bool) -> Participant {
    Participant {
        plex_user_id: id,
        display_name: name.into(),
        device_id: String::new(),
        is_host,
        is_present: false,
        is_ready: false,
        capabilities: Default::default(),
        reported_position_ms: 0,
        paused: true,
    }
}

impl Syncplay {
    pub fn connect(session: &Session, room: Room) -> Result<Self> {
        let (address, token) = session.socket(&room)?;
        let url = Url::parse(&address).map_err(|_| Error::Socket)?;
        let mut request = address.into_client_request().map_err(|_| Error::Socket)?;
        if let Some(token) = token {
            request
                .headers_mut()
                .insert("X-Plex-Token", token.parse().map_err(|_| Error::Socket)?);
        }
        let timeout = Duration::from_secs(5);
        let socket = url
            .socket_addrs(|| None)
            .map_err(|_| Error::Socket)?
            .into_iter()
            .find_map(|addr| TcpStream::connect_timeout(&addr, timeout).ok())
            .ok_or(Error::Socket)?;
        socket
            .set_read_timeout(Some(timeout))
            .map_err(|_| Error::Socket)?;
        socket
            .set_write_timeout(Some(timeout))
            .map_err(|_| Error::Socket)?;
        let tcp = socket.try_clone().map_err(|_| Error::Socket)?;
        let config = WebSocketConfig::default()
            .max_message_size(Some(65536))
            .max_frame_size(Some(65536));
        let (ws, _) = client_tls_with_config(request, socket, Some(config), None)
            .map_err(|_| Error::Socket)?;
        tcp.set_read_timeout(Some(Duration::from_millis(30)))
            .map_err(|_| Error::Socket)?;
        let device = session.device().to_owned();
        let listing = RoomListing::from(&room);
        let mut users = room.users.clone();
        // The first seat is the host's, and live Plex says whose that is.
        users.sort_by_key(|user| room.created_by.is_some_and(|host| user.id != host));
        let mut state = WatchTogetherState::empty(&device, &users);
        state.room_id = room.id;
        state.room_title = room.title;
        state.local_user_id = session.user.id;
        state.phase = RoomPhase::Connecting;
        let frames = Frames::for_host(url.host_str().ok_or(Error::Socket)?);
        let hello = frames.hello(&state.room_id, session.user.id, &device);
        let mut this = Self::joining(ws, state, frames, listing);
        this.send(hello)?;
        Ok(this)
    }

    fn joining(
        ws: WebSocket<MaybeTlsStream<TcpStream>>,
        state: WatchTogetherState,
        frames: Frames,
        listing: RoomListing,
    ) -> Self {
        Self {
            ws: Some(ws),
            state,
            frames,
            listing,
            watchdog: LivenessWatchdog::new(15_000, 5_000),
            before_claim: None,
            latency: Latency::default(),
            last_pong: None,
            last_ready: None,
            standstill: Standstill::default(),
        }
    }

    #[must_use]
    pub fn with_liveness(mut self, idle_ping_ms: u64, pong_timeout_ms: u64) -> Self {
        self.watchdog = LivenessWatchdog::new(idle_ping_ms, pong_timeout_ms);
        self
    }

    fn disconnect(&mut self) -> Error {
        // Drop the transport immediately, without waiting for a close handshake.
        self.ws = None;
        if let Some(seat) = self
            .state
            .participants
            .iter_mut()
            .find(|seat| seat.plex_user_id == self.state.local_user_id)
        {
            seat.is_ready = false;
        }
        if let Some(confirmed) = self.before_claim.take() {
            self.state.syncplay = confirmed;
        }
        Error::Socket
    }

    fn send_message(&mut self, message: Message) -> Result<()> {
        self.ws
            .as_mut()
            .ok_or(Error::Socket)?
            .send(message)
            .map_err(|_| self.disconnect())
    }

    fn send(&mut self, frame: Value) -> Result<()> {
        self.send_message(Message::text(frame.to_string()))
    }
    /// Everybody connected, and this connection's own name.
    pub(crate) fn seats(&self) -> (Vec<Seat>, &str) {
        let seat = |(name, connection): (&String, &Connection)| Seat {
            name: name.clone(),
            is_ready: connection.is_ready == Some(true),
        };
        let seats = self.state.connections.iter().map(seat).collect();
        (seats, self.state.syncplay.local_device_id())
    }
    /// What this seat goes on from, to the room of the next episode.
    pub(crate) fn seated(&self) -> Seated {
        let (seats, own) = self.seats();
        let mut room = self.listing.clone();
        // Friends may have been invited since this seat opened the room.
        let invited = self.state.participants.iter().map(|p| p.plex_user_id);
        room.users.extend(invited);
        Seated {
            room,
            names: seats.into_iter().map(|seat| seat.name).collect(),
            own: own.to_owned(),
            account: self.state.local_user_id,
        }
    }
    pub(crate) fn host(&self) -> Option<u64> {
        self.listing.host()
    }
    /// Whether the room has a timeline: it plays, or somebody has changed it.
    pub(crate) fn has_started(&self) -> bool {
        self.state.phase == RoomPhase::Started || self.state.syncplay.snapshot().command_id > 0
    }
    pub(crate) fn connected(&self) -> bool {
        self.ws.is_some() && matches!(self.state.phase, RoomPhase::Lobby | RoomPhase::Started)
    }
    /// Waits until this seat is in the room and has heard where that is, as Start does in a lobby.
    pub(crate) fn wait_for_seat(&mut self, patience: Duration) -> Result<()> {
        let asked = Instant::now();
        while !self.state.can_start() {
            if asked.elapsed() >= patience {
                return Err(self.disconnect());
            }
            self.next_frame(|| None)?;
        }
        Ok(())
    }
    // Keep the last successful report per socket, independent of delayed roster echoes.
    pub(crate) fn needs_ready(&self, value: bool) -> bool {
        self.connected() && self.last_ready != Some(value)
    }
    pub fn ready(&mut self, value: bool) -> Result<()> {
        self.send(self.frames.ready(value))?;
        self.last_ready = Some(value);
        Ok(())
    }
    pub fn control(&mut self, position_ms: u64, paused: Option<bool>) -> Result<SyncplayOutcome> {
        self.control_at(now_ms(), position_ms, paused)
    }

    fn control_at(
        &mut self,
        now_ms: u64,
        position_ms: u64,
        paused: Option<bool>,
    ) -> Result<SyncplayOutcome> {
        if self.ws.is_none() {
            return Err(Error::Socket);
        }
        self.before_claim
            .get_or_insert_with(|| self.state.syncplay.clone());
        let outcome = self.state.syncplay.apply(match paused {
            None => SyncplayEvent::LocalSeek {
                position_ms,
                now_ms,
            },
            Some(true) => SyncplayEvent::LocalPause {
                position_ms,
                now_ms,
            },
            Some(false) => SyncplayEvent::LocalPlay {
                position_ms,
                now_ms,
            },
        });
        self.send(self.frames.control(
            outcome.command_id,
            position_ms,
            outcome.paused,
            paused.is_none(),
            now_ms,
        ))?;
        if !outcome.paused {
            self.state.phase = RoomPhase::Started;
        }
        self.look(now_ms);
        Ok(outcome)
    }

    /// Notes whether anybody has a picture, after anything that was heard of the room.
    pub(crate) fn look(&mut self, now_ms: u64) {
        let seats = self.state.connections.values().map(|seat| seat.is_ready);
        self.standstill = self.standstill.next(seats, &self.state.syncplay, now_ms);
    }

    /// Where to take the room back to, because nobody saw what its clock passed since.
    pub(crate) fn goes_back_to(&self, now_ms: u64) -> Option<u64> {
        self.standstill.goes_back_to(now_ms)
    }

    /// Process at most one frame, with a short read deadline for interleaving user commands.
    pub fn poll(&mut self) -> Result<Option<SyncplayOutcome>> {
        self.poll_with_position(|| None)
    }

    /// Every frame that waits, and what they come to. Ticks pile up while a player opens, and only the
    /// newest says where the room is.
    pub fn poll_newest(
        &mut self,
        mut sample: impl FnMut() -> Option<u64>,
    ) -> Result<Option<SyncplayOutcome>> {
        let mut newest: Option<SyncplayOutcome> = None;
        let began = Instant::now();
        // A server that never falls silent must not keep the player waiting.
        while began.elapsed() < Duration::from_millis(100)
            && let Some(outcome) = self.next_frame(&mut sample)?
        {
            let Some(mut outcome) = outcome else { continue };
            // The player has not made this jump yet, whatever a later tick thinks of it.
            if let Some(earlier) = &newest
                && matches!(earlier.action, SyncplayAction::HardSeek { .. })
            {
                outcome.action = SyncplayAction::HardSeek {
                    target_position_ms: outcome.position_ms,
                    paused: outcome.paused,
                };
            }
            newest = Some(outcome);
        }
        Ok(newest)
    }

    /// Sample the player only when a room state needs drift correction.
    pub fn poll_with_position(
        &mut self,
        sample: impl FnOnce() -> Option<u64>,
    ) -> Result<Option<SyncplayOutcome>> {
        Ok(self.next_frame(sample)?.flatten())
    }

    /// One frame and what it asks for, or `None` when none came within the read deadline.
    fn next_frame(
        &mut self,
        sample: impl FnOnce() -> Option<u64>,
    ) -> Result<Option<Option<SyncplayOutcome>>> {
        self.state.clock_ms = now_ms();
        let ws = self.ws.as_mut().ok_or(Error::Socket)?;
        let message = match ws.read() {
            Ok(message) => message,
            Err(tungstenite::Error::Io(e))
                if matches!(e.kind(), ErrorKind::TimedOut | ErrorKind::WouldBlock) =>
            {
                match self.watchdog.on_idle() {
                    Liveness::Waiting => {}
                    Liveness::Probe => self.send_message(Message::Ping(Default::default()))?,
                    Liveness::Expired => return Err(self.disconnect()),
                }
                return Ok(None);
            }
            Err(_) => return Err(self.disconnect()),
        };
        self.watchdog.received();
        let msg = match message {
            Message::Text(text) => text,
            Message::Close(_) => return Err(self.disconnect()),
            Message::Ping(_) => {
                ws.flush().map_err(|_| self.disconnect())?;
                return Ok(Some(None));
            }
            _ => return Ok(Some(None)),
        };
        let received = self.receive(&msg, sample);
        self.look(self.state.clock_ms);
        received.map(Some)
    }

    /// Applies one frame that arrived at `state.clock_ms`, and answers it where SyncPlay expects that.
    fn receive(
        &mut self,
        msg: &str,
        sample: impl FnOnce() -> Option<u64>,
    ) -> Result<Option<SyncplayOutcome>> {
        let now = self.state.clock_ms;
        match serde_json::from_str(msg).map_err(|_| Error::Frame)? {
            Frame::Hello { username } => {
                if let Some(name) = username {
                    self.state.syncplay.joined_as(name);
                }
                for frame in self.frames.after_hello(&self.listing.source_uri, now) {
                    self.send(frame)?;
                }
                self.state.phase = match self.state.phase {
                    RoomPhase::Connecting => RoomPhase::Lobby,
                    RoomPhase::Reconnecting => RoomPhase::Started,
                    phase => phase,
                };
            }
            Frame::Ping(value) => {
                if let Some(frame) = self.frames.pong(value) {
                    self.send(frame)?;
                }
            }
            Frame::Pong(value) => self.last_pong = value.as_u64(),
            Frame::Error(_) => return Err(Error::Frame),
            Frame::List(mut list) => {
                if let Some(users) = list.remove(&self.state.room_id) {
                    for (name, seat) in users {
                        self.state.presence(&name, true, seat.is_ready);
                    }
                }
            }
            Frame::Set { user, ready } => {
                if let Some(users) = user {
                    for (name, seat) in users {
                        self.state.presence(
                            &name,
                            !seat.event.and_then(|ev| ev.left).unwrap_or(false),
                            None,
                        );
                    }
                }
                if let Some(Ready {
                    username: Some(name),
                    is_ready,
                }) = ready
                {
                    self.state.presence(&name, true, is_ready);
                }
            }
            Frame::State {
                command,
                playstate,
                counters,
                ping,
            } => {
                if !playstate.position.is_finite()
                    || playstate.position < 0.0
                    || playstate.position > u32::MAX as f64
                {
                    return Err(Error::Frame);
                }
                let ping = ping.unwrap_or_else(|| json!({}));
                self.latency = self.latency.measure(&ping, now);
                // The room played on while a playing frame was on its way.
                let age = if playstate.paused {
                    0.0
                } else {
                    self.latency.forward
                };
                let position_ms = (playstate.position * 1000.0 + age).round() as u64;
                let counters = counters.unwrap_or_default();
                let server = counters.server.unwrap_or_default();
                // Acknowledge ticks even if a newer local command is pending.
                let local_position_ms = sample();
                let machine = &mut self.state.syncplay;
                let ack = counters.client.unwrap_or_default();
                let ours =
                    ack > 0 && playstate.author.as_deref() == Some(machine.local_device_id());
                let newest = machine.snapshot().command_id;
                if machine.authority() == Authority::Claimed && server > 0 && ours && ack < newest {
                    // The server ignores us until it is acknowledged, so it has dropped every claim
                    // since the one that comes back here. The acknowledgement carries the newest.
                    machine.send_again(now);
                    let ping = self.latency.answer(ping);
                    let frame = self.frames.acknowledge_with(machine, server, ping, now);
                    self.send(frame)?;
                } else if command.is_none() || server > 0 {
                    // A peer's change moves this player too, so its old position means nothing yet.
                    let measured = local_position_ms.filter(|_| server == 0);
                    let reported = self.state.syncplay.reported_position_ms(
                        position_ms,
                        playstate.paused,
                        measured,
                    );
                    self.send(self.frames.acknowledge(
                        reported as f64 / 1000.0,
                        playstate.paused,
                        server,
                        self.latency.answer(ping),
                        now,
                    )?)?;
                }
                if server == 0 && ack != newest {
                    self.state.syncplay.give_up_unanswered_claim(now, command);
                }
                let Some((command_id, sender)) =
                    resolve_revision(&self.state.syncplay, command, playstate.author, &counters)
                else {
                    return Ok(None);
                };
                let projected = local_position_ms
                    .unwrap_or_else(|| self.state.syncplay.projected_position_ms(now));
                let outcome = self.state.syncplay.apply(SyncplayEvent::RemoteState {
                    now_ms: now,
                    command_id,
                    from_device_id: sender,
                    local_position_ms,
                    paused: playstate.paused,
                    position_ms,
                });
                // A self-echo confirms the claim even though it needs no correction.
                if self.state.syncplay.authority() == Authority::Confirmed {
                    self.before_claim = None;
                }
                if outcome.accepted {
                    if !outcome.paused {
                        self.state.phase = RoomPhase::Started;
                    }
                    self.state.last_drift_ms =
                        (position_ms as i64).saturating_sub(projected as i64);
                    return Ok(Some(outcome));
                }
            }
        }
        Ok(None)
    }
}
impl Drop for Syncplay {
    fn drop(&mut self) {
        if let Some(ws) = &mut self.ws {
            let _ = ws.close(None);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use tungstenite::protocol::Role;

    #[derive(Deserialize)]
    #[serde(rename_all = "camelCase")]
    struct RoomSpec {
        silent_link: SilentLink,
        unanswered_claim: UnansweredClaim,
        room_vectors: Vec<RoomVector>,
    }
    #[derive(Deserialize)]
    #[serde(rename_all = "camelCase")]
    struct UnansweredClaim {
        give_up_after_ms: u64,
    }
    #[derive(Deserialize)]
    #[serde(rename_all = "camelCase")]
    struct SilentLink {
        probe_after_ms: u64,
        give_up_after_ms: u64,
    }
    #[derive(Deserialize)]
    #[serde(rename_all = "camelCase")]
    struct RoomVector {
        id: String,
        joined_as: String,
        steps: Vec<RoomStep>,
    }
    #[derive(Deserialize)]
    #[serde(tag = "kind", rename_all = "snake_case")]
    enum RoomStep {
        #[serde(rename_all = "camelCase")]
        ServerState {
            now_ms: u64,
            player_ms: Option<u64>,
            frame: Value,
            /// None for a numbered frame, which needs no answer here.
            answer: Option<RoomAnswer>,
            room: RoomExpect,
        },
        #[serde(rename_all = "camelCase")]
        Rejoin {
            joined_as: String,
            now_ms: u64,
            player_ms: Option<u64>,
            frame: Value,
            answer: Option<RoomAnswer>,
            room: RoomExpect,
        },
        #[serde(rename_all = "camelCase")]
        LocalSeek {
            now_ms: u64,
            position_ms: u64,
            room: RoomExpect,
        },
        #[serde(rename_all = "camelCase")]
        LocalPause {
            now_ms: u64,
            position_ms: u64,
            room: RoomExpect,
        },
        #[serde(rename_all = "camelCase")]
        LocalPlay {
            now_ms: u64,
            position_ms: u64,
            room: RoomExpect,
        },
        SocketLost {
            room: RoomExpect,
        },
    }
    #[derive(Deserialize)]
    #[serde(rename_all = "camelCase")]
    struct RoomAnswer {
        server: u64,
        paused: bool,
        position_ms: f64,
        client_rtt_ms: Option<f64>,
        /// The claim the answer carries, if any.
        claim: Option<u64>,
    }
    #[derive(Deserialize)]
    #[serde(rename_all = "camelCase")]
    struct RoomExpect {
        command_id: u64,
        authority: Authority,
        paused: bool,
        position_ms: u64,
    }

    type Fallible<T = ()> = std::result::Result<T, Box<dyn std::error::Error>>;
    type Server = WebSocket<TcpStream>;

    fn sent(server: &mut Server) -> Fallible<Value> {
        Ok(serde_json::from_str(server.read()?.to_text()?)?)
    }

    /// A client that asked to be "alice" and was named `name`, and the server's end of its socket.
    fn joined(name: &str) -> Fallible<(Syncplay, Server)> {
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let client = TcpStream::connect(listener.local_addr()?)?;
        client.set_read_timeout(Some(Duration::from_millis(200)))?;
        let (server, _) = listener.accept()?;
        server.set_read_timeout(Some(Duration::from_secs(3)))?;
        let ws = WebSocket::from_raw_socket(MaybeTlsStream::Plain(client), Role::Client, None);
        let state = WatchTogetherState::empty("alice", &[]);
        let frames = Frames::for_host("syncplay.plex.tv");
        let listing = RoomListing {
            id: "room-1".into(),
            created_by: None,
            starts_at: None,
            source_uri: String::new(),
            users: vec![],
        };
        let mut client = Syncplay::joining(ws, state, frames, listing);
        let mut server = WebSocket::from_raw_socket(server, Role::Server, None);
        let hello = json!({"Hello":{"version":"1.6.4","username":name,"room":{"name":"room-1"}}});
        client.receive(&hello.to_string(), || None)?;
        assert!(sent(&mut server)?["List"].is_object());
        Ok((client, server))
    }

    #[test]
    fn ticks_that_piled_up_come_to_one_jump_to_where_the_room_is_now() -> Fallible {
        let (mut client, mut server) = joined("alice")?;
        let mut say = |position: f64, server_counter: u64| {
            let state = json!({"State":{
                "playstate":{"position":position,"paused":false,"doSeek":false,"setBy":"bob"},
                "ignoringOnTheFly":{"client":0,"server":server_counter},
            }});
            server.send(Message::text(state.to_string()))
        };
        // Somebody starts the room, and it plays on while this client is busy.
        say(100.0, 1)?;
        for second in 1..12 {
            say(100.0 + f64::from(second), 0)?;
        }
        let outcome = client.poll_newest(|| Some(0))?.ok_or("nothing to do")?;
        assert_eq!(
            outcome.action,
            SyncplayAction::HardSeek {
                target_position_ms: 111_000,
                paused: false
            }
        );
        assert_eq!(client.poll_newest(|| Some(111_000))?, None);
        // A player that cannot say where it is must still make the jump.
        say(500.0, 1)?;
        say(501.0, 0)?;
        let outcome = client.poll_newest(|| None)?.ok_or("nothing to do")?;
        assert_eq!(outcome.position_ms, 501_000);
        assert!(matches!(outcome.action, SyncplayAction::HardSeek { .. }));
        Ok(())
    }

    #[test]
    fn a_seat_that_said_nothing_is_not_taken_for_one_without_a_picture() -> Fallible {
        let (mut client, _server) = joined("alice")?;
        let mut hear = |frame: Value| client.receive(&frame.to_string(), || None).map(drop);
        hear(json!({"List":{"room-1":{"alice":{"isReady":false},"guest":{"isReady":null}}}}))?;
        hear(
            json!({"State":{"playstate":{"position":100.0,"paused":false,"setBy":"guest"},
            "ignoringOnTheFly":{"client":0,"server":1}}}),
        )?;
        let start = client.state.clock_ms;
        client.look(start);
        assert_eq!(client.goes_back_to(start + 60_000), None);
        client.receive(
            &json!({"Set":{"ready":{"username":"guest","isReady":false}}}).to_string(),
            || None,
        )?;
        client.look(start);
        assert_eq!(client.goes_back_to(start + 60_000), Some(100_000));
        Ok(())
    }

    fn check_answer(sent: &Value, answer: &RoomAnswer, at: &str) {
        let sent = &sent["State"];
        let ms = |value: &Value| value.as_f64().map(|seconds| seconds * 1000.0);
        let near = |value: Option<f64>, expected: Option<f64>| match (value, expected) {
            (Some(value), Some(expected)) => (value - expected).abs() <= 1.0,
            (value, expected) => value == expected,
        };
        let position = ms(&sent["playstate"]["position"]);
        assert!(
            near(position, Some(answer.position_ms)),
            "{at}: position in {sent}"
        );
        assert_eq!(sent["playstate"]["paused"], answer.paused, "{at}: paused");
        assert_eq!(
            sent["ignoringOnTheFly"]["server"], answer.server,
            "{at}: server"
        );
        assert_eq!(
            sent["ignoringOnTheFly"]["client"],
            answer.claim.unwrap_or(0),
            "{at}: claim"
        );
        assert_eq!(
            sent["playstate"]["doSeek"],
            answer.claim.is_some(),
            "{at}: doSeek"
        );
        let trip = ms(&sent["ping"]["clientRtt"]);
        assert!(
            near(trip, answer.client_rtt_ms),
            "{at}: clientRtt in {sent}"
        );
    }

    #[test]
    fn every_shared_room_case_passes() -> Fallible {
        let path = concat!(
            env!("CARGO_MANIFEST_DIR"),
            "/../../spec/conformance/room.vectors.json"
        );
        let spec: RoomSpec = serde_json::from_str(&std::fs::read_to_string(path)?)?;
        assert!(!spec.room_vectors.is_empty());
        let wait = spec.unanswered_claim.give_up_after_ms;
        assert_eq!(SyncplayMachine::CLAIM_WAIT_MS, wait);
        for vector in spec.room_vectors {
            let (mut client, mut server) = joined(&vector.joined_as)?;
            let rule = &spec.silent_link;
            let dog = &client.watchdog;
            assert_eq!(dog.idle_ping, Duration::from_millis(rule.probe_after_ms));
            assert_eq!(
                dog.pong_timeout,
                Duration::from_millis(rule.give_up_after_ms)
            );
            for (index, step) in vector.steps.into_iter().enumerate() {
                let at = format!("{} step {}", vector.id, index + 1);
                if let RoomStep::Rejoin { joined_as, .. } = &step {
                    (client, server) = joined(joined_as)?;
                }
                let room = match step {
                    RoomStep::ServerState {
                        now_ms,
                        player_ms,
                        frame,
                        answer,
                        room,
                    }
                    | RoomStep::Rejoin {
                        now_ms,
                        player_ms,
                        frame,
                        answer,
                        room,
                        ..
                    } => {
                        client.state.clock_ms = now_ms;
                        client.receive(&frame.to_string(), || player_ms)?;
                        // Frames keep their order: with no answer, this is the next one.
                        client.ready(true)?;
                        if let Some(answer) = answer {
                            check_answer(&sent(&mut server)?, &answer, &at);
                        }
                        assert!(
                            sent(&mut server)?["Set"].is_object(),
                            "{at}: one answer at most"
                        );
                        room
                    }
                    RoomStep::LocalSeek {
                        now_ms,
                        position_ms,
                        room,
                    } => {
                        client.control_at(now_ms, position_ms, None)?;
                        sent(&mut server)?;
                        room
                    }
                    RoomStep::LocalPause {
                        now_ms,
                        position_ms,
                        room,
                    } => {
                        client.control_at(now_ms, position_ms, Some(true))?;
                        sent(&mut server)?;
                        room
                    }
                    RoomStep::LocalPlay {
                        now_ms,
                        position_ms,
                        room,
                    } => {
                        client.control_at(now_ms, position_ms, Some(false))?;
                        sent(&mut server)?;
                        room
                    }
                    RoomStep::SocketLost { room } => {
                        client.disconnect();
                        room
                    }
                };
                let now = client.state.syncplay.snapshot();
                assert_eq!(now.command_id, room.command_id, "{at}: commandId");
                let authority = client.state.syncplay.authority();
                assert_eq!(authority, room.authority, "{at}: authority");
                assert_eq!(now.paused, room.paused, "{at}: paused");
                assert!(
                    now.position_ms.abs_diff(room.position_ms) <= 1,
                    "{at}: positionMs is {}",
                    now.position_ms
                );
            }
        }
        Ok(())
    }

    #[test]
    fn a_person_on_two_devices_has_one_seat_until_both_are_gone() {
        let user = |id, title: &str| User {
            id,
            uuid: None,
            title: Some(title.into()),
            username: None,
            thumb: None,
        };
        let mut state = WatchTogetherState::empty("mine", &[user(7, "alice"), user(8, "bob")]);
        state.local_user_id = 7;
        let mine = r#"{"userID":"7","deviceIdentifier":"mine"}"#;
        let seat = |state: &WatchTogetherState| {
            let seat = &state.participants[0];
            (seat.is_present, seat.is_ready)
        };
        // Our own lost connection still has the name, so this one got an underscore.
        state.presence(mine, true, Some(false));
        state.presence(&format!("{mine}_"), true, Some(true));
        assert_eq!(seat(&state), (true, false));
        state.presence(mine, false, None);
        assert_eq!(
            seat(&state),
            (true, true),
            "the old connection took our seat with it"
        );
        // The same person's phone, which joins with a plain name.
        state.presence("alice", true, Some(false));
        assert_eq!(seat(&state), (true, false));
        state.presence("alice", false, None);
        assert_eq!(seat(&state), (true, true));
        for name in ["bob", "bob_"] {
            state.presence(name, true, Some(true));
        }
        assert_eq!(
            state.participants.len(),
            2,
            "a second device is not another person"
        );
        state.presence("bob", false, None);
        assert!(state.participants[1].is_present);
        state.presence("bob_", false, None);
        assert!(!state.participants[1].is_present);
    }

    #[test]
    fn people_go_by_the_name_the_room_lists_for_them() -> serde_json::Result<()> {
        let users: Vec<User> = serde_json::from_value(json!([
            {"id":7,"title":"Alice"},{"id":36,"title":"Viewer 36"}
        ]))?;
        for name in [
            r#"{"userID":"36","deviceIdentifier":"phone","deviceName":"Plex for Android"}"#,
            r#"{"userID":"36","deviceIdentifier":"phone"}_"#,
            r#"{"userID":36}"#,
            "viewer36",
            "Viewer 36_",
        ] {
            let mut state = WatchTogetherState::empty("mine", &users);
            state.presence(name, true, None);
            assert_eq!(state.participants.len(), 2, "{name}");
            assert!(state.participants[1].is_present, "{name}");
        }
        // Someone the room does not list has a name too, and it is never the one apps read.
        let mut state = WatchTogetherState::empty("mine", &users);
        for name in [r#"{"userID":"9","deviceIdentifier":"tv"}"#, r#"{"user":1}"#] {
            state.presence(name, true, None);
        }
        let strangers: Vec<_> = state.participants[2..].iter().collect();
        assert!(
            matches!(&strangers[..], [a, b] if a.display_name == "Viewer" && b.display_name == "Viewer")
        );
        Ok(())
    }

    #[test]
    fn this_desktop_joins_as_a_plex_app_does_by_account_and_device()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let hello = Frames::for_host("together.plex.tv").hello("room", 7, "desk-1");
        let name = hello["Hello"]["username"].as_str().ok_or("no name")?;
        assert_eq!(
            serde_json::from_str::<Value>(name)?,
            json!({"userID":"7","deviceIdentifier":"desk-1","deviceName":"Multiplex Desktop"})
        );
        assert_eq!(identity(name), Some((7, "desk-1".into())));
        Ok(())
    }

    #[test]
    fn a_frame_is_as_old_as_half_the_round_trip_plus_what_the_server_does_not_see() {
        let none = Latency::default();
        let ping = json!({"clientLatencyCalculation": 10.0, "serverRtt": 0.1});
        let even = none.measure(&ping, 10_100);
        assert!((even.forward - 50.0).abs() < 0.001);
        assert!((none.measure(&ping, 10_200).forward - 200.0).abs() < 0.001);
        assert_eq!(even.answer(ping.clone())["clientRtt"], json!(0.1));
        assert_eq!(none.measure(&ping, 9_000), none);
        assert_eq!(none.measure(&json!({}), 10_100), none);
    }

    #[test]
    fn heartbeats_are_answered_with_where_the_player_is_unless_it_is_far_off() {
        let machine = SyncplayMachine::new("mine", 1, false, 0, 0, DriftConfig::default());
        let reported = |paused, at| machine.reported_position_ms(10_000, paused, at);
        assert_eq!(reported(false, Some(9_880)), 9_880);
        assert_eq!(reported(false, Some(0)), 10_000);
        assert_eq!(reported(true, Some(9_880)), 10_000);
        assert_eq!(reported(false, None), 10_000);
    }

    #[test]
    fn counter_only_frames_preserve_revision_and_match_the_outstanding_claim() {
        let mut machine = SyncplayMachine::new("mine", 1, true, 0, 0, DriftConfig::default());
        let tick = Counters::default();
        assert_eq!(
            resolve_revision(&machine, None, None, &tick),
            Some((1, "server".into()))
        );
        machine.apply(SyncplayEvent::LocalSeek {
            now_ms: 1,
            position_ms: 500,
        });
        let ack = |id| Counters {
            client: Some(id),
            server: None,
        };
        assert_eq!(resolve_revision(&machine, None, None, &tick), None);
        assert_eq!(
            resolve_revision(&machine, None, Some("mine".into()), &ack(1)),
            None
        );
        let local = Some((2, "mine".to_owned()));
        assert_eq!(resolve_revision(&machine, None, None, &ack(2)), local);
        assert_eq!(
            resolve_revision(&machine, None, Some("mine".into()), &tick),
            None
        );
        let remote = Counters {
            server: Some(7),
            client: Some(0),
        };
        assert_eq!(
            resolve_revision(&machine, None, Some("other".into()), &remote),
            Some((3, "other".into()))
        );
    }
}
