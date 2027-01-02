//! Captures every major Desktop screen at 1440x900 against the emulator's stress catalog.
//!
//! ```sh
//! cargo run -p mpx-desktop --example ui_audit -- --out <dir> [--emulator <url>] [--light]
//! ```
//!
//! Screens keep the names of the v1 Web captures they are compared with, without the `d-` prefix
//! on those only Desktop has. `--light` captures every screen in light mode. Without it, only
//! `d-home-light.png` and `d-movie-light.png` are.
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
    net::{Client, Error, PinnedSource, Session},
    servers::{Libraries, Server, ServerLibrary},
    state::{Browser, DesktopState, Load, RoomPhase, SignIn},
    syncplay_ws::Syncplay,
    themes::Scheme,
};
use mpx_protocol::MediaKind;
use rune::{Key, KeyEvent, Mods, Runtime};
use serde::Serialize;
use serde_json::json;

type AuditResult<T = ()> = Result<T, Box<dyn std::error::Error>>;

const WIDTH: u32 = 1440;
const HEIGHT: u32 = 900;
/// Height of the captures that show a whole page.
const FULL_HEIGHT: u32 = 2400;
const FRAME: f64 = 1.0 / 60.0;
/// Virtual frames that let hover, spring, and layout motion land before a capture.
const SETTLE_FRAMES: usize = 45;
/// Clears the round Play button in the middle of a tile.
const PLAY_BUTTON: f32 = 48.0;
const TIMEOUT: Duration = Duration::from_secs(10);
/// How long the app must go without an update before its artwork counts as loaded.
const QUIET: Duration = Duration::from_millis(250);
const ISOLATED: &str = "MPX_UI_AUDIT_ISOLATED";

const LONG_MOVIE: &str = "The Extremely Long Unbroken Subtitle And Cinema Title That Stress Tests Truncation Across Cards Headers And Players";
const LONG_MOVIE_KEY: &str = "104";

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

fn runtime(height: u32) -> Runtime<DesktopState> {
    headless_runtime((WIDTH as f32, height as f32), 1.0)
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
            rt: runtime(HEIGHT),
            out,
            light,
            shots: vec![],
        }
    }

    /// Replaces the app state without starting its network worker.
    fn show(&mut self, mut state: DesktopState) {
        state.set_scheme(if self.light {
            Scheme::Light
        } else {
            Scheme::Dark
        });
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
                let keys: Vec<_> = self
                    .rt
                    .elements()
                    .into_iter()
                    .filter_map(|e| e.key)
                    .collect();
                return Err(format!(
                    "Timed out waiting for {what}. App status: {:?}. On screen: {}",
                    self.rt.state.status,
                    keys.join(" ")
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
        self.open(&key)
    }

    /// Presses a tile below its Play button, which plays the title instead of opening it.
    fn open(&mut self, key: &str) -> AuditResult {
        self.wait_for(key)?;
        let (x, y) = self.rt.find(key).ok_or("The tile left the screen.")?;
        self.rt.pointer_move(x, y + PLAY_BUTTON);
        self.rt.pointer_down(x, y + PLAY_BUTTON);
        self.rt.pointer_up(x, y + PLAY_BUTTON);
        self.rt.pointer_leave();
        self.step();
        Ok(())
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
        self.capture_at(id, screen, label, HEIGHT, None)
    }

    /// Captures with the pointer resting at `pointer`.
    fn hover(
        &mut self,
        id: &'static str,
        screen: &'static str,
        label: &'static str,
        pointer: (f32, f32),
    ) -> AuditResult {
        self.capture_at(id, screen, label, HEIGHT, Some(pointer))
    }

    /// Captures a window tall enough for the whole page, then returns to the usual size.
    fn capture_full(
        &mut self,
        id: &'static str,
        screen: &'static str,
        label: &'static str,
    ) -> AuditResult {
        let mut tall = runtime(FULL_HEIGHT);
        std::mem::swap(&mut tall.state, &mut self.rt.state);
        self.rt = tall;
        self.step();
        self.wait_for_artwork();
        self.capture_at(id, screen, label, FULL_HEIGHT, None)?;
        let mut usual = runtime(HEIGHT);
        std::mem::swap(&mut usual.state, &mut self.rt.state);
        self.rt = usual;
        self.step();
        Ok(())
    }

    fn capture_at(
        &mut self,
        id: &'static str,
        screen: &'static str,
        label: &'static str,
        height: u32,
        pointer: Option<(f32, f32)>,
    ) -> AuditResult {
        // Each capture builds a renderer with an empty glyph atlas, while a runtime uploads a glyph
        // only once. Reusing the runtime would drop text that an earlier capture already drew.
        let mut fresh = runtime(height);
        std::mem::swap(&mut fresh.state, &mut self.rt.state);
        self.rt = fresh;
        if let Some((x, y)) = pointer {
            self.step();
            self.rt.pointer_move(x, y);
        }
        for _ in 0..SETTLE_FRAMES {
            self.step();
        }
        let file = format!("{id}.png");
        let path = self.out.join(&file);
        // Checks the PNG header against the requested size.
        let report = render_headless_png(&mut self.rt, WIDTH, height, &path)?;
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

    let mut idle = DesktopState::interactive(client.clone());
    idle.sign_in = Some(SignIn::Welcome);
    audit.show(idle);
    audit.capture("d-login", "login", "Sign in")?;

    // The worker approves emulator PINs itself, so show the step that waits for a person.
    audit.rt.update(|state, _| {
        state.sign_in = Some(SignIn::InBrowser {
            address: "https://app.plex.tv/auth".into(),
            browser: Browser::Opened,
        });
    });
    audit.wait_for("sign-in-open")?;
    audit.capture("pin", "pin", "Finish signing in on Plex")?;

    let pin = client.pin()?;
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
    let mut rooms = vec![];
    let result = signed_in_screens(&mut audit, client, &viewer, &catalog, &friend, &mut rooms);
    // Closes the app's sockets before the rooms go away, on success and failure alike.
    let shots = std::mem::take(&mut audit.shots);
    let out = audit.out.clone();
    drop(audit);
    for room in &rooms {
        if let Err(error) = friend.leave(room) {
            eprintln!("Could not delete the audit's room {room}: {error}");
        }
    }
    result?;

    let manifest = out.join("manifest.json");
    std::fs::write(&manifest, serde_json::to_string_pretty(&shots)? + "\n")?;
    println!("{}  {} screens", manifest.display(), shots.len());
    Ok(())
}

impl Audit {
    /// Waits for the open title to arrive in full, with its artwork.
    fn wait_for_item(&mut self) -> AuditResult {
        self.wait("the title to load", |rt| {
            rt.state
                .open_item()
                .is_some_and(|view| view.load == Load::Ready)
        })?;
        self.wait_for_artwork();
        Ok(())
    }

    /// Opens a title's page from the poster grid on screen.
    fn open_title(&mut self, title: &str) -> AuditResult {
        self.wait(title, |rt| {
            rt.find_by_role("img", &format!("{title} artwork")).is_ok()
        })?;
        self.open_tile(title)?;
        self.wait_for_item()
    }

    fn open_menu(&mut self, key: &str) -> AuditResult {
        self.click(key)?;
        self.wait_for("menu")
    }

    fn close_menu(&mut self) {
        self.key(Key::Escape);
    }
}

fn signed_in_screens(
    audit: &mut Audit,
    client: Client,
    viewer: &Session,
    catalog: &Catalog,
    friend: &Session,
    rooms: &mut Vec<String>,
) -> AuditResult {
    // The emulator names tokens after the account, so the app signs in as the invited viewer.
    let token = format!("local-token-{}", viewer.user.id);
    audit.show(DesktopState::interactive_with_token(client, Some(token)));
    audit.connect()?;
    audit.wait_for("nav-home")?;
    audit.wait_for("hub-0")?;
    audit.wait_for("nav-live-tv")?;
    audit.wait_for_artwork();
    audit.capture("d-home", "home", "Home")?;
    audit.capture_full("d-home-full", "home-full", "Home, whole page")?;

    home_and_sidebar(audit, viewer, catalog, friend, rooms)?;
    libraries(audit)?;
    titles(audit)?;
    search_and_settings(audit)?;
    up_next(audit)?;
    player(audit)?;
    watch_together(audit, viewer, friend, rooms)?;

    // Stress titles stream as HLS, which cannot be saved, so list two finished downloads directly.
    let saved = [
        saved_movie("103", "X", 0)?,
        saved_movie(LONG_MOVIE_KEY, LONG_MOVIE, 65_000)?,
    ];
    audit
        .rt
        .update(|state, _| state.downloads.rows.extend(saved));
    audit.click("sidebar-downloads")?;
    audit.wait_for("download-1")?;
    audit.capture(
        "downloads",
        "downloads",
        "Downloads with 1 and 115 character titles",
    )?;

    audit.rt.update(|state, _| state.set_scheme(Scheme::Light));
    audit.click("nav-home")?;
    audit.wait_for("hub-0")?;
    audit.wait_for_artwork();
    audit.capture("d-home-light", "home-light", "Home in light mode")?;
    audit.click("nav-pin-1")?;
    audit.click("library-pivot-library")?;
    audit.open_title("First Light")?;
    audit.capture("d-movie-light", "movie-light", "Movie in light mode")
}

fn home_and_sidebar(
    audit: &mut Audit,
    viewer: &Session,
    catalog: &Catalog,
    friend: &Session,
    rooms: &mut Vec<String>,
) -> AuditResult {
    let (x, y) = audit.rt.find("tile-0-0").ok_or("Home has no tiles.")?;
    audit.rt.pointer_move(x, y);
    audit.hover("d-card-hover", "card-hover", "Hovered card", (x, y))?;
    audit.rt.pointer_leave();
    audit.open_menu("tile-0-0-more")?;
    audit.capture("d-card-menu", "card-menu", "Card menu")?;
    audit.close_menu();

    audit.open_menu("user-menu")?;
    audit.capture("d-user-menu", "user-menu", "Account menu")?;
    audit.close_menu();
    let locked = audit.rt.state.profiles().iter().find(|p| p.protected);
    let locked = locked.map(|p| format!("profile-{}", p.uuid));
    audit.open_menu("user-menu")?;
    audit.click("menu-profiles")?;
    audit.click(&locked.ok_or("No protected profile to switch to.")?)?;
    audit.wait_for("dialog")?;
    audit.capture("profile-pin", "profile-pin", "A protected profile's PIN")?;
    audit.close_menu();
    audit.open_menu("sidebar-options-1")?;
    audit.capture("d-pin-menu", "pin-menu", "Sidebar library menu")?;
    audit.close_menu();

    audit
        .rt
        .update(|state, _| add_other_servers(state, catalog));
    audit.click("nav-more")?;
    audit.wait_for("sidebar-server-retry-2")?;
    audit.capture(
        "d-sidebar-more",
        "sidebar-more",
        "More, with an offline server to retry",
    )?;
    audit.click("nav-back")?;

    audit.click("hub-open-0")?;
    audit.wait_for("poster-grid")?;
    audit.wait_for_artwork();
    audit.capture("d-hub", "hub", "A hub's full grid")?;

    let room = friend.create(LONG_MOVIE, LONG_MOVIE_KEY, &[viewer.user.id])?;
    rooms.push(room.id.clone());
    audit.click("nav-home")?;
    audit.wait_for("home-room-0")?;
    // It leads Home from the next time that Home is opened.
    audit.click("nav-home")?;
    audit.wait_for_artwork();
    audit.capture(
        "d-together-home",
        "together-home",
        "Home with a room to join",
    )
}

fn libraries(audit: &mut Audit) -> AuditResult {
    audit.click("nav-pin-1")?;
    for (pivot, ready, id, screen) in [
        (
            "recommended",
            "hub-0",
            "d-lib-recommended",
            "library-recommended",
        ),
        ("library", "poster-grid", "d-lib-library", "library"),
        (
            "collections",
            "poster-grid",
            "d-lib-collections",
            "library-collections",
        ),
        (
            "playlists",
            "poster-grid",
            "d-lib-playlists",
            "library-playlists",
        ),
        (
            "categories",
            "category-0",
            "d-lib-categories",
            "library-categories",
        ),
    ] {
        audit.click(&format!("library-pivot-{pivot}"))?;
        audit.wait_for(ready)?;
        audit.wait_for_artwork();
        audit.capture(id, screen, screen)?;
    }
    audit.click("library-pivot-library")?;
    audit.open_menu("library-filter")?;
    audit.capture("d-lib-filter-menu", "library-filter-menu", "Filter menu")?;
    audit.click("filter-list-0")?;
    audit.wait_for("filter-value-1")?;
    audit.capture("library-filter-values", "library-filter-values", "Genres")?;
    audit.close_menu();
    audit.open_menu("library-sort")?;
    audit.capture("d-lib-sort-menu", "library-sort-menu", "Sort menu")?;
    audit.close_menu();

    audit.click("library-pivot-playlists")?;
    audit.click("playlist-801")?;
    audit.wait_for("playlist-item-0")?;
    audit.wait_for_artwork();
    audit.capture("d-playlist", "playlist", "Playlist")?;

    audit.click("nav-pin-2")?;
    audit.click("library-pivot-library")?;
    audit.wait_for("poster-grid")?;
    audit.wait_for_artwork();
    audit.capture("d-lib-tv", "library-tv", "TV library")?;

    audit.click("nav-more")?;
    audit.click("nav-more-shelf-3")?;
    audit.wait_for("guide-grid")?;
    audit.wait_for_artwork();
    audit.capture("d-live-tv", "live-tv", "Live TV guide")?;
    audit.click("nav-back")
}

fn titles(audit: &mut Audit) -> AuditResult {
    audit.click("nav-pin-1")?;
    audit.click("library-pivot-library")?;
    audit.open_title("First Light")?;
    audit.capture("d-movie", "movie", "Movie")?;
    audit.capture_full("d-movie-full", "movie-full", "Movie, whole page")?;
    audit.open_menu("details-more")?;
    audit.capture("d-movie-more", "movie-more", "Everything a movie offers")?;
    audit.click("menu-get-info")?;
    audit.wait_for("dialog")?;
    audit.capture("d-movie-info", "movie-info", "Media Info")?;
    audit.close_menu();
    audit.open_menu("details-more")?;
    audit.click("menu-add-to-playlist")?;
    audit.wait_for("playlist-choices")?;
    audit.capture("d-movie-playlist", "movie-playlist", "Add to Playlist")?;
    audit.close_menu();

    audit.click("nav-pin-1")?;
    audit.open_title(LONG_MOVIE)?;
    audit.capture(
        "movie-long",
        "movie-long",
        "Movie with a 115 character title",
    )?;

    audit.click("nav-pin-2")?;
    audit.click("library-pivot-library")?;
    audit.open_title("Orbital")?;
    audit.wait_for("tile-0-1")?;
    audit.capture("d-show", "show", "Show with its seasons")?;
    audit.capture_full(
        "d-show-full",
        "show-full",
        "Show with its seasons, whole page",
    )?;
    audit.open("tile-0-0")?;
    audit.wait_for_item()?;
    audit.wait_for("episodes")?;
    audit.capture("d-season", "season", "Season with its episodes")?;
    audit.open("tile-0-0")?;
    audit.wait_for_item()?;
    audit.capture("d-episode", "episode", "Episode")
}

fn search_and_settings(audit: &mut Audit) -> AuditResult {
    audit.click("nav-home")?;
    audit.wait_for("hub-0")?;
    audit.click("search")?;
    audit.capture("d-search-empty", "search-empty", "Search palette")?;
    audit.rt.update(|state, _| state.search_for("light"));
    audit.wait("search results", |rt| rt.find("search-row-1").is_some())?;
    audit.wait_for_artwork();
    audit.capture("d-search-results", "search-results", "Search results")?;
    audit.close_menu();

    audit.open_menu("user-menu")?;
    audit.click("menu-settings")?;
    audit.capture("d-settings", "settings", "Appearance settings")?;
    audit.capture_full(
        "d-settings-full",
        "settings-full",
        "Appearance settings, whole page",
    )?;
    audit.click("settings-playback")?;
    audit.capture(
        "d-settings-playback",
        "settings-playback",
        "Playback settings",
    )?;
    audit.click("playback-audio")?;
    audit.wait_for("menu")?;
    audit.capture(
        "settings-languages",
        "settings-languages",
        "Languages to prefer",
    )?;
    audit.close_menu();
    audit.click("settings-account")?;
    audit.capture("settings-account", "settings-account", "Account settings")?;
    audit.click("settings-appearance")?;
    audit.click("add-theme")?;
    audit.wait_for("dialog")?;
    audit.capture("settings-add-theme", "settings-add-theme", "Add theme")?;
    audit.close_menu();
    let ocean = "swatch-builtin:ocean:";
    let side = if audit.light { "light" } else { "dark" };
    audit.click(&format!("{ocean}{side}"))?;
    audit.capture("settings-ocean", "settings-ocean", "The Ocean theme")?;
    audit.click(&format!("swatch-{side}"))?;
    audit.click("settings-back")
}

fn player(audit: &mut Audit) -> AuditResult {
    audit.click("nav-pin-1")?;
    audit.click("library-pivot-library")?;
    audit.open_title("First Light")?;
    audit.click("details-play")?;
    audit.wait("solo playback", |rt| {
        has_player_frame(rt)
            && rt
                .state
                .player
                .as_ref()
                .is_some_and(|(_, tel)| tel.duration_ms > 0)
    })?;
    // Pausing holds the frame and keeps the controls on screen.
    audit.key(Key::Text(" ".into()));
    audit.wait("playback to pause", |rt| rt.state.is_paused())?;
    audit.capture("d-player", "player", "Player with its controls")?;
    audit.open_menu("player-settings")?;
    audit.capture("d-player-settings", "player-settings", "Player settings")?;
    audit.click("setting-subtitles")?;
    audit.wait_for("sub-off")?;
    audit.capture("player-subtitles", "player-subtitles", "Subtitle choices")?;
    audit.key(Key::Escape);
    audit.key(Key::Escape);
    audit.key(Key::Escape);
    audit.wait("the player to close", |rt| rt.state.player.is_none())
}

fn up_next(audit: &mut Audit) -> AuditResult {
    audit.click("nav-pin-2")?;
    audit.click("library-pivot-library")?;
    audit.open_title("Orbital")?;
    audit.wait_for("tile-0-1")?;
    audit.open("tile-0-0")?;
    audit.wait_for_item()?;
    audit.wait_for("episodes")?;
    audit.click("tile-0-0-play")?;
    audit.wait("the episode to play", |rt| {
        has_player_frame(rt)
            && rt
                .state
                .player
                .as_ref()
                .is_some_and(|(_, tel)| tel.duration_ms > 0)
    })?;
    // Paused, the countdown holds instead of moving on to the next episode.
    audit.key(Key::Text(" ".into()));
    audit.wait("playback to pause", |rt| rt.state.is_paused())?;
    audit.rt.update(|state, _| state.seek_relative_ms(103_000));
    audit.wait_for("up-next")?;
    audit.capture("up-next", "up-next", "The next episode counting down")?;
    audit.key(Key::Escape);
    audit.wait("the player to close", |rt| rt.state.player.is_none())
}

fn watch_together(
    audit: &mut Audit,
    viewer: &Session,
    friend: &Session,
    rooms: &mut Vec<String>,
) -> AuditResult {
    audit.click("details-watch-together")?;
    audit.wait_for("friends-list")?;
    audit.wait_for_artwork();
    audit.capture("d-invite", "invite", "Friends to invite")?;
    let friends: Vec<String> = audit
        .rt
        .elements()
        .into_iter()
        .filter_map(|element| element.key)
        .filter(|key| {
            key.strip_prefix("friend-")
                .is_some_and(|id| id.bytes().all(|b| b.is_ascii_digit()))
        })
        .take(2)
        .collect();
    for key in &friends {
        audit.click(key)?;
    }
    audit.capture("invite-selected", "invite-selected", "Two friends chosen")?;
    audit.click("friends-confirm")?;
    audit.wait_for("lobby-hero")?;
    audit.wait("everyone invited", |rt| {
        rt.state.room.participants.len() == friends.len() + 1
            && rt.state.room.phase == RoomPhase::Lobby
    })?;
    audit.wait_for_artwork();
    audit.capture("d-lobby", "lobby", "Lobby with two people invited")?;
    audit.click("room-leave")?;
    audit.wait("the lobby to close", |rt| rt.state.room.room_id.is_empty())?;

    // A second seat, so the room can start and then be left open behind the library.
    for room in rooms.drain(..) {
        friend.leave(&room)?;
    }
    let room = friend.create("First Light", "101", &[viewer.user.id])?;
    rooms.push(room.id.clone());
    let mut peer = Syncplay::connect(friend, room)?;
    let deadline = Instant::now() + TIMEOUT;
    while peer.state.phase == RoomPhase::Connecting {
        peer.poll()?;
        if Instant::now() >= deadline {
            return Err("Timed out connecting the second viewer to the room.".into());
        }
    }
    peer.ready(true)?;
    audit.click("nav-home")?;
    audit.wait(
        "the new room",
        |rt| matches!(rt.state.rooms(), [room] if room.title == "First Light"),
    )?;
    audit.click("home-room-0")?;
    audit.wait_for("lobby-hero")?;
    audit.click("nav-home")?;
    audit.wait_for("transport-expand")?;
    audit.wait_for_artwork();
    audit.capture(
        "room-docked",
        "room-docked",
        "Home while a room waits in its lobby",
    )?;
    audit.click("transport-expand")?;
    // Somebody starts, which opens the player for them all.
    let until = |audit: &mut Audit,
                 peer: &mut Syncplay,
                 what: &str,
                 ready: fn(&Runtime<DesktopState>) -> bool|
     -> AuditResult {
        let deadline = Instant::now() + TIMEOUT;
        while !ready(&audit.rt) {
            peer.poll()?;
            audit.step();
            if Instant::now() >= deadline {
                let room = &audit.rt.state.room;
                return Err(format!(
                    "Timed out waiting for {what}: {:?}, {:?}, {:?}",
                    room.phase,
                    room.participants
                        .iter()
                        .map(|p| (&p.display_name, p.is_present, p.is_ready))
                        .collect::<Vec<_>>(),
                    audit.rt.state.status
                )
                .into());
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        Ok(())
    };
    until(audit, &mut peer, "everyone to arrive", |rt| {
        let room = &rt.state.room;
        room.phase == RoomPhase::Lobby
            && room.participants.iter().all(|p| p.is_present && p.is_ready)
    })?;
    peer.control(5_000, Some(false))?;
    until(audit, &mut peer, "the room to start", |rt| {
        rt.find("player-top-bar").is_some() && has_player_frame(rt)
    })?;
    audit.open_menu("transport-toggle-room")?;
    audit.capture(
        "player-room",
        "player-room",
        "Who is watching, over the video",
    )?;
    audit.click("room-leave")?;
    audit.wait("the room to close", |rt| {
        rt.state.room.room_id.is_empty() && rt.state.player.is_none()
    })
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
