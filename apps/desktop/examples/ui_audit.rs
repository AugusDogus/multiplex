//! Captures every major Desktop screen at 1440x900 against the emulator's stress catalog.
//!
//! ```sh
//! cargo run -p mpx-desktop --example ui_audit -- --out <dir> [--emulator <url>] [--light]
//! ```
//!
//! `--light` captures every screen in light mode. Without it, only `12-home-light.png` is.
//!
//! The real `DesktopState` signs in, browses, plays, and joins a room over loopback, and each
//! screen is reached through its own controls. Without `--emulator` this starts a private stress
//! emulator with Bun. A supplied emulator must be running with `MPX_EMULATE_FIXTURE=stress`.

use std::{
    io::{BufRead, BufReader},
    path::{Path, PathBuf},
    process::{Child, Command, Stdio},
    sync::Arc,
    time::{Duration, Instant},
};

use mpx_desktop::{
    build_app_spec,
    catalog::Catalog,
    downloads::Saved,
    headless::render_headless_png,
    headless_runtime,
    net::{Client, Error, PinnedSource, Room, Session},
    servers::{Libraries, Server, ServerLibrary},
    state::{DesktopState, RoomPhase, SignIn},
    syncplay_ws::Syncplay,
};
use mpx_protocol::MediaKind;
use rune::{Key, KeyEvent, Mods, Runtime};
use serde::Serialize;
use serde_json::json;

type AuditResult<T = ()> = Result<T, Box<dyn std::error::Error>>;

const WIDTH: u32 = 1440;
const HEIGHT: u32 = 900;
const FRAME: f64 = 1.0 / 60.0;
/// Virtual frames that let hover, spring, and layout motion land before a capture.
const SETTLE_FRAMES: usize = 45;
const TIMEOUT: Duration = Duration::from_secs(10);
/// How long the app must go without an update before its artwork counts as loaded.
const QUIET: Duration = Duration::from_millis(250);
const ISOLATED: &str = "MPX_UI_AUDIT_ISOLATED";

const LONG_MOVIE: &str = "The Extremely Long Unbroken Subtitle And Cinema Title That Stress Tests Truncation Across Cards Headers And Players";
const LONG_MOVIE_KEY: &str = "104";
const LONG_SHOW: &str = "Chronicles of the Intergalactic Orbital Cartography Collective";

/// A stress emulator owned by this run, stopped when the audit ends.
struct Emulator {
    process: Child,
    origin: String,
}

impl Emulator {
    fn start() -> AuditResult<Self> {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let mut process = Command::new("bun")
            .args([
                "-e",
                r#"import { startEmulator } from "./packages/emulate/src/index";
                console.log(startEmulator(0, { fixture: "stress" }).url.origin);"#,
            ])
            .current_dir(root)
            .stdout(Stdio::piped())
            .spawn()
            .map_err(|error| {
                format!("Could not start the stress emulator with Bun: {error}. Install Bun or pass --emulator <url>.")
            })?;
        let stdout = process.stdout.take();
        let mut emulator = Self {
            process,
            origin: String::new(),
        };
        BufReader::new(stdout.ok_or("The stress emulator has no output stream.")?)
            .read_line(&mut emulator.origin)?;
        emulator.origin.truncate(emulator.origin.trim_end().len());
        if emulator.origin.is_empty() {
            return Err("The stress emulator exited before it was ready. Run `bun install`, then try again.".into());
        }
        Ok(emulator)
    }
}

impl Drop for Emulator {
    fn drop(&mut self) {
        if let Err(error) = self.process.kill().and_then(|()| self.process.wait()) {
            eprintln!("Could not stop the stress emulator: {error}");
        }
    }
}

#[derive(Serialize)]
struct Shot {
    id: &'static str,
    screen: &'static str,
    label: &'static str,
    file: String,
}

fn runtime() -> Runtime<DesktopState> {
    headless_runtime((WIDTH as f32, HEIGHT as f32), 1.0)
}

struct Audit {
    rt: Runtime<DesktopState>,
    out: PathBuf,
    light: bool,
    shots: Vec<Shot>,
}

impl Audit {
    fn new(out: PathBuf, light: bool) -> Self {
        Self {
            rt: runtime(),
            out,
            light,
            shots: vec![],
        }
    }

    /// Replaces the app state without starting its network worker.
    fn show(&mut self, mut state: DesktopState) {
        state.light_mode = self.light;
        self.rt.update(|current, _| *current = state);
        self.step();
    }

    /// Starts the network worker, as opening the window would.
    fn connect(&mut self) -> AuditResult {
        let setup = build_app_spec().setup.ok_or("The app has no setup hook.")?;
        self.rt.update(|state, _| setup(state, Arc::new(|| {})));
        Ok(())
    }

    fn step(&mut self) {
        if self.rt.state.poll_live() {
            self.rt.update(|_, _| {});
        }
        self.rt.frame(FRAME);
    }

    fn wait(&mut self, what: &str, ready: impl Fn(&Runtime<DesktopState>) -> bool) -> AuditResult {
        let deadline = Instant::now() + TIMEOUT;
        loop {
            self.step();
            if ready(&self.rt) {
                return Ok(());
            }
            if Instant::now() >= deadline {
                return Err(format!(
                    "Timed out waiting for {what}. App status: {:?}",
                    self.rt.state.status
                )
                .into());
            }
            std::thread::sleep(Duration::from_millis(10));
        }
    }

    /// Lets posters requested by the page on screen arrive.
    fn wait_for_artwork(&mut self) {
        let deadline = Instant::now() + TIMEOUT;
        let mut last = Instant::now();
        while last.elapsed() < QUIET && Instant::now() < deadline {
            if self.rt.state.poll_live() {
                self.rt.update(|_, _| {});
                last = Instant::now();
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        self.step();
    }

    fn wait_for(&mut self, key: &str) -> AuditResult {
        self.wait(key, |rt| rt.find(key).is_some())
    }

    fn click(&mut self, key: &str) -> AuditResult {
        self.wait_for(key)?;
        self.rt.click(key);
        self.rt.pointer_leave();
        self.step();
        Ok(())
    }

    /// Opens a title from the poster grid on screen.
    fn open_tile(&mut self, title: &str) -> AuditResult {
        let name = format!("{title} artwork");
        let tile = self
            .rt
            .find_by_role("img", &name)
            .map_err(|error| format!("No single tile for {title:?}: {error:?}"))?;
        let key = tile.key.ok_or("The tile has no key.")?;
        self.click(&key)
    }

    fn key(&mut self, key: Key) {
        self.rt.key(KeyEvent {
            key,
            mods: Mods::default(),
        });
        self.step();
    }

    fn capture(
        &mut self,
        id: &'static str,
        screen: &'static str,
        label: &'static str,
    ) -> AuditResult {
        // Each capture builds a renderer with an empty glyph atlas, while a runtime uploads a glyph
        // only once. Reusing the runtime would drop text that an earlier capture already drew.
        let mut fresh = runtime();
        std::mem::swap(&mut fresh.state, &mut self.rt.state);
        self.rt = fresh;
        for _ in 0..SETTLE_FRAMES {
            self.step();
        }
        let file = format!("{id}.png");
        let path = self.out.join(&file);
        // Checks the PNG header against the requested size.
        let report = render_headless_png(&mut self.rt, WIDTH, HEIGHT, &path)?;
        if report.png_bytes <= 4096 || report.distinct_rgb_samples < 8 {
            return Err(format!(
                "{} looks blank: {} bytes, {} distinct colors.",
                path.display(),
                report.png_bytes,
                report.distinct_rgb_samples
            )
            .into());
        }
        println!(
            "{}  {}x{}  {} bytes",
            path.display(),
            report.width,
            report.height,
            report.png_bytes
        );
        self.shots.push(Shot {
            id,
            screen,
            label,
            file,
        });
        Ok(())
    }
}

fn sign_in(origin: &str) -> AuditResult<Session> {
    let client = Client::new(Some(origin))?;
    let pin = client.pin()?;
    client.approve_local(&pin)?;
    Ok(client
        .poll(&pin)?
        .ok_or("The emulator did not approve the PIN.")?)
}

/// Lists the emulator's two shared servers. All three share one origin and the emulator tells them
/// apart by token, but Desktop checks `/identity` before it sends a server any credential. Both
/// shared servers therefore answer as the first one, and discovery rightly rejects them.
fn add_other_servers(state: &mut DesktopState, catalog: &Catalog) {
    let archive = "multiplex-archive-pms";
    let nas = "multiplex-offline-nas";
    state
        .servers
        .retain(|server| server.machine_id != archive && server.machine_id != nas);
    let libraries = catalog
        .pinned_sources
        .iter()
        .flatten()
        .map(|pin| ServerLibrary {
            source: Arc::new(PinnedSource {
                machine_identifier: archive.into(),
                server_friendly_name: "Multiplex Archive".into(),
                is_full_owned_server: false,
                ..pin.clone()
            }),
            kind: if pin.source_type == "tv" {
                MediaKind::Tv
            } else {
                MediaKind::Movie
            },
        })
        .collect();
    let offline = Error::Status("/library/sections".into(), 503);
    state.servers.extend([
        Server {
            libraries: Libraries::Loaded(libraries),
            ..Server::new("Multiplex Archive", archive)
        },
        Server {
            libraries: Libraries::Failed(offline.to_string()),
            ..Server::new("Unreachable Home NAS (Offline Stress Test)", nas)
        },
    ]);
}

/// A finished download, in the format the app stores beside the video.
fn saved_movie(key: &str, title: &str, offset: u64) -> serde_json::Result<Saved> {
    serde_json::from_value(json!({
        "scope": { "profile": "", "server": "", "origin": "" },
        "key": key,
        "title": title,
        "kind": MediaKind::Movie,
        "file": "",
        "duration": 120_000,
        "offset": offset,
        "pending": false,
        "watched": false,
    }))
}

fn has_player_frame(rt: &Runtime<DesktopState>) -> bool {
    rt.state
        .player
        .as_ref()
        .is_some_and(|(_, tel)| tel.presented_frames > 0)
}

fn audit(origin: &str, out: PathBuf, light: bool) -> AuditResult {
    let mut audit = Audit::new(out, light);
    let client = Client::new(Some(origin))?;

    audit.show(DesktopState::interactive(client.clone()));
    audit.capture("01-connect", "connect", "Connect, before the PIN arrives")?;

    // The worker approves emulator PINs itself, so show the step it reports for a plex.tv PIN.
    let pin = client.pin()?;
    audit
        .rt
        .update(|state, _| state.sign_in = Some(SignIn::Pin(pin.code.clone())));
    audit.wait_for("sign-in-code")?;
    audit.capture("02-pin", "pin", "Link with a plex.tv PIN")?;

    client.approve_local(&pin)?;
    let viewer = client
        .poll(&pin)?
        .ok_or("The emulator did not approve the PIN.")?;
    let catalog = viewer.catalog()?;
    if !catalog
        .shelves
        .iter()
        .flat_map(|shelf| &shelf.items)
        .any(|item| item.key() == LONG_MOVIE_KEY)
    {
        return Err(format!(
            "{origin} is not serving the stress catalog. Restart it with MPX_EMULATE_FIXTURE=stress."
        )
        .into());
    }

    let friend = sign_in(origin)?;
    let room = friend.create(LONG_MOVIE, LONG_MOVIE_KEY, &[viewer.user.id])?;
    let room_id = room.id.clone();
    let result = signed_in_screens(&mut audit, client, &viewer, &catalog, &friend, room);
    // Closes the app's sockets before the room goes away, on success and failure alike.
    let shots = std::mem::take(&mut audit.shots);
    let out = audit.out.clone();
    drop(audit);
    let deleted = friend.delete(&room_id);
    result?;
    deleted?;

    let manifest = out.join("manifest.json");
    std::fs::write(&manifest, serde_json::to_string_pretty(&shots)? + "\n")?;
    println!("{}  {} screens", manifest.display(), shots.len());
    Ok(())
}

fn signed_in_screens(
    audit: &mut Audit,
    client: Client,
    viewer: &Session,
    catalog: &Catalog,
    friend: &Session,
    room: Room,
) -> AuditResult {
    // The emulator names tokens after the account, so the app signs in as the invited viewer.
    let token = format!("local-token-{}", viewer.user.id);
    audit.show(DesktopState::interactive_with_token(client, Some(token)));
    audit.connect()?;
    audit.wait_for("home-room-0")?;
    audit.wait_for("watchlist-2")?;
    audit.wait_for_artwork();
    audit.capture(
        "03-home",
        "home",
        "Home with an active room, Watchlist, and Continue Watching",
    )?;

    audit
        .rt
        .update(|state, _| add_other_servers(state, catalog));
    audit.click("nav-more")?;
    audit.wait_for("sidebar-server-retry-2")?;
    audit.capture(
        "04-sidebar-more",
        "sidebar-more",
        "More, with an offline server to retry",
    )?;

    audit.click("nav-back")?;
    audit.click("nav-pin-1")?;
    audit.wait_for("library-count")?;
    audit.wait_for_artwork();
    audit.capture(
        "05-library-movies",
        "library",
        "Movies library with 1 and 115 character titles",
    )?;

    audit.click("library-pivot-recommended")?;
    audit.wait_for("hub-0")?;
    audit.capture(
        "13-library-recommended",
        "library-recommended",
        "Movies recommendations as poster rails",
    )?;
    audit.click("library-pivot-collections")?;
    audit.wait_for("collection-902")?;
    audit.capture(
        "14-library-collections",
        "library-collections",
        "Movies collections with a long title",
    )?;
    audit.click("library-pivot-playlists")?;
    audit.wait_for("playlist-802")?;
    audit.click("library-pivot-library")?;

    audit.open_tile(LONG_MOVIE)?;
    audit.wait_for("detail-title")?;
    audit.capture(
        "06-detail-movie-long",
        "movie-detail",
        "Partially watched movie with a 115 character title",
    )?;
    audit.click("detail-more")?;
    audit.wait_for("remove-recent")?;
    audit.capture(
        "15-detail-more",
        "movie-detail-more",
        "Less common actions for a movie",
    )?;
    audit.key(Key::Escape);

    audit.click("nav-pin-2")?;
    audit.open_tile(LONG_SHOW)?;
    audit.wait_for("detail-title")?;
    audit.capture("16-detail-show", "show-detail-page", "Show details")?;
    audit.click("episodes")?;
    // The show opens on its seasons. Its only season holds the episodes.
    audit.click("result-0")?;
    audit.wait_for("result-1")?;
    audit.capture(
        "07-detail-show-long",
        "show-detail",
        "Long show title with its episode list",
    )?;
    audit.key(Key::Escape);

    audit.click("nav-pin-1")?;
    audit.open_tile(LONG_MOVIE)?;
    audit.click("detail-play")?;
    audit.wait("solo playback at the resume point", |rt| {
        has_player_frame(rt)
            && rt
                .state
                .player
                .as_ref()
                .is_some_and(|(_, tel)| tel.position_ms >= 65_000)
    })?;
    // Pausing holds the frame and keeps the controls on screen.
    audit.key(Key::Text(" ".into()));
    audit.wait("playback to pause", |rt| rt.state.is_paused())?;
    audit.capture(
        "08-player-solo",
        "player",
        "Solo player with a 115 character title and controls",
    )?;

    audit.click("player-settings")?;
    audit.wait_for("picker")?;
    audit.capture(
        "09-player-settings",
        "player-settings",
        "Player audio, subtitle, and quality settings",
    )?;
    audit.key(Key::Escape);
    audit.key(Key::Escape);
    audit.wait("the player to close", |rt| rt.state.player.is_none())?;

    // A second seat that is present but has not finished buffering.
    let mut peer = Syncplay::connect(friend, room)?;
    let deadline = Instant::now() + TIMEOUT;
    while peer.state.phase == RoomPhase::Connecting {
        peer.poll()?;
        if Instant::now() >= deadline {
            return Err("Timed out connecting the second viewer to the room.".into());
        }
    }
    peer.ready(false)?;
    audit.click("nav-home")?;
    audit.click("home-room-0")?;
    audit.wait("one ready and one buffering seat", |rt| {
        let seats = &rt.state.room.participants;
        has_player_frame(rt)
            && seats.len() == 2
            && seats.iter().all(|seat| seat.is_present)
            && seats.iter().filter(|seat| seat.is_ready).count() == 1
    })?;
    audit.capture(
        "10-room-lobby",
        "room",
        "Watch Together lobby with one ready and one buffering seat",
    )?;
    // Closing the player leaves the room open beside the library.
    audit.click("player-back")?;
    audit.wait_for("transport-expand")?;
    audit.capture(
        "17-room-docked",
        "room-docked",
        "Open room beside Home after closing its player",
    )?;
    audit.click("room-leave")?;
    audit.wait("the room to close", |rt| {
        rt.state.room.room_id.is_empty() && rt.state.player.is_none()
    })?;
    audit.wait_for_artwork();
    let kept = audit.rt.state.shelves.iter().any(|shelf| {
        shelf.shelf_id == "recent" && shelf.items.iter().any(|i| i.key() == LONG_MOVIE_KEY)
    });
    if !kept {
        return Err("Waiting in a lobby removed the movie from Continue Watching.".into());
    }

    // Stress titles stream as HLS, which cannot be saved, so list two finished downloads directly.
    let saved = [
        saved_movie("103", "X", 0)?,
        saved_movie(LONG_MOVIE_KEY, LONG_MOVIE, 65_000)?,
    ];
    audit
        .rt
        .update(|state, _| state.downloads.rows.extend(saved));
    audit.key(Key::Text("d".into()));
    audit.wait_for("picker")?;
    audit.capture(
        "11-downloads",
        "downloads",
        "Downloads with 1 and 115 character titles",
    )?;
    audit.key(Key::Escape);

    audit.click("nav-home")?;
    audit.wait_for("watchlist-2")?;
    audit.rt.update(|state, _| state.light_mode = true);
    audit.wait_for_artwork();
    audit.capture("12-home-light", "home-light", "Home in light mode")
}

/// Reruns this binary with a throwaway home, so the app never reads or writes the real downloads
/// folder, and without audio devices, so playback is silent.
fn run_isolated() -> AuditResult {
    let home = tempfile::tempdir()?;
    let cache = std::env::var_os("XDG_CACHE_HOME")
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("HOME").map(|home| PathBuf::from(home).join(".cache")));
    let mut command = Command::new(std::env::current_exe()?);
    command
        .args(std::env::args_os().skip(1))
        .env("HOME", home.path())
        .env("XDG_CONFIG_HOME", home.path())
        .env(
            "GST_PLUGIN_FEATURE_RANK",
            "pipewiresink:NONE,pulsesink:NONE,alsasink:NONE,jackaudiosink:NONE,openalsink:NONE,osssink:NONE,oss4sink:NONE",
        )
        .env(ISOLATED, "1");
    if let Some(cache) = cache {
        command.env("XDG_CACHE_HOME", cache);
    }
    let status = command.status()?;
    if status.success() {
        Ok(())
    } else {
        Err(format!("The audit did not finish: {status}.").into())
    }
}

fn main() -> AuditResult {
    let mut out = None;
    let mut emulator = None;
    let mut light = false;
    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "--emulator" => emulator = Some(args.next().ok_or("--emulator requires a URL.")?),
            "--out" => out = Some(args.next().ok_or("--out requires a directory.")?.into()),
            "--light" => light = true,
            _ if !arg.starts_with("--") && out.is_none() => out = Some(PathBuf::from(arg)),
            _ => return Err(format!("Unexpected argument {arg:?}.").into()),
        }
    }
    let out = out.ok_or("Usage: ui_audit --out <dir> [--emulator <url>] [--light]")?;
    if std::env::var_os(ISOLATED).is_none() {
        return run_isolated();
    }
    std::fs::create_dir_all(&out)?;
    match emulator {
        Some(origin) => audit(&origin, out, light),
        None => {
            let emulator = Emulator::start()?;
            audit(&emulator.origin, out, light)
        }
    }
}
