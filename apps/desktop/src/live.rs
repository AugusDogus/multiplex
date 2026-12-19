//! One worker owns the blocking TLS, WebSocket and player handles. Rune only
//! consumes snapshots and sends intent, including while a PIN is being linked.
use crate::{
    artwork::{ArtworkCache, prefetch_artwork, take_staged},
    catalog::{Catalog, Entry, PlaybackDetails, resume_ms},
    downloads::{Saved, Scope},
    in_window::{InWindowPlayer, LivePlayer, Setting},
    net::{Client, Error, PlexTracks, Result, Room, Session, TrackPlayback, room_rating_key},
    playback::{MpvIpcBackend, PlaybackBackend, PlaybackTelemetry, SeekTarget, TransportState},
    quality::{Quality, Subtitles},
    state::{WatchTogetherState, media_item_duration_ms, media_item_title},
    syncplay_ws::Syncplay,
};
use mpx_core_rs::SyncplayAction;
use mpx_protocol::{LibraryShelf, MediaItem, MediaKind};
use rune::Waker;
use std::{
    sync::{
        Arc, Weak,
        mpsc::{self, Receiver, RecvTimeoutError, Sender},
    },
    thread,
    time::{Duration, Instant},
};

pub(crate) enum Command {
    Play(Box<MediaItem>),
    Next,
    Dismiss,
    Profiles,
    Profile(String, Option<String>),
    Friends,
    Download(Box<MediaItem>),
    Sync(Vec<Saved>),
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
    Downloads(Scope, Vec<Saved>),
    Progress(Scope, String, u8, Arc<std::sync::atomic::AtomicBool>),
    Downloaded(Scope, Result<Saved>),
    Synced(Saved),
    RetrySync,
    Profiles(Vec<crate::net::Profile>),
    Friends(Vec<crate::net::User>),
    Dismissed,
    Library(Box<Catalog>, ArtworkCache, Vec<String>),
    SignedOut(Client),
    Entries(String, Arc<Vec<Entry>>),
    Thumbnails(Weak<Vec<Entry>>, ArtworkCache),
    Recent(Option<LibraryShelf>),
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
    pub fn start(client: Client, token: Option<String>, wake: Waker) -> Self {
        let (commands, rx) = mpsc::channel();
        let (tx, updates) = mpsc::channel();
        let worker = thread::spawn(move || {
            let send = std::sync::Arc::new(move |update| {
                if tx.send(update).is_ok() {
                    wake()
                }
            });
            if let Err(e) = run(client, token, &rx, send.clone()) {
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

type Notify = std::sync::Arc<dyn Fn(Update) + Send + Sync>;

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
    let token = token.or(cached);
    let mut remembered = None;
    if client.credentials.is_some()
        && let Some(t) = &token
    {
        match Scope::cached(client.origin(), t) {
            Ok(Some(scope)) => {
                match scope.list() {
                    Ok(rows) => send(Update::Downloads(scope.clone(), rows)),
                    Err(e) => send(Update::Status(e.to_string())),
                }
                remembered = Some(scope);
            }
            Ok(None) => {}
            Err(e) => send(Update::Status(e.to_string())),
        }
    }
    let connect = || -> Result<Option<(Session, Catalog)>> {
        let mut session = match token
            .as_deref()
            .map(|t| client.connect_with_token(t))
            .transpose()
        {
            Ok(Some(s)) => s,
            Ok(None) | Err(Error::Status(_, 401 | 403)) if persist_profile => {
                let Some(s) = link_pin(&client, rx, send.as_ref())? else {
                    return Ok(None);
                };
                s.persist()?;
                s
            }
            Ok(None) => return Err(Error::Credentials),
            Err(e) => return Err(e),
        };
        if let Some(scope) = &remembered
            && let Some(i) = session
                .servers
                .iter()
                .position(|s| s.endpoint.machine_identifier == scope.server)
            && Scope::new(&session.switched(i)?) == *scope
        {
            session = session.switched(i)?;
        }
        send(Update::Status(format!(
            "Loading {}",
            session.endpoint.server_name
        )));
        let catalog = session.catalog()?;
        Ok(Some((session, catalog)))
    };
    let (session, catalog) = loop {
        match connect() {
            Ok(Some(pair)) => break pair,
            Ok(None) => return Ok(()),
            Err(e @ (Error::Transport(_) | Error::Discovery | Error::Status(_, 500..=599))) => {
                send(Update::Status(format!(
                    "Offline. {e} Retrying automatically."
                )));
                match rx.recv_timeout(Duration::from_secs(10)) {
                    Ok(Command::Stop) | Err(RecvTimeoutError::Disconnected) => return Ok(()),
                    _ => continue,
                }
            }
            Err(e) => return Err(e),
        }
    };
    downloads(&session, &send);
    prefetch_artwork(&session, &catalog);
    send(Update::Library(
        Box::new(catalog.clone()),
        take_staged(),
        server_names(&session),
    ));
    let mut worker = Worker::new(session, catalog, send.clone(), persist_profile);
    let mut retry = Instant::now();
    let mut last = Instant::now();
    loop {
        if retry.elapsed() >= Duration::from_secs(20) {
            retry = Instant::now();
            send(Update::RetrySync);
        }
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
                    worker.cancel_download();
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
                if let Err(e) = worker.tick() {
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

#[derive(Default)]
struct Scrobble {
    sent: bool,
}
impl Scrobble {
    fn due(&mut self, t: &PlaybackTelemetry) -> bool {
        if self.sent
            || !matches!(t.media_kind, MediaKind::Movie | MediaKind::Tv)
            || t.duration_ms == 0
            || t.position_ms < t.duration_ms - t.duration_ms / 10
        {
            return false;
        }
        self.sent = true;
        true
    }
}

struct Worker {
    details: PlaybackDetails,
    direct: Option<url::Url>,
    fallback: bool,
    transcode: Option<uuid::Uuid>,
    missing_audio: Option<u64>,
    server_audio: Option<u64>,
    server_subtitle: Option<u64>,
    quality: Quality,
    apply_tracks: bool,
    scrobble: Scrobble,
    persist_profile: bool,
    syncing: Option<thread::JoinHandle<()>>,
    download: Option<Arc<std::sync::atomic::AtomicBool>>,
    session: Session,
    catalog: Catalog,
    player: Option<Box<dyn LivePlayer>>,
    reported: Instant,
    room: Option<Syncplay>,
    playing: String,
    playing_key: String,
    reset_rate: Option<Instant>,
    send: Notify,
}
impl Worker {
    fn new(session: Session, catalog: Catalog, send: Notify, persist_profile: bool) -> Self {
        Self {
            session,
            catalog,
            player: None,
            room: None,
            playing: String::new(),
            playing_key: String::new(),
            reset_rate: None,
            reported: Instant::now(),
            send,
            persist_profile,
            details: PlaybackDetails::default(),
            direct: None,
            fallback: false,
            transcode: None,
            missing_audio: None,
            server_audio: None,
            server_subtitle: None,
            quality: Quality::Original,
            apply_tracks: false,
            scrobble: Scrobble::default(),
            download: None,
            syncing: None,
        }
    }
    fn sample_player(&mut self) -> Result<PlaybackTelemetry> {
        let player = self.player.as_mut().ok_or(Error::Media)?;
        if let Err(error) = player.tick(0) {
            if self.fallback {
                self.change_quality(crate::quality::Quality::Original, true)?;
                (self.send)(Update::Status(
                    "Direct playback failed. Playing a Plex transcode.".into(),
                ));
            } else {
                return Err(error.into());
            }
        }
        if self.apply_tracks && self.player.as_ref().is_some_and(|p| p.ready()) {
            self.apply_tracks = false;
            if let Err(error) = self.restore_tracks() {
                (self.send)(Update::Status(error.to_string()));
            }
        }
        Ok(self.player.as_ref().ok_or(Error::Media)?.telemetry())
    }
    fn tick(&mut self) -> Result<()> {
        let mut tel = self.sample_player()?;
        if self.scrobble.due(&tel) {
            match self.session.scrobble(&self.playing_key) {
                Ok(()) => (self.send)(Update::Watched(self.playing_key.clone(), true)),
                Err(e) => (self.send)(Update::Status(e.to_string())),
            }
        }
        if self.room.is_none()
            && self.details.next.is_some()
            && (tel.state == TransportState::Idle
                || (tel.state == TransportState::Playing
                    && self.details.countdown(&tel) == Some(0)))
        {
            self.play_next()?;
        } else if tel.state == TransportState::Idle {
            self.stop();
            self.refresh_recent()?;
        } else {
            tel.media_key.clone_from(&self.playing_key);
            let caption = self.player.as_ref().and_then(|p| p.caption());
            (self.send)(Update::Player(self.playing.clone(), tel, caption));
            if self.reported.elapsed() >= Duration::from_secs(10) {
                self.report(false);
            }
        }
        Ok(())
    }
    fn play_next(&mut self) -> Result<()> {
        if self.room.is_some() {
            return Err(Error::Media);
        }
        let next = self.details.next.take().ok_or(Error::Media)?;
        self.load(&MediaItem::Tv(*next), false)
    }
    fn stop_transcode(&mut self) {
        if let Some(id) = self.transcode.take()
            && let Err(e) = self.session.stop_transcode(id)
        {
            (self.send)(Update::Status(e.to_string()));
        }
    }

    // Direct Play changes tracks locally. PMS transcodes the selections saved on the part.
    fn persist_streams(&mut self, audio: Option<u64>, subtitle: Option<u64>) -> Result<()> {
        let audio = audio.filter(|id| Some(*id) != self.server_audio);
        let subtitle = subtitle.filter(|id| Some(*id) != self.server_subtitle);
        if audio.is_none() && subtitle.is_none() {
            return Ok(());
        }
        self.session
            .select_streams(self.details.part_id.ok_or(Error::Media)?, audio, subtitle)?;
        if let Some(id) = audio {
            self.server_audio = Some(id);
        }
        if let Some(id) = subtitle {
            self.server_subtitle = (id != 0).then_some(id);
        }
        Ok(())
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
            self.persist_streams(
                details.selected(2).map(|stream| stream.id),
                details
                    .selected(3)
                    .filter(|_| subtitles == Subtitles::Burn)
                    .map(|stream| stream.id),
            )?;
            self.session
                .hls(&self.playing_key, quality, id, subtitles)?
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
        let details = self.details.clone();
        self.replan(&details, quality, force_hls)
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

    fn restore_tracks(&mut self) -> Result<()> {
        if self.transcode.is_none()
            && let Some(index) = self.details.selected_index(2)
        {
            self.switch_track(Setting::Audio(index))?;
            if self.apply_tracks {
                return Ok(());
            }
        }
        if let Some(stream) = self.details.selected(3)
            && !stream.bitmap()
        {
            if stream.key.is_some() {
                self.local_track(Setting::External(stream.id))?;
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
                Err(Error::Playback(crate::playback::PlaybackError::MissingTrack)) => true,
                Err(error) => return Err(error),
            };
        let restore_direct = matches!(setting, Setting::Subtitle(None))
            && self.quality == Quality::Original
            && self.transcode.is_some()
            && Subtitles::for_details(&self.details) == Subtitles::Burn
            && self
                .details
                .selected(2)
                .is_none_or(|s| self.missing_audio != Some(s.id));
        let mut next = self.details.clone();
        for s in &mut next.streams {
            if s.stream_type == kind {
                s.selected = s.id == id;
            }
        }
        if replan {
            let audio = if kind == 2 {
                Some(id)
            } else {
                self.details.selected(2).map(|stream| stream.id)
            };
            let subtitle = (kind == 3).then_some(id);
            if let Err(cause) = self
                .persist_streams(audio, subtitle)
                .and_then(|()| self.replan(&next, self.quality, !restore_direct))
            {
                return Err(self.abandon_switch(kind, cause));
            }
        }
        if kind == 2 && !hls {
            self.missing_audio = replan.then_some(id);
        }
        self.details = next;
        Ok(())
    }

    // Best-effort restore of the committed pick on PMS. A refusal leaves
    // `server_*` drifted, so the next HLS plan reconciles before it loads.
    fn abandon_switch(&mut self, kind: u8, cause: Error) -> Error {
        let audio = self.details.selected(2).map(|stream| stream.id);
        let subtitle = (kind == 3).then(|| self.details.selected(3).map_or(0, |stream| stream.id));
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
    fn install(&mut self, session: Session, profile: bool) -> Result<()> {
        let catalog = session.catalog()?;
        self.leave()?;
        self.stop();
        if profile && self.persist_profile {
            session.persist()?;
        }
        self.cancel_download();
        downloads(&session, &self.send);
        prefetch_artwork(&session, &catalog);
        (self.send)(Update::Library(
            Box::new(catalog.clone()),
            take_staged(),
            server_names(&session),
        ));
        self.session = session;
        self.catalog = catalog;
        Ok(())
    }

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
        }
    }
    fn stop(&mut self) {
        self.stop_transcode();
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
        let video = matches!(item, MediaItem::Movie(_) | MediaItem::Tv(_));
        self.missing_audio = None;
        self.server_audio = details.selected(2).map(|stream| stream.id);
        self.server_subtitle = details.selected(3).map(|stream| stream.id);
        self.details = details.clone();
        self.playing_key = item.key().to_owned();
        self.direct = video.then(|| url.clone());
        let url = if video {
            self.plan(&details, Quality::Original, false)?
        } else {
            self.fallback = false;
            self.apply_tracks = false;
            url
        };
        let duration = media_item_duration_ms(item);
        let mut start = || -> Result<()> {
            if let Err(error) = player.load(url.as_str(), item.media_kind(), duration) {
                if !self.fallback {
                    return Err(error.into());
                }
                let hls = self.plan(&details, Quality::Original, true)?;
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
        self.scrobble = Scrobble::default();
        (self.send)(Update::Details(details, surface));
        self.reset_rate = None;
        self.player = Some(player);
        self.playing = media_item_title(item);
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
    fn entries(&self, title: String, entries: Vec<Entry>) {
        // Opening a long season must not block transport or SyncPlay on its thumbnails.
        let entries = Arc::new(entries);
        let list = Arc::downgrade(&entries);
        let requests: Vec<_> = entries
            .iter()
            .filter_map(|entry| {
                let Entry::Playable(item, info) = entry else {
                    return None;
                };
                if !matches!(item.as_ref(), MediaItem::Tv(_)) {
                    return None;
                }
                Some((item.key().to_owned(), info.thumb.clone()?))
            })
            .collect();
        (self.send)(Update::Entries(title, entries));
        if requests.is_empty() {
            return;
        }
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            for batch in requests.chunks(4) {
                if list.strong_count() == 0 {
                    break;
                }
                crate::artwork::prefetch_episodes(&session, batch);
                send(Update::Thumbnails(list.clone(), take_staged()));
            }
        });
    }
    fn cancel_download(&mut self) {
        if let Some(cancel) = self.download.take() {
            cancel.store(true, std::sync::atomic::Ordering::Release);
        }
    }
    fn handle(&mut self, cmd: Command) -> Result<()> {
        if !matches!(cmd, Command::Sync(_)) {
            (self.send)(Update::Status(String::new()));
        }
        match cmd {
            Command::Next => self.play_next()?,
            Command::Dismiss => {
                self.details.next = None;
                (self.send)(Update::Dismissed);
            }
            Command::Profiles => (self.send)(Update::Profiles(self.session.profiles()?)),
            Command::Profile(id, pin) => {
                self.install(self.session.switch_profile(&id, pin.as_deref())?, true)?
            }
            Command::Friends => (self.send)(Update::Friends(self.session.friends()?)),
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
            Command::Search(query) => {
                self.entries(format!("Results for {query}"), self.session.search(&query)?)
            }
            Command::Children(key, title) => self.entries(title, self.session.children(&key)?),
            Command::Watched(key, watched) => {
                if watched {
                    self.session.scrobble(&key)?;
                } else {
                    self.session.unscrobble(&key)?;
                }
                (self.send)(Update::Watched(key, watched));
                self.refresh_recent()?;
            }
            Command::Switch(index) => self.install(self.session.switched(index)?, false)?,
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
                match setting {
                    Setting::Speed(_) if self.room.is_some() => return Err(Error::RoomSpeed),
                    Setting::Quality(q) => self.change_quality(q, false)?,
                    Setting::External(_) | Setting::Audio(_) | Setting::Subtitle(_) => {
                        self.switch_track(setting)?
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
                let tel = self.sample_player()?;
                let player = self.player.as_mut().ok_or(Error::Media)?;
                if self.room.is_some() {
                    player.set_rate(1.0)?;
                }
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
        fn external(&mut self, _: &Session, _: &str) -> Result<()> {
            Err(Error::Media)
        }
    }

    type TestResult = std::result::Result<(), Box<dyn std::error::Error>>;

    fn with_direct_play(
        test: impl FnOnce(&mut Worker, Receiver<String>) -> TestResult,
    ) -> TestResult {
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let (tx, rx) = mpsc::channel();
        let server = thread::spawn(move || support::serve_with_requests(listener, None, Some(tx)));
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let catalog = session.catalog()?;
        let mut worker = Worker::new(session, catalog, Arc::new(|_| {}), false);
        worker.playing_key = "101".into();
        worker.direct = Some(worker.session.stream("/library/parts/42/video.mp4")?);
        worker.details.part_id = Some(42);
        worker.details.streams = serde_json::from_value(serde_json::json!([
            {"id":5,"streamType":2},{"id":6,"streamType":2,"selected":true},{"id":7,"streamType":2},
            {"id":8,"streamType":3,"codec":"pgs"},{"id":9,"streamType":3,"codec":"srt"}
        ]))?;
        worker.server_audio = Some(6);
        let details = worker.details.clone();
        let direct = worker.plan(&details, Quality::Original, false)?;
        let mut player = MockVideoSurface::new(16, 16)?;
        player.load(direct.as_str(), MediaKind::Movie, 120000)?;
        worker.player = Some(Box::new(player));
        let result = test(&mut worker, rx);
        worker.session.delete("room-1")?;
        server
            .join()
            .map_err(|_| "fixture thread")?
            .map_err(|e| e.to_string())?;
        result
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
                assert_eq!(requests.try_recv()?, format!("/library/parts/42?{query}"));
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
            assert_eq!(requests.try_recv()?, "/library/parts/42?subtitleStreamID=8");

            worker.switch_track(Setting::Subtitle(None))?;
            worker.restore_tracks()?;
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(
                url::Url::parse(&tel.media_key)?.path(),
                "/library/parts/42/video.mp4"
            );
            assert!(worker.transcode.is_none());
            assert_eq!(requests.try_recv()?, "/library/parts/42?subtitleStreamID=0");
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
            assert_eq!(requests.try_recv()?, "/library/parts/42?audioStreamID=7");
            assert_eq!(requests.try_recv()?, "/library/parts/42?audioStreamID=6");
            assert_eq!(worker.details.selected(2).map(|s| s.id), Some(6));
            assert_eq!(worker.server_audio, Some(6));
            assert!(worker.player.is_some());

            // Simulate a refused restore leaving PMS drifted, then verify the
            // next quality change reconciles PMS back to committed audio 6.
            worker.direct = saved_direct;
            worker.server_audio = Some(7);
            let old_session = worker.transcode.ok_or("missing HLS session")?;
            worker.change_quality(Quality::P480, false)?;
            assert_eq!(requests.try_recv()?, "/library/parts/42?audioStreamID=6");
            assert_eq!(
                requests.try_recv()?,
                format!("/video/:/transcode/universal/stop?session={old_session}")
            );
            assert_eq!(worker.server_audio, Some(6));
            assert_eq!(worker.details.selected(2).map(|s| s.id), Some(6));
            Ok(())
        })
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
    fn scrobble_is_once_per_video_across_seeks() -> Result<()> {
        let mut t = crate::playback::MockVideoSurface::new(16, 16)?.telemetry();
        let mut mark = Scrobble::default();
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
        assert!(Scrobble::default().due(&t));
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
