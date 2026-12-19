//! One worker owns the blocking TLS, WebSocket and player handles. Rune only
//! consumes snapshots and sends intent, including while a PIN is being linked.
use crate::{
    artwork::{ArtworkCache, prefetch_artwork, take_staged},
    catalog::{Catalog, Entry, PlaybackDetails, resume_ms},
    in_window::{InWindowPlayer, LivePlayer, Setting},
    net::{Client, Error, Result, Room, Session, room_rating_key},
    playback::{MpvIpcBackend, PlaybackBackend, PlaybackTelemetry, SeekTarget, TransportState},
    state::{WatchTogetherState, media_item_duration_ms, media_item_title},
    syncplay_ws::Syncplay,
};
use mpx_core_rs::SyncplayAction;
use mpx_protocol::{LibraryShelf, MediaItem, MediaKind};
use rune::Waker;
use std::{
    sync::mpsc::{self, Receiver, RecvTimeoutError, Sender},
    thread,
    time::{Duration, Instant},
};

pub(crate) enum Command {
    Play(Box<MediaItem>),
    Create(Box<MediaItem>, Vec<u64>),
    Search(String),
    Children(String, String),
    Switch(usize),
    SignOut,
    Close,
    Watched(String, bool),
    Configure(Setting),
    Pause(bool),
    Join(String),
    Leave,
    Toggle,
    Seek(SeekTarget),
    Audio { volume: u8, muted: bool },
    Chat(String),
    React(String),
    Stop,
}
pub(crate) enum Update {
    Status(String),
    Library(Box<Catalog>, ArtworkCache, Vec<String>),
    SignedOut(Client),
    Entries(String, Vec<Entry>),
    Recent(Option<LibraryShelf>),
    Watched(String, bool),
    Details(PlaybackDetails, rune::NativeSurface),
    Setting(Setting),
    Room(Box<WatchTogetherState>),
    Player(String, PlaybackTelemetry),
    Stopped,
}

pub(crate) struct Controller {
    pub commands: Sender<Command>,
    pub updates: Receiver<Update>,
    worker: Option<thread::JoinHandle<()>>,
}
impl Controller {
    pub fn start(client: Client, token: Option<String>, wake: Waker) -> Self {
        let (commands, rx) = mpsc::channel();
        let (tx, updates) = mpsc::channel();
        let worker = thread::spawn(move || {
            let send = |update| {
                if tx.send(update).is_ok() {
                    wake()
                }
            };
            if let Err(e) = run(client, token, &rx, &send) {
                send(Update::Status(e.to_string()));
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

fn link_pin(
    client: &Client,
    rx: &Receiver<Command>,
    send: &dyn Fn(Update),
) -> Result<Option<Session>> {
    let pin = client.pin()?;
    if client.is_emulator() {
        client.approve_local(&pin)?;
    } else {
        send(Update::Status(format!(
            "Enter {} at plex.tv/link",
            pin.code
        )));
    }
    loop {
        if let Some(session) = client.poll(&pin)? {
            return Ok(Some(session));
        }
        match rx.recv_timeout(Duration::from_secs(2)) {
            Ok(Command::Stop) | Err(RecvTimeoutError::Disconnected) => return Ok(None),
            _ => continue,
        }
    }
}

fn run(
    client: Client,
    token: Option<String>,
    rx: &Receiver<Command>,
    send: &dyn Fn(Update),
) -> Result<()> {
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
    let session = if let Some(t) = token {
        // An environment override is transient and never replaces the saved login.
        client.connect_with_token(&t)?
    } else {
        match cached
            .as_deref()
            .map(|t| client.connect_with_token(t))
            .transpose()
        {
            Ok(Some(session)) => session,
            Ok(None) | Err(Error::Status(_, 401 | 403)) => {
                let Some(session) = link_pin(&client, rx, send)? else {
                    return Ok(());
                };
                session.persist()?;
                session
            }
            Err(e) => return Err(e),
        }
    };
    send(Update::Status(format!(
        "Loading {}",
        session.endpoint.server_name
    )));
    let catalog = session.catalog()?;
    prefetch_artwork(&session, &catalog);
    send(Update::Library(
        Box::new(catalog.clone()),
        take_staged(),
        server_names(&session),
    ));
    let mut worker = Worker {
        session,
        catalog,
        player: None,
        room: None,
        playing: String::new(),
        playing_key: String::new(),
        reset_rate: None,
        reported: Instant::now(),
        send,
    };
    let mut last = Instant::now();
    loop {
        let delay = if worker.room.is_some() {
            Duration::ZERO
        } else {
            Duration::from_millis(250)
        };
        let mut changed = false;
        match rx.recv_timeout(delay) {
            Ok(Command::Stop) | Err(RecvTimeoutError::Disconnected) => break,
            Ok(Command::SignOut) => match worker.session.sign_out() {
                Ok(()) => {
                    worker.stop();
                    send(Update::SignedOut(client));
                    return Ok(());
                }
                Err(e) => send(Update::Status(e.to_string())),
            },
            Ok(cmd) => {
                changed = true;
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
                    worker.room = None;
                    send(Update::Room(Box::new(WatchTogetherState::empty("", &[]))));
                    send(Update::Status(e.to_string()));
                }
            }
        }
        if changed || last.elapsed() >= Duration::from_millis(250) {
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
                if let Err(e) = player.tick(0) {
                    worker.stop();
                    send(Update::Status(e.to_string()));
                } else {
                    let mut tel = player.telemetry();
                    if tel.state == TransportState::Idle {
                        worker.stop();
                        if let Err(e) = worker.refresh_recent() {
                            send(Update::Status(e.to_string()));
                        }
                    } else {
                        tel.media_key.clone_from(&worker.playing_key);
                        send(Update::Player(worker.playing.clone(), tel));
                        if worker.reported.elapsed() >= Duration::from_secs(10) {
                            worker.report(false);
                        }
                    }
                }
            }
        }
    }
    worker.stop();
    Ok(())
}

fn server_names(session: &Session) -> Vec<String> {
    session
        .servers
        .iter()
        .map(|s| s.endpoint.server_name.clone())
        .collect()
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
            let deadline = nudge_deadline(Instant::now(), *drift_ms, *playback_rate);
            player.set_rate(if deadline.is_some() {
                *playback_rate
            } else {
                1.0
            })?;
            return Ok(deadline);
        }
        SyncplayAction::None => player.set_rate(1.0)?,
        SyncplayAction::Broadcast { .. } => {}
    }
    Ok(None)
}

struct Worker<'a> {
    session: Session,
    catalog: Catalog,
    player: Option<Box<dyn LivePlayer>>,
    reported: Instant,
    room: Option<Syncplay>,
    playing: String,
    playing_key: String,
    reset_rate: Option<Instant>,
    send: &'a dyn Fn(Update),
}
impl Worker<'_> {
    fn report(&mut self, stopped: bool) {
        self.reported = Instant::now();
        let Some(player) = &self.player else {
            return;
        };
        let t = player.telemetry();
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
        if let Err(error) = self.session.timeline(
            &self.playing_key,
            state,
            t.position_ms.min(t.duration_ms),
            t.duration_ms,
        ) {
            (self.send)(Update::Status(error.to_string()));
        } else if stopped
            && matches!(t.media_kind, MediaKind::Movie | MediaKind::Tv)
            && t.state == TransportState::Idle
        {
            (self.send)(Update::Watched(self.playing_key.clone(), true));
        }
    }
    fn stop(&mut self) {
        if self.player.is_some() {
            self.report(true);
            self.player = None;
            (self.send)(Update::Stopped);
        }
    }
    fn refresh_recent(&self) -> Result<()> {
        (self.send)(Update::Recent(self.session.continue_watching()?));
        Ok(())
    }
    fn load(&mut self, item: &MediaItem, paused: bool) -> Result<()> {
        let url = self.session.playback_url(&self.catalog, item)?;
        let details = if matches!(item, MediaItem::Movie(_) | MediaItem::Tv(_)) {
            match self.session.playback_details(item.key()) {
                Ok(d) => d,
                Err(Error::Status(_, 404)) => PlaybackDetails::default(),
                Err(error) => return Err(error),
            }
        } else {
            PlaybackDetails::default()
        };
        self.stop();
        let surface = rune::NativeSurface::new();
        let mut player: Box<dyn LivePlayer> =
            if std::env::var("MPX_EXTERNAL_MPV").as_deref() == Ok("1") {
                Box::new(MpvIpcBackend::for_session(&self.session)?)
            } else {
                Box::new(InWindowPlayer::new(surface.clone())?)
            };
        player.load(
            url.as_str(),
            item.media_kind(),
            media_item_duration_ms(item),
        )?;
        if paused {
            player.pause()?
        } else if self.room.is_none()
            && resume_ms(item) > 0
            && resume_ms(item) < media_item_duration_ms(item)
        {
            player.seek_ms(resume_ms(item))?;
        }
        (self.send)(Update::Details(details, surface));
        self.reset_rate = None;
        self.player = Some(player);
        self.playing = media_item_title(item);
        self.playing_key = item.key().to_owned();
        self.report(false);
        Ok(())
    }
    fn enter(&mut self, room: Room) -> Result<()> {
        let key = room_rating_key(&room.source_uri, &self.session.endpoint.machine_identifier)?;
        let item = self
            .catalog
            .shelves
            .iter()
            .flat_map(|s| &s.items)
            .find(|item| item.key() == key)
            .cloned()
            .map_or_else(|| self.session.library_item(key), Ok)?;
        let room = Syncplay::connect(&self.session, room)?;
        self.load(&item, true)?;
        self.room = Some(room);
        Ok(())
    }
    fn handle(&mut self, cmd: Command) -> Result<()> {
        (self.send)(Update::Status(String::new()));
        match cmd {
            Command::Search(query) => (self.send)(Update::Entries(
                format!("Results for {query}"),
                self.session.search(&query)?,
            )),
            Command::Children(key, title) => {
                (self.send)(Update::Entries(title, self.session.children(&key)?))
            }
            Command::Watched(key, watched) => {
                if watched {
                    self.session.scrobble(&key)?;
                } else {
                    self.session.unscrobble(&key)?;
                }
                (self.send)(Update::Watched(key, watched));
                self.refresh_recent()?;
            }
            Command::Switch(index) => {
                let session = self.session.switched(index)?;
                let catalog = session.catalog()?;
                self.leave()?;
                self.stop();
                prefetch_artwork(&session, &catalog);
                (self.send)(Update::Library(
                    Box::new(catalog.clone()),
                    take_staged(),
                    server_names(&session),
                ));
                self.session = session;
                self.catalog = catalog;
            }
            Command::Close => {
                self.stop();
                self.leave()?;
                self.refresh_recent()?;
            }
            Command::Play(item) => {
                if self.room.is_some() {
                    if self.playing_key != item.key() {
                        return Err(Error::Media);
                    }
                    if let Some(player) = &mut self.player {
                        player.play()?;
                        let position = player.telemetry().position_ms;
                        self.room_mut()?.control(position, Some(false))?;
                    } else {
                        self.load(&item, false)?;
                        self.room_mut()?.control(0, Some(false))?;
                    }
                } else {
                    self.load(&item, false)?
                }
            }
            Command::Create(item, users) => {
                self.session.playback_url(&self.catalog, &item)?;
                let room = self
                    .session
                    .create(&media_item_title(&item), item.key(), &users)?;
                self.enter(room)?;
            }
            Command::Join(id) => self.enter(self.session.join(&id)?)?,
            Command::Leave => self.leave()?,
            Command::Chat(body) => self.room_mut()?.chat(&body)?,
            Command::React(emoji) => self.room_mut()?.react(&emoji)?,
            Command::Audio { volume, muted } => self
                .player
                .as_mut()
                .ok_or(Error::Media)?
                .volume(volume, muted)?,
            Command::Configure(setting) => {
                self.player
                    .as_mut()
                    .ok_or(Error::Media)?
                    .configure(setting)?;
                (self.send)(Update::Setting(setting));
            }
            Command::Toggle | Command::Pause(_) | Command::Seek(_) => {
                let player = self.player.as_mut().ok_or(Error::Media)?;
                player.tick(0)?;
                let tel = player.telemetry();
                player.set_rate(1.0)?;
                let (position, pause) = if let Command::Seek(target) = cmd {
                    let position = target.resolve(&tel);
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
            Command::Stop | Command::SignOut => {}
        }
        Ok(())
    }
    fn leave(&mut self) -> Result<()> {
        if let Some(room) = &self.room {
            self.session.leave(&room.state.room_id)?;
            self.room = None;
            (self.send)(Update::Room(Box::new(WatchTogetherState::empty("", &[]))));
        }
        Ok(())
    }
    fn room_mut(&mut self) -> Result<&mut Syncplay> {
        self.room.as_mut().ok_or(Error::Socket)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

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
