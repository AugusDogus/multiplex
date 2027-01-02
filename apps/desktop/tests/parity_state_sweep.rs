//! Exercise the same Rune app, formatter and wire code as the desktop binary.
mod support;

use mpx_desktop::{
    build_app_spec,
    catalog::Catalog,
    net::{Client, Profile, Room, User},
    playback::PlaybackBackend,
    state::{
        Browser, DesktopState, LibraryPivot, RoomPhase, Screen, SettingsPage, SignIn,
        WatchTogetherState,
    },
    syncplay_ws::Frames,
    view::{episode_code, format_minutes, item_count, remaining_time},
};
use mpx_protocol::MediaKind;
use rune::{
    Key,
    tooling::headless::{app::HeadlessApp, windows::HostedWindow},
};
use serde::Deserialize;
use serde_json::{Value, json};
use std::net::TcpListener;

type TestResult<T = ()> = Result<T, Box<dyn std::error::Error + Send + Sync>>;

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Contract {
    formatting: Formatting,
    syncplay_wire: Wire,
    banned_live_ui_strings: Vec<String>,
    screens: Screens,
}

#[derive(Deserialize)]
struct Screens {
    desktop: Vec<String>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Wire {
    live_allowed_top_level_keys: Vec<String>,
    live_banned_top_level_keys: Vec<String>,
    live_banned_state_fields: Vec<String>,
    live_required_post_hello_frames: Vec<String>,
}

#[derive(Deserialize)]
#[serde(rename_all = "camelCase", deny_unknown_fields)]
struct Formatting {
    episode_code: Vec<Episode>,
    duration: Vec<Duration>,
    remaining_time: Vec<Remaining>,
    item_count: Vec<Count>,
}
#[derive(Deserialize)]
struct Episode {
    season: u32,
    episode: u32,
    expected: String,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Duration {
    duration_ms: u64,
    expected: String,
}
#[derive(Deserialize)]
#[serde(rename_all = "camelCase")]
struct Remaining {
    duration_ms: u64,
    view_offset_ms: u64,
    expected: String,
}
#[derive(Deserialize)]
struct Count {
    count: usize,
    expected: String,
}

fn contract() -> serde_json::Result<Contract> {
    serde_json::from_str(include_str!(
        "../../../spec/conformance/parity.contract.json"
    ))
}

#[test]
fn every_formatting_vector() -> TestResult {
    let vectors = contract()?.formatting;
    for v in vectors.episode_code {
        assert_eq!(episode_code(v.season, v.episode), v.expected);
    }
    for v in vectors.duration {
        assert_eq!(format_minutes(v.duration_ms), v.expected);
    }
    for v in vectors.remaining_time {
        assert_eq!(remaining_time(v.duration_ms, v.view_offset_ms), v.expected);
    }
    for v in vectors.item_count {
        assert_eq!(item_count(v.count), v.expected);
    }
    Ok(())
}

#[test]
fn live_syncplay_frames() -> TestResult {
    let wire = contract()?.syncplay_wire;
    let source = "server://home/com.plexapp.plugins.library/library/metadata/101";
    for host in ["syncplay.plex.tv", "pop-atl00.syncplay.plex.services"] {
        let builder = Frames::for_host(host);
        let post = builder.after_hello(source, 5000);
        assert!(
            post.iter()
                .all(|frame| frame.pointer("/Set/ready").is_none())
        );
        for required in &wire.live_required_post_hello_frames {
            let path = format!("/{}", required.replace('.', "/"));
            assert!(
                post.iter().any(|frame| frame.pointer(&path).is_some()),
                "{required}"
            );
        }
        let name = post
            .iter()
            .find_map(|f| f.pointer("/Set/file/name").and_then(Value::as_str))
            .ok_or("missing file name")?;
        assert_eq!(
            serde_json::from_str::<Value>(name)?,
            json!({"ads":{"playing":false},"uri":source})
        );
        assert!(builder.pong(json!(42)).is_none());
        let frames = [
            builder.hello("movie-night", 11, "desktop"),
            builder.ready(false),
            builder.control(2, 25000, true, false, 5000),
            builder.control(3, 25000, false, false, 5000),
            builder.control(4, 71000, false, true, 5000),
            builder.acknowledge(71., false, 4, json!({}), 5000)?,
        ];
        for frame in frames.into_iter().chain(post) {
            let obj = frame.as_object().ok_or("non-object frame")?;
            assert_eq!(obj.len(), 1);
            for key in obj.keys() {
                assert!(wire.live_allowed_top_level_keys.contains(key), "{frame}");
                assert!(!wire.live_banned_top_level_keys.contains(key), "{frame}");
            }
            for field in &wire.live_banned_state_fields {
                assert!(frame["State"].get(field).is_none(), "{frame}");
            }
        }
    }
    Ok(())
}

fn fixture() -> TestResult<(Catalog, Vec<Room>)> {
    let listener = TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server = std::thread::spawn(move || support::serve(listener));
    let session = Client::new(Some(&origin))?.connect_with_token("account")?;
    let mut catalog = session.catalog()?;
    let rooms = session.rooms()?;
    session.leave("room-1")?;
    server.join().map_err(|_| "scripted PMS panicked")??;
    // Keep the full grid small enough to render every tab in every run.
    for shelf in &mut catalog.shelves {
        shelf.items.truncate(3);
    }
    catalog.shows.truncate(3);
    Ok((catalog, rooms))
}

fn live(catalog: &Catalog) -> TestResult<DesktopState> {
    let mut state = DesktopState::interactive(Client::new(None)?);
    state.hydrate(catalog.clone(), WatchTogetherState::empty("desktop", &[]));
    Ok(state)
}

fn active_room(room: &Room) -> WatchTogetherState {
    let mut active = WatchTogetherState::empty("desktop", &room.users);
    active.room_id.clone_from(&room.id);
    active.room_title.clone_from(&room.title);
    active.local_user_id = room.users[0].id;
    active.phase = RoomPhase::Lobby;
    for seat in &mut active.participants {
        seat.is_ready = true;
        seat.is_present = true;
        active
            .lobby
            .set_presence(seat.plex_user_id, true, active.clock_ms);
    }
    active
}

fn sweep(state: DesktopState, screen: &str, expected: &[&str], banned: &[String]) -> TestResult {
    assert!(state.is_live());
    let mut spec = build_app_spec();
    // Freeze worker I/O and the chrome timer while rendering each supplied snapshot.
    spec.setup = None;
    spec.poll = None;
    let mut window = HostedWindow::from_app(
        screen.into(),
        spec.with_state(state),
        Default::default(),
        None,
        false,
        &Default::default(),
        true,
        false,
        1.,
        true,
        Default::default(),
    )
    .map_err(|e| format!("building {screen}: {e:?}"))?;
    let app: &mut dyn HeadlessApp = window.app.as_mut();
    app.frame(0.);
    app.settle_layout_passes(4);
    // Rune returns the flattened element tree, including descendants of labeled controls.
    let nodes = app.rt().elements();
    assert!(!nodes.is_empty(), "{screen}");
    let strings: Vec<_> = nodes
        .into_iter()
        .flat_map(|node| {
            [node.text, node.label, node.accessible_name]
                .into_iter()
                .flatten()
        })
        .collect();
    assert!(!strings.is_empty(), "{screen}");
    for phrase in banned {
        assert!(
            !strings.iter().any(|s| s.contains(phrase)),
            "{screen} rendered {phrase}"
        );
    }
    for key in expected {
        assert!(
            strings.iter().any(|s| s.contains(key)),
            "{screen} missing {key}: {strings:?}"
        );
    }
    Ok(())
}

#[test]
fn every_desktop_screen_and_library_tab() -> TestResult {
    let mut contract = contract()?;
    contract.banned_live_ui_strings.extend(
        [
            "I'm ready",
            "Not ready",
            "Toggle ready in a room",
            "Y  Ready",
        ]
        .map(String::from),
    );
    let (catalog, mut rooms) = fixture()?;
    let room = rooms.pop().ok_or("missing room")?;
    for screen in &contract.screens.desktop {
        let check =
            |state, labels: &[&str]| sweep(state, screen, labels, &contract.banned_live_ui_strings);
        let mut state = live(&catalog)?;
        let expected: &[&str] = match screen.as_str() {
            "pin-auth" => {
                state = DesktopState::interactive(Client::new(None)?);
                state.sign_in = Some(SignIn::InBrowser {
                    address: "https://app.plex.tv/auth".into(),
                    browser: Browser::Opened,
                });
                &[
                    "Sign in with your Plex account",
                    "Waiting for Plex sign-in",
                    "Copy Link",
                    "Cancel",
                ]
            }
            "home" => {
                state.show_invitations(vec![serde_json::from_value(
                    json!({"id":"room-2","title":"Evening screening"}),
                )?]);
                &[
                    "Watch Together",
                    "Evening screening",
                    "Recently Added Movies",
                    "First Light",
                    "Search",
                ]
            }
            "library" => {
                let tabs = state.library_shelves();
                assert_eq!(tabs.len(), 5);
                assert_eq!(state.pinned_shelves(), tabs[..2]);
                for (index, item) in tabs.into_iter().zip([
                    "First Light",
                    "Series 120",
                    "Track",
                    "Watch TV, channel 301",
                    "Photo",
                ]) {
                    let mut library = live(&catalog)?;
                    library.open_library(Some(index));
                    library.library_pivot = LibraryPivot::Library;
                    let mut labels = vec![&*catalog.shelves[index].title, item];
                    if index == 2 {
                        labels.push("Programs by channel and hour");
                    } else {
                        labels.extend(LibraryPivot::ALL.map(LibraryPivot::label));
                    }
                    check(library, &labels)?;
                }
                state.open_downloads();
                &["Downloads", "No saved videos"]
            }
            "rooms-empty" => {
                state.open_rooms();
                state.show_invitations(vec![]);
                &["No active rooms", "Refresh rooms", "Join with a link"]
            }
            "rooms-list" => {
                state.open_rooms();
                state.show_invitations(vec![serde_json::from_value(
                    json!({"id":"room-2","title":"Evening screening"}),
                )?]);
                &["Evening screening", "Join"]
            }
            "rooms-active" => {
                for (phase, drift, label) in [
                    (RoomPhase::Offline, 0, "Not connected"),
                    (RoomPhase::Connecting, 0, "Connecting to the room"),
                    (RoomPhase::Reconnecting, 0, "Reconnecting to the room"),
                    (RoomPhase::Started, 240, "Watching now"),
                ] {
                    let mut variant = live(&catalog)?;
                    variant.room = active_room(&room);
                    variant.room.phase = phase;
                    if phase == RoomPhase::Started {
                        variant.room.syncplay = mpx_core_rs::SyncplayMachine::new(
                            "desktop",
                            10,
                            false,
                            15000,
                            3000,
                            Default::default(),
                        );
                    }
                    variant.room.last_drift_ms = drift;
                    variant.open_rooms();
                    check(variant, &[label])?;
                }
                state.room = active_room(&room);
                state.room.participants[1].is_present = false;
                assert!(!state.handle_key(&Key::Text("y".into())));
                state.open_rooms();
                &[
                    "Desktop test",
                    "has not joined yet. You can start without them.",
                    "Participants",
                    "2 invited",
                    "Ready",
                    "Invited",
                    "Start",
                    "Invite",
                    "Copy Room Link",
                    "Leave",
                ]
            }
            "detail-movie" => {
                state.select_tile(0, 0);
                &["First Light", "Movie", "Share", "More actions"]
            }
            "detail-show" => {
                state.select_tile(1, 0);
                &["Series 120", "TV Show", "Mark Watched"]
            }
            "player-solo" | "player-room" | "player-offline" | "settings" => {
                let player = ("First Light".into(), state.video.telemetry());
                state.show_transport_overlay = true;
                state.player = Some(player.clone());
                match screen.as_str() {
                    "player-room" => {
                        state.room = active_room(&room);
                        state.room.phase = RoomPhase::Started;
                        state.toggle_room_panel();
                        &[
                            "First Light",
                            "Watch Together",
                            "Invite",
                            "Leave",
                            "Watching",
                        ]
                    }
                    "player-offline" => {
                        state.hydrate_offline_player(player.0, player.1);
                        &["First Light", "Playback settings"]
                    }
                    "settings" => {
                        state.handle_key(&Key::Text("s".into()));
                        &[
                            "Quality",
                            "Playback Speed",
                            "Audio Stream",
                            "Subtitles",
                            "Auto Play",
                        ]
                    }
                    _ => {
                        for kind in [MediaKind::Music, MediaKind::Photo, MediaKind::LiveTv] {
                            let mut other = live(&catalog)?;
                            let mut tel = other.video.telemetry();
                            tel.media_kind = kind;
                            other.player = Some(("Broadcast".into(), tel));
                            other.show_transport_overlay = true;
                            other.handle_key(&Key::Text("s".into()));
                            let mut banned = contract.banned_live_ui_strings.clone();
                            banned.extend(["Subtitles".to_owned(), "Quality".to_owned()]);
                            sweep(other, screen, &["Broadcast"], &banned)?;
                        }
                        &["First Light", "Fullscreen", "Playback settings"]
                    }
                }
            }
            "search" => {
                state.handle_key(&Key::Text("/".into()));
                &["Go to Home", "Open Watchlist", "Use dark mode", "Navigate"]
            }
            "friends" => {
                state.room = active_room(&room);
                state.invite_friends();
                state.show_friends(vec![User {
                    id: 82,
                    uuid: None,
                    title: Some("Robin".into()),
                    username: None,
                    thumb: None,
                }]);
                &["Invite friends", "Robin", "Select friends below"]
            }
            "profiles" => {
                let profile = |title: &str, protected| Profile {
                    uuid: title.into(),
                    title: title.into(),
                    protected,
                    thumb: None,
                };
                state.show_profiles(vec![profile("Alex", false), profile("Kim", true)]);
                state.open_profiles();
                &["Alex", "Kim", "Needs a PIN", "Back from Switch Profile"]
            }
            "settings-playback" => {
                state.screen = Screen::Settings;
                state.settings_page = SettingsPage::Playback;
                // Agreed for every app, in this order.
                &[
                    "Quality at Home",
                    "Quality Away",
                    "Audio Language",
                    "Subtitle Language",
                    "Show Subtitles",
                    "Auto Play",
                ]
            }
            "shortcuts" => {
                state.handle_key(&Key::Text("?".into()));
                &["Keyboard shortcuts", "Seek 10 seconds"]
            }
            _ => return Err(format!("uncovered desktop screen {screen}").into()),
        };
        check(state, expected)?;
    }
    Ok(())
}
