mod support;
use mpx_desktop::{
    DEFAULT_WINDOW_SIZE,
    artwork::{ArtSlot, prefetch_artwork},
    headless::{accessibility_json_string, render_headless_png},
    headless_runtime,
    net::{Client, Error, Session},
    state::{LibraryTab, Screen},
    syncplay_ws::Syncplay,
};
use mpx_protocol::MediaKind;
use std::time::{Duration, Instant};

type TestResult<T = ()> = Result<T, Box<dyn std::error::Error>>;

/// Finishes page transitions, so only the current page is in the tree.
fn settle(rt: &mut rune::Runtime<mpx_desktop::state::DesktopState>) {
    for _ in 0..2 {
        rt.frame(1.);
    }
}

fn sign_in(origin: &str) -> TestResult<Session> {
    let client = Client::new(Some(origin))?;
    let pin = client.pin()?;
    assert!(client.poll(&pin)?.is_none());
    client.approve_local(&pin)?;
    Ok(client.poll(&pin)?.ok_or("PIN was not approved")?)
}

fn exercise(origin: &str, scripted: bool) -> TestResult {
    let host = sign_in(origin)?;
    let guest = sign_in(origin)?;
    assert_eq!(host.endpoint.machine_identifier, "multiplex-local-pms");
    let catalog = host.catalog()?;
    assert_eq!(
        catalog
            .pinned_sources
            .iter()
            .flatten()
            .map(|s| s.directory_id.as_str())
            .collect::<Vec<_>>(),
        ["1", "2"]
    );
    if !scripted {
        let tv = &host.fetch_pinned_sources()?[1];
        host.toggle_pinned_source(tv, false)?;
        assert_eq!(host.fetch_pinned_sources()?.len(), 1);
        host.toggle_pinned_source(tv, true)?;
        assert_eq!(host.fetch_pinned_sources()?[1].directory_id, "2");
    }
    if scripted {
        assert_eq!(host.endpoint.server_name, "Local");
        assert_eq!(catalog.shelves[1].items.len(), 120);
        assert_eq!(catalog.shows.len(), 121);
        assert_eq!(catalog.shows[120].title, "Series 240");
        assert!(
            catalog
                .guide
                .iter()
                .any(|a| a.channel_key == "303" && a.title == "Weather Now")
        );
        let mpx_protocol::MediaItem::LiveTv(channel) = &catalog.shelves[2].items[2] else {
            return Err("expected live channel".into());
        };
        assert_eq!(channel.channel_key, "303");
        assert_eq!(channel.number, "5.2");
        assert_eq!(catalog.shelves[2].items[3].key(), "304");
        let live = &catalog.shelves[2].items[4];
        assert_eq!(mpx_desktop::state::media_item_title(live), "9.1 KXYZ");
        assert_eq!(host.playback_url(&catalog, live)?.path(), "/tuned.m3u8");
        for path in [
            "https://example.org/image",
            "//example.org/image",
            "/\\example.org/image",
        ] {
            assert!(matches!(host.fetch_image(path, 2, 3), Err(Error::Media)));
        }
        prefetch_artwork(&host, &catalog);
    }
    for (shelf, kind) in catalog.shelves.iter().zip([
        MediaKind::Movie,
        MediaKind::Tv,
        MediaKind::LiveTv,
        MediaKind::Music,
        MediaKind::Photo,
    ]) {
        let item = shelf.items.first().ok_or("missing playable item")?;
        assert_eq!(item.media_kind(), kind);
        let url = host.playback_url(&catalog, item)?;
        assert!(url.as_str().starts_with(origin));
        if matches!(kind, MediaKind::Movie | MediaKind::Tv | MediaKind::LiveTv) {
            assert!(
                url.query_pairs()
                    .any(|(k, v)| k == "waitForSegments" && v == "1")
            );
        }
    }
    assert_eq!(
        catalog.guide.first().map(|a| a.title.as_str()),
        Some("On Air")
    );
    let movie = &catalog.shelves[0].items[0];
    let room = host.create("Desktop test", movie.key(), &[guest.user.id])?;
    let id = room.id.clone();
    assert!(host.rooms()?.iter().any(|r| r.id == id));
    assert_eq!(host.room(&id)?.title, "Desktop test");
    if scripted {
        host.invite_users(&id, &[3, 4])?;
    }
    let mut a = Syncplay::connect(&host, room)?;
    let mut b = Syncplay::connect(&guest, guest.join(&id)?)?;
    let deadline = Instant::now() + Duration::from_secs(5);
    // These protocol-only peers have no playback worker.
    for peer in [&mut a, &mut b] {
        while peer.state.phase == mpx_desktop::state::RoomPhase::Connecting {
            peer.poll()?;
            assert!(Instant::now() < deadline, "SyncPlay handshake timed out");
        }
        peer.ready(true)?;
    }
    while !b.state.lobby.everyone_present()
        || !a.state.participants.iter().all(|p| p.is_ready)
        || a.last_pong.is_none()
        || b.last_pong.is_none()
    {
        a.poll()?;
        b.poll()?;
        assert!(
            Instant::now() < deadline,
            "presence and readiness timed out"
        );
    }
    a.control(43_250, None)?;
    while b.state.syncplay.snapshot().position_ms != 43_250
        || a.state.syncplay.authority() != mpx_core_rs::Authority::Confirmed
    {
        a.poll()?;
        b.poll()?;
        assert!(Instant::now() < deadline, "SyncPlay relay timed out");
    }
    assert_eq!(
        a.state.syncplay.snapshot().position_ms,
        b.state.syncplay.snapshot().position_ms
    );
    assert_eq!(
        a.state.syncplay.authority(),
        mpx_core_rs::Authority::Confirmed
    );
    assert_eq!(a.state.syncplay.snapshot().command_id, 1);
    assert_eq!(b.state.syncplay.snapshot().position_ms, 43_250);
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    rt.state.hydrate(catalog, b.state.clone());
    if scripted {
        let items = &rt.state.shelves[0].items;
        assert_eq!(
            rt.state.art.pixels(&items[0], ArtSlot::Backdrop).size(),
            (16, 9)
        );
        assert_eq!(rt.state.art.pixels(&items[0], ArtSlot::Tile).size(), (2, 3));
        assert_eq!(
            rt.state.art.pixels(&items[1], ArtSlot::Tile).size(),
            (256, 384)
        );
    }
    let dir = tempfile::tempdir()?;
    let report = render_headless_png(&mut rt, 1280, 720, &dir.path().join("live.png"))?;
    assert!(report.png_bytes > 4096 && report.distinct_rgb_samples >= 8);
    let tree = accessibility_json_string(&rt);
    assert!(tree.contains("First Light") && tree.contains("Viewer"));
    assert!(rt.find("room-controls").is_some());
    assert!(tree.contains("Leave Room"));
    assert!(rt.find("room-chat").is_none() && rt.find("room-reactions").is_none());
    for tab in 1..=5 {
        rt.key(rune::KeyEvent {
            key: rune::Key::Text(tab.to_string()),
            mods: rune::Mods::default(),
        });
        rt.frame(1.0 / 60.0);
        assert_eq!(
            rt.state.active_kind,
            rt.state.shelves[rt.state.library_shelves()[tab - 1]].kind
        );
        rt.key(rune::KeyEvent {
            key: rune::Key::Enter,
            mods: rune::Mods::default(),
        });
        rt.frame(1.0 / 60.0);
        assert!(rt.state.details);
        rt.key(rune::KeyEvent {
            key: rune::Key::Escape,
            mods: rune::Mods::default(),
        });
        rt.frame(1.0 / 60.0);
        assert!(!rt.state.details);
    }
    drop(b);
    guest.leave(&id)?;
    drop(a);
    host.delete(&id)?;
    Ok(())
}

#[test]
fn mixed_section_responses_and_paginated_watchlist() -> TestResult {
    use mpx_desktop::catalog::PlaylistType;
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server =
        std::thread::spawn(move || support::serve_catalog(listener, None, None, None, true));
    let session = sign_in(&origin)?;
    let hubs = session.section_hubs("10", 12)?;
    assert_eq!(hubs.len(), 1);
    assert_eq!(hubs[0].title, "New");
    assert_eq!(hubs[0].hub_identifier, None);
    assert_eq!(hubs[0].kind, None);
    assert_eq!(hubs[0].entries[0].key(), "201");
    for (kind, expected) in [
        (PlaylistType::Audio, "Songs"),
        (PlaylistType::Photo, "Photos"),
        (PlaylistType::Video, "Films"),
    ] {
        let lists = session.playlists(kind)?;
        assert_eq!(lists.len(), 1);
        assert_eq!(lists[0].title, expected);
    }
    let watchlist = session.watchlist()?;
    assert_eq!(watchlist.len(), 53);
    assert_eq!(watchlist[52].rating_key, "52");
    session.delete("room-1")?;
    server
        .join()
        .map_err(|_| "scripted server panicked")?
        .map_err(|e| e.to_string())?;
    Ok(())
}

#[test]
fn movies_tracks_and_photos_continue_past_the_first_120_items() -> TestResult {
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server =
        std::thread::spawn(move || support::serve_catalog(listener, None, None, None, true));
    let session = sign_in(&origin)?;
    let catalog = session.catalog()?;
    session.delete("room-1")?;
    server
        .join()
        .map_err(|_| "scripted server panicked")?
        .map_err(|e| e.to_string())?;
    for (index, kind) in [(0, "movie"), (3, "track"), (4, "photo")] {
        let items = &catalog.shelves[index].items;
        assert_eq!(items.len(), 125);
        assert_eq!(items[124].key(), format!("{kind}-124"));
    }
    Ok(())
}

#[test]
fn plex_and_syncplay_over_loopback() -> TestResult {
    if let Ok(origin) = std::env::var("MPX_TEST_EMULATOR") {
        return exercise(&origin, false);
    }
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server = std::thread::spawn(move || support::serve(listener));
    exercise(&origin, true)?;
    server
        .join()
        .map_err(|_| "fixture thread panicked")?
        .map_err(|e| e.to_string())?;
    Ok(())
}

#[test]
fn token_login_installs_the_verified_library_and_artwork_on_the_ui_thread() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server = std::thread::spawn(move || support::serve(listener));
    let client = Client::new(Some(&origin))?;
    let mut state = DesktopState::interactive_with_token(client.clone(), Some("account".into()));
    build_app_spec().setup.ok_or("missing setup")?(&mut state, std::sync::Arc::new(|| {}));
    let deadline = Instant::now() + Duration::from_secs(8);
    while state.shelves.is_empty() {
        assert!(Instant::now() < deadline, "library did not arrive");
        std::thread::sleep(Duration::from_millis(10));
        state.poll_live();
    }
    assert_eq!(state.server_name.as_deref(), Some("Local"));
    assert_eq!(state.user_name.as_deref(), Some("Viewer 0"));
    assert!(state.room.room_id.is_empty());
    let hero = state.featured_item().ok_or("missing hero")?;
    assert_eq!(state.art.pixels(hero, ArtSlot::Backdrop).size(), (16, 9));
    assert_eq!(state.art.pixels(hero, ArtSlot::Tile).size(), (2, 3));
    drop(state);
    client.connect_with_token("account")?.delete("room-1")?;
    server
        .join()
        .map_err(|_| "fixture thread panicked")?
        .map_err(|e| e.to_string())?;
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn interactive_room_shortcuts() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    use rune::Key;
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    let mut state = DesktopState::interactive(Client::new(Some(&origin))?);
    let spec = build_app_spec();
    spec.setup.ok_or("missing startup hook")?(&mut state, std::sync::Arc::new(|| {}));
    let wait = |state: &mut DesktopState, predicate: fn(&DesktopState) -> bool| -> TestResult {
        let start = Instant::now();
        while !predicate(state) {
            state.poll_live();
            if start.elapsed() > Duration::from_secs(8) {
                return Err(format!("UI timed out: {}", state.status).into());
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        Ok(())
    };
    wait(&mut state, |s| s.shelves.len() >= 5)?;
    state.handle_key(&Key::Text("r".into()));
    assert!(state.show_room_panel);
    state.handle_key(&Key::Text("n".into()));
    wait(&mut state, |s| s.room.lobby.everyone_present())?;
    let id = state.room.room_id.clone();
    wait(&mut state, |s| s.local_seat().is_some_and(|p| p.is_ready))?;
    assert!(!state.handle_key(&Key::Text("y".into())));
    state.handle_key(&Key::Text("l".into()));
    wait(&mut state, |s| s.room.room_id.is_empty())?;
    state.handle_key(&Key::Text("j".into()));
    state.handle_key(&Key::Text(id.clone()));
    state.handle_key(&Key::Enter);
    wait(&mut state, |s| !s.room.room_id.is_empty())?;
    assert_eq!(state.room.room_id, id);
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn emulator_hls_in_window() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    use rune::Key;
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    let mut state = DesktopState::interactive(Client::new(Some(&origin))?);
    build_app_spec().setup.ok_or("missing setup")?(&mut state, std::sync::Arc::new(|| {}));
    let wait = |state: &mut DesktopState, predicate: fn(&DesktopState) -> bool| -> TestResult {
        let start = Instant::now();
        while !predicate(state) {
            state.poll_live();
            if start.elapsed() > Duration::from_secs(12) {
                return Err(format!("UI timeout: {}", state.status).into());
            }
            std::thread::sleep(Duration::from_millis(20));
        }
        Ok(())
    };
    wait(&mut state, |s| !s.shelves.is_empty())?;
    state.browse(0, 0);
    state.play_selected();
    wait(&mut state, |s| {
        s.player
            .as_ref()
            .is_some_and(|(_, t)| t.presented_frames > 3)
    })?;
    state.handle_key(&Key::Text(" ".into()));
    wait(&mut state, |s| s.is_paused())?;
    state.seek_relative_ms(15000);
    wait(&mut state, |s| {
        s.player
            .as_ref()
            .is_some_and(|(_, t)| t.position_ms >= 15000)
    })?;
    state.handle_key(&Key::Escape);
    wait(&mut state, |s| s.player.is_none())?;
    Ok(())
}

#[test]
fn continue_watching_shows_posters_and_opens_details() -> TestResult {
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server = std::thread::spawn(move || support::serve(listener));
    let session = sign_in(&origin)?;
    session.timeline("101", "paused", 25200, 120000)?;
    let catalog = session.catalog()?;
    prefetch_artwork(&session, &catalog);
    session.delete("room-1")?;
    server
        .join()
        .map_err(|_| "fixture thread")?
        .map_err(|e| e.to_string())?;

    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state
        .hydrate(catalog, mpx_desktop::state::WatchTogetherState::demo());
    let tab = rt.state.selection.0;
    let shelf = &rt.state.shelves[tab];
    assert_eq!(shelf.shelf_id, "recent");
    assert_eq!(
        rt.state.art.pixels(&shelf.items[0], ArtSlot::Tile).size(),
        (2, 3)
    );
    // The episode's tile is its series poster, not its own frame.
    assert_eq!(
        rt.state.art.pixels(&shelf.items[1], ArtSlot::Tile).size(),
        (4, 6)
    );
    rt.state.browse(tab, 1);
    rt.frame(0.);
    let key = format!("tile-art-{tab}-0");
    let [_, _, w, h] = rt
        .elements()
        .into_iter()
        .find(|e| e.key.as_ref() == Some(&key))
        .ok_or("missing still")?
        .rect;
    assert!((w / h - 2. / 3.).abs() < 0.02);
    let tree = accessibility_json_string(&rt);
    assert!(tree.contains("S1 · E2 · Orbit"));
    assert!(!tree.contains("The crew reaches orbit."));
    assert!(rt.find("download").is_none());

    // Opening the episode replaces Home with its own page and its own summary.
    rt.click(&format!("tile-{tab}-1"));
    settle(&mut rt);
    assert!(rt.find("multiplex-shelves").is_none());
    assert!(accessibility_json_string(&rt).contains("The crew reaches orbit."));
    for key in ["detail-title", "detail-play", "detail-together", "download"] {
        assert!(rt.find(key).is_some(), "missing {key}");
    }
    rt.click("crumb-0");
    settle(&mut rt);
    assert!(rt.find("multiplex-detail").is_none());

    // Library tabs list only kinds this server has, in mobile/Web order, never Continue Watching.
    let tabs: Vec<&str> = rt
        .state
        .library_shelves()
        .into_iter()
        .map(|i| rt.state.shelves[i].title.as_str())
        .collect();
    assert_eq!(tabs, ["Movies", "TV Shows", "Music", "Live TV", "Photos"]);

    // A Home shelf heading drills into Library with that kind selected.
    let movies = rt
        .state
        .shelves
        .iter()
        .position(|s| s.kind == MediaKind::Movie)
        .ok_or("missing Movies shelf")?;
    rt.click(&format!("shelf-open-{movies}"));
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Catalog));
    assert_eq!(rt.state.selection.0, movies);
    assert!(rt.find(&format!("library-grid-{movies}")).is_some());
    // Web parity: the library's name, server item count, and a sort picker over the grid.
    assert!(rt.find("library-heading").is_some());
    let count = rt.state.library_count(movies);
    assert!(count >= rt.state.shelves[movies].items.len());
    let tree = accessibility_json_string(&rt);
    assert!(
        tree.contains(&format!("{count} item")),
        "{count} items label"
    );
    assert!(tree.contains("Sort by: Recently Added"));
    rt.click("library-sort");
    rt.frame(0.);
    assert_eq!(
        rt.state.library_sort,
        mpx_desktop::state::LibrarySort::TitleAz
    );
    assert!(accessibility_json_string(&rt).contains("Sort by: Title A-Z"));
    rt.click("sidebar-downloads");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Downloads));
    rt.click("nav-home");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Home);
    assert_eq!(rt.state.shelves[rt.state.selection.0].shelf_id, "recent");
    Ok(())
}

#[test]
fn verified_server_search_children_streams_and_playback_history() -> TestResult {
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server = std::thread::spawn(move || support::serve(listener));
    let session = sign_in(&origin)?;
    assert_eq!(session.servers.len(), 1);
    assert_eq!(session.switched(0)?.endpoint.server_name, "Local");
    assert!(session.switched(1).is_err());
    let results = session.search("Time & Space")?;
    let seasons = session.children(results[0].key())?;
    let episodes = session.children(seasons[1].key())?;
    assert_eq!(episodes[0].key(), "206");
    let details = session.playback_details("206")?;
    assert_eq!(details.streams[1].label(), "English");
    assert_eq!(details.streams[2].label(), "German SDH");
    assert_eq!(details.intro_end(4999), None);
    assert_eq!(details.intro_end(5000), Some(45000));
    assert_eq!(details.intro_end(45000), None);
    assert_eq!(details.markers[1].kind, "credits");
    assert_eq!(details.marker_end("credits", 100000), Some(120000));
    assert_eq!(details.marker_end("credits", 120000), None);
    use mpx_desktop::quality::Quality;
    let original = session.transcode_url("206", Quality::Original)?;
    let query: std::collections::HashMap<_, _> = original.query_pairs().collect();
    assert_eq!(query["directStream"], "1");
    assert_eq!(query["directStreamAudio"], "1");
    let first = uuid::Uuid::parse_str(&query["session"])?;
    for (quality, bitrate, resolution) in [
        (Quality::P480, "1500", "720x480"),
        (Quality::P720, "4000", "1280x720"),
        (Quality::P1080, "12000", "1920x1080"),
    ] {
        let url = session.transcode_url("206", quality)?;
        assert_eq!(url.path(), "/video/:/transcode/universal/start.m3u8");
        let query: std::collections::HashMap<_, _> = url.query_pairs().collect();
        assert_eq!(query["directStream"], "0");
        assert_ne!(uuid::Uuid::parse_str(&query["session"])?, first);
        assert_eq!(query["maxVideoBitrate"], bitrate);
        assert_eq!(query["videoResolution"], resolution);
        assert_eq!(query["path"], "/library/metadata/206");
        assert_eq!(query["protocol"], "hls");
        assert_eq!(query["waitForSegments"], "1");
        assert!(query.contains_key("X-Plex-Token"));
    }
    assert!(session.children("../rooms").is_err());
    session.timeline("101", "paused", 25200, 120000)?;
    let recent = session
        .continue_watching()?
        .0
        .ok_or("missing recent shelf")?;
    assert_eq!(mpx_desktop::catalog::resume_ms(&recent.items[0]), 25200);
    session.scrobble("101")?;
    assert!(session.continue_watching()?.0.is_none());
    session.unscrobble("101")?;
    session.delete("room-1")?;
    server
        .join()
        .map_err(|_| "fixture thread")?
        .map_err(|e| e.to_string())?;
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn profiles_friends_and_season_boundary() -> TestResult {
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    let session = sign_in(&origin)?;
    let users = session.profiles()?;
    let profile = users
        .iter()
        .find(|p| p.protected)
        .ok_or("missing protected profile")?;
    let denied = session
        .switch_profile(&profile.uuid, Some("4321"))
        .err()
        .ok_or("invalid PIN accepted")?;
    assert!(matches!(denied, Error::Status(_, 403)));
    assert!(!denied.to_string().contains("4321"));
    let switched = session.switch_profile(&profile.uuid, Some("1234"))?;
    assert_eq!(switched.user.name(), profile.title);
    let users = switched.friends()?;
    assert_eq!(users.iter().map(|u| u.id).collect::<Vec<_>>(), [81, 82, 83]);
    assert_eq!(users[0].name(), "Sam & Jo");
    assert_eq!(users[2].name(), "Jordan");
    let episodes = switched.children("202")?;
    let mpx_desktop::catalog::Entry::Playable(item, _) = &episodes[1] else {
        return Err("episode expected".into());
    };
    let mpx_protocol::MediaItem::Tv(ep) = item.as_ref() else {
        return Err("TV expected".into());
    };
    assert_eq!(ep.next_episode_rating_key.as_deref(), Some("206"));
    let next = switched
        .playback_details("204")?
        .next
        .ok_or("missing next season")?;
    assert_eq!((next.season_index, next.episode_index), (2, 1));
    assert!(switched.playback_details("207")?.next.is_none());
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn failed_direct_video_recovers_and_preserves_solo_transport() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    use mpx_protocol::MediaItem;
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state = DesktopState::interactive(Client::new(Some(&origin))?);
    build_app_spec().setup.ok_or("startup")?(&mut rt.state, std::sync::Arc::new(|| {}));
    let wait = |state: &mut DesktopState, predicate: fn(&DesktopState) -> bool| -> TestResult {
        let deadline = Instant::now() + Duration::from_secs(12);
        while !predicate(state) {
            state.poll_live();
            if Instant::now() > deadline {
                return Err(format!("Desktop timed out: {}", state.status).into());
            }
            std::thread::sleep(Duration::from_millis(15));
        }
        Ok(())
    };
    wait(&mut rt.state, |s| !s.shelves.is_empty())?;
    rt.state.browse(0, 1);
    // Audio without video can preroll successfully even when a video decoder
    // is missing. Only the universal HLS retry can produce video frames here.
    let MediaItem::Movie(movie) = &mut rt.state.shelves[0].items[1] else {
        return Err("movie".into());
    };
    movie.part_key = "/fixtures/tone.mp3".into();
    rt.state.play_selected();
    wait(&mut rt.state, |s| {
        s.player
            .as_ref()
            .is_some_and(|(_, t)| t.presented_frames >= 3)
    })?;
    rt.state.toggle_playback();
    wait(&mut rt.state, |s| s.is_paused())?;
    rt.state.seek_relative_ms(15000);
    wait(&mut rt.state, |s| {
        s.player
            .as_ref()
            .is_some_and(|(_, t)| t.position_ms >= 15000)
    })?;
    rt.frame(0.);
    rt.click("player-speed");
    rt.frame(0.);
    rt.click("speed-1.5");
    wait(&mut rt.state, |s| {
        s.player
            .as_ref()
            .is_some_and(|(_, t)| t.playback_rate == 1.5)
    })?;
    rt.frame(0.);
    rt.click("player-settings");
    rt.frame(0.);
    rt.click("quality-480");
    wait(&mut rt.state, |s| {
        s.player.as_ref().is_some_and(|(_, t)| {
            t.presented_frames > 0
                && s.quality() == mpx_desktop::quality::Quality::P480
                && t.playback_rate == 1.5
                && t.position_ms >= 15000
                && s.is_paused()
        })
    })?;
    rt.state.handle_key(&rune::Key::Escape);
    rt.state.handle_key(&rune::Key::Escape);
    wait(&mut rt.state, |s| s.player.is_none())?;
    Ok(())
}

#[test]
fn downloads_survive_disconnected_launch_and_sync_on_reconnect() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    // Isolate the real credential and download stores without changing HOME
    // for other GStreamer and Rune tests running in parallel. Preserve the
    // parent XDG cache directory so GStreamer reuses its warm plugin registry.
    if std::env::var_os("MPX_ISOLATED_DOWNLOAD_TEST").is_none() {
        let home = tempfile::tempdir()?;
        let cache_home = std::env::var_os("XDG_CACHE_HOME")
            .filter(|value| !value.is_empty())
            .map(std::path::PathBuf::from)
            .or_else(|| {
                std::env::var_os("HOME")
                    .filter(|value| !value.is_empty())
                    .map(|parent_home| std::path::PathBuf::from(parent_home).join(".cache"))
            });
        let mut command = std::process::Command::new(std::env::current_exe()?);
        command
            .args([
                "--exact",
                "downloads_survive_disconnected_launch_and_sync_on_reconnect",
            ])
            .env("HOME", home.path())
            .env("XDG_CONFIG_HOME", home.path())
            .env("MPX_ISOLATED_DOWNLOAD_TEST", "1");
        if let Some(cache_home) = cache_home {
            command.env("XDG_CACHE_HOME", cache_home);
        }
        let status = command.status()?;
        assert!(status.success());
        return Ok(());
    }
    let file = tempfile::NamedTempFile::new()?;
    assert!(
        std::process::Command::new("ffmpeg")
            .args([
                "-loglevel",
                "error",
                "-f",
                "lavfi",
                "-i",
                "testsrc2=size=160x90:rate=12",
                "-t",
                "6",
                "-c:v",
                "libx264",
                "-f",
                "mp4",
                "-y"
            ])
            .arg(file.path())
            .status()?
            .success()
    );
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let (tx, rx) = std::sync::mpsc::channel();
    let clip = std::fs::read(file.path())?;
    let server =
        std::thread::spawn(move || support::serve_with_download(listener, Some((clip, tx))));
    let client = Client::new(Some(&origin))?.with_credentials()?;
    let launch = || -> TestResult<rune::Runtime<DesktopState>> {
        let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
        rt.state = DesktopState::interactive_with_token(client.clone(), Some("account".into()));
        build_app_spec().setup.ok_or("setup")?(&mut rt.state, std::sync::Arc::new(|| {}));
        Ok(rt)
    };
    let wait = |rt: &mut rune::Runtime<DesktopState>,
                pred: fn(&rune::Runtime<DesktopState>) -> bool|
     -> TestResult {
        let deadline = Instant::now() + Duration::from_secs(12);
        loop {
            if rt.state.poll_live() {
                rt.update(|_, _| {});
                rt.frame(0.);
            }
            if pred(rt) {
                return Ok(());
            }
            if Instant::now() > deadline {
                return Err(format!("Timed out waiting for Downloads. {}", rt.state.status).into());
            }
            std::thread::sleep(Duration::from_millis(15));
        }
    };
    let mut rt = launch()?;
    // Item actions live on the title's own page, not on Home.
    wait(&mut rt, |rt| rt.find("tile-0-0").is_some())?;
    assert!(rt.find("download").is_none());
    rt.click("tile-0-0");
    rt.frame(0.);
    rt.click("download");
    wait(&mut rt, |rt| rt.find("play-download-0").is_some())?;
    drop(rt);
    let mut rt = launch()?;
    wait(&mut rt, |rt| rt.state.status.starts_with("Offline."))?;
    rt.click("downloads");
    rt.frame(0.);
    assert!(rt.find("play-download-0").is_some());
    rt.click("play-download-0");
    wait(&mut rt, |rt| {
        rt.state
            .player
            .as_ref()
            .is_some_and(|(_, t)| t.presented_frames > 0)
    })?;
    rt.update(|s, _| {
        s.toggle_playback();
        s.seek_relative_ms(2200);
        s.handle_key(&rune::Key::Escape);
    });
    rt.frame(0.);
    assert!(rt.accessibility_json().to_string().contains("Resume"));
    drop(rt);
    let mut rt = launch()?;
    wait(&mut rt, |rt| !rt.state.shelves.is_empty())?;
    let offset = rx.recv_timeout(Duration::from_secs(3))?.parse::<u64>()?;
    assert!((2200..4000).contains(&offset));
    rt.click("header-sync-status");
    rt.frame(0.);
    rt.click("downloads");
    rt.frame(0.);
    rt.click("play-download-0");
    wait(&mut rt, |rt| {
        rt.state
            .player
            .as_ref()
            .is_some_and(|(_, t)| t.presented_frames > 0 && t.position_ms >= 2200)
    })?;
    rt.update(|s, _| {
        s.toggle_playback();
        s.seek_relative_ms(6000);
        s.handle_key(&rune::Key::Escape);
    });
    assert_eq!(rx.recv_timeout(Duration::from_secs(3))?, "6000");
    assert_eq!(rx.recv_timeout(Duration::from_secs(3))?, "/:/scrobble");
    rt.frame(0.);
    rt.click("delete-download-0");
    rt.frame(0.);
    assert!(rt.find("play-download-0").is_none());
    drop(rt);
    client.connect_with_token("account")?.delete("room-1")?;
    server
        .join()
        .map_err(|_| "fixture thread")?
        .map_err(|e| e.to_string())?;
    Ok(())
}

#[test]
fn plex_sidebar_tracks_distinct_sections_and_persists_pin_changes() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server =
        std::thread::spawn(move || support::serve_catalog(listener, None, None, None, true));
    let client = Client::new(Some(&origin))?;
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state = DesktopState::interactive_with_token(client.clone(), Some("account".into()));
    build_app_spec().setup.ok_or("setup")?(&mut rt.state, std::sync::Arc::new(|| {}));
    let wait =
        |rt: &mut rune::Runtime<DesktopState>, ready: fn(&DesktopState) -> bool| -> TestResult {
            let deadline = Instant::now() + Duration::from_secs(8);
            while !ready(&rt.state) {
                rt.state.poll_live();
                assert!(
                    Instant::now() < deadline,
                    "sidebar timed out: {}",
                    rt.state.status
                );
                std::thread::sleep(Duration::from_millis(10));
            }
            rt.update(|_, _| {});
            rt.frame(0.);
            Ok(())
        };
    wait(&mut rt, |s| !s.shelves.is_empty())?;
    let titles: Vec<_> = rt
        .state
        .library_shelves()
        .iter()
        .map(|&i| rt.state.shelves[i].title.as_str())
        .collect();
    assert_eq!(
        titles,
        [
            "Anime", "TV Shows", "Cinema", "Empty", "Music", "Live TV", "Photos"
        ]
    );
    let nav: Vec<_> = rt
        .elements()
        .into_iter()
        .filter_map(|e| e.key)
        .filter(|key| key.starts_with("nav-"))
        .collect();
    assert_eq!(nav, ["nav-home", "nav-pin-4", "nav-pin-2", "nav-more"]);
    assert!(rt.find("nav-rooms").is_none());
    assert!(rt.find("nav-library").is_none());
    // Active Watch Together rooms load alongside Home and appear in the top Home row.
    wait(&mut rt, |s| !s.rooms().is_empty())?;
    assert!(rt.find("home-watch-together").is_some());
    assert!(rt.find("home-room-0").is_some());
    rt.click("nav-pin-4");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Catalog));
    assert_eq!(rt.state.active_title, "Anime series");
    assert_eq!(rt.state.library_count(rt.state.selection.0), 1);
    assert!(rt.find_by_role("button", "Unpin").is_ok());
    rt.click("nav-pin-2");
    rt.frame(0.);
    assert_eq!(rt.state.active_title, "Series 120");
    // The fixture claims 241 items, but its pages hold 121 shows and the grid shows those.
    assert_eq!(rt.state.library_count(rt.state.selection.0), 121);
    // Unpinned libraries are listed under More.
    for key in ["nav-more", "nav-more-shelf-10", "nav-back"] {
        rt.click(key);
        rt.frame(0.);
    }
    assert!(rt.find_by_role("button", "Pin").is_ok());
    rt.click("library-pin");
    wait(&mut rt, |s| s.pinned_shelves().contains(&0))?;
    assert!(rt.find("nav-pin-10").is_some());
    assert_eq!(rt.state.selection.0, 0);
    let session = client.connect_with_token("account")?;
    let keys = || -> TestResult<Vec<String>> {
        Ok(session
            .fetch_pinned_sources()?
            .into_iter()
            .map(|p| p.directory_id)
            .collect())
    };
    assert_eq!(keys()?, ["4", "10", "10", "2", "88", "10"]);
    rt.click("library-pin");
    wait(&mut rt, |s| !s.pinned_shelves().contains(&0))?;
    assert_eq!(keys()?, ["4", "10", "10", "2", "88"]);
    assert!(rt.find("nav-pin-10").is_none());
    // Unpinned libraries are listed under More.
    for key in ["nav-more", "nav-more-shelf-12", "nav-back"] {
        rt.click(key);
        rt.frame(0.);
    }
    rt.click("library-pin");
    wait(&mut rt, |s| s.status.contains("503"))?;
    assert!(rt.find("nav-pin-12").is_none());
    assert!(rt.find_by_role("button", "Pin").is_ok());
    drop(rt);
    session.delete("room-1")?;
    server
        .join()
        .map_err(|_| "fixture thread panicked")?
        .map_err(|e| e.to_string())?;
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn section_hubs_collections_playlists_and_history() -> TestResult {
    use mpx_desktop::catalog::{Entry, PlaylistType};
    let session = sign_in(&std::env::var("MPX_TEST_EMULATOR")?)?;
    // Keep history independent of the concurrent movie playback tests.
    session.timeline("204", "paused", 25_200, 120_000)?;
    let recent = || -> TestResult<bool> {
        Ok(session
            .continue_watching()?
            .0
            .is_some_and(|s| s.items.iter().any(|i| i.key() == "204")))
    };
    assert!(recent()?);
    assert!(
        session
            .section_hubs("2", 12)?
            .iter()
            .any(
                |hub| hub.hub_identifier.as_deref() == Some("show.inprogress.2")
                    && hub.entries.iter().any(|e| e.key() == "204")
            )
    );
    session.remove_from_continue_watching("204")?;
    assert!(!recent()?);
    let hubs = session.section_hubs("1", 1)?;
    let added = hubs
        .iter()
        .find(|hub| hub.hub_identifier.as_deref() == Some("movie.recentlyadded.1"))
        .ok_or("missing movie hub")?;
    assert_eq!(added.title, "Recently Added in Movies");
    assert_eq!(added.kind.as_deref(), Some("movie"));
    assert_eq!(added.entries.len(), 1);
    assert_eq!(added.entries[0].key(), "101");
    let collections = session.collections("1")?;
    assert_eq!(collections[0].title, "Sci-Fi Classics");
    assert_eq!(collections[0].child_count, Some(2));
    assert!(session.collections("2")?.is_empty());
    let keys = |items: Vec<Entry>| items.iter().map(|e| e.key().to_owned()).collect::<Vec<_>>();
    assert_eq!(
        keys(session.collection_children(&collections[0].rating_key)?),
        ["101", "102"]
    );

    let playlist = session.create_playlist(PlaylistType::Video, "A & B + 雪", "101")?;
    assert_eq!(playlist.title, "A & B + 雪");
    assert!(!playlist.smart);
    assert_eq!(playlist.leaf_count, Some(1));
    let key = &playlist.rating_key;
    let listed = |kind| -> TestResult<bool> {
        Ok(session
            .playlists(kind)?
            .iter()
            .any(|list| &list.rating_key == key))
    };
    assert!(listed(PlaylistType::Video)?);
    assert!(!listed(PlaylistType::Audio)? && !listed(PlaylistType::Photo)?);
    session.add_to_playlist(key, "102")?;
    assert_eq!(keys(session.playlist_items(key)?), ["101", "102"]);
    session.delete_playlist(key)?;
    assert!(!listed(PlaylistType::Video)?);
    assert!(matches!(
        session.playlist_items(key),
        Err(Error::Status(_, 404))
    ));
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn watchlist_and_library_actions_in_the_live_ui() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state = DesktopState::interactive(Client::new(Some(&origin))?);
    build_app_spec().setup.ok_or("setup")?(&mut rt.state, std::sync::Arc::new(|| {}));
    let wait = |rt: &mut rune::Runtime<DesktopState>, key: &str, present: bool| -> TestResult {
        let deadline = Instant::now() + Duration::from_secs(12);
        loop {
            rt.update(|s, _| {
                s.poll_live();
            });
            rt.frame(0.);
            if rt.find(key).is_some() == present {
                return Ok(());
            }
            assert!(
                Instant::now() < deadline,
                "waiting for {key}: {}",
                rt.state.status
            );
            std::thread::sleep(Duration::from_millis(20));
        }
    };
    wait(&mut rt, "watchlist-0", true)?;
    rt.click("watchlist-0");
    rt.frame(0.);
    assert_eq!(rt.state.active_title, "Afterglow");
    settle(&mut rt);
    rt.click("detail-more");
    rt.frame(0.);
    assert!(rt.find_by_role("button", "In Watchlist").is_ok());
    rt.click("toggle-watchlist");
    settle(&mut rt);
    rt.click("crumb-0");
    settle(&mut rt);
    wait(&mut rt, "watchlist", false)?;
    rt.click("nav-pin-1");
    settle(&mut rt);
    let tile = rt
        .find_by_role("img", "Afterglow artwork")
        .map_err(|e| format!("{e:?}"))?;
    rt.click(&tile.key.ok_or("tile key")?);
    settle(&mut rt);
    rt.click("detail-more");
    rt.frame(0.);
    assert!(rt.find_by_role("button", "Add to Watchlist").is_ok());
    rt.click("toggle-watchlist");
    settle(&mut rt);
    rt.click("crumb-0");
    settle(&mut rt);
    wait(&mut rt, "watchlist-0", true)?;
    rt.click("nav-pin-1");
    settle(&mut rt);
    rt.click("library-pivot-recommended");
    wait(&mut rt, "hub-0", true)?;
    rt.click("library-pivot-playlists");
    wait(&mut rt, "playlist-801", true)?;
    rt.click("library-pivot-collections");
    wait(&mut rt, "collection-901", true)?;
    settle(&mut rt);
    rt.click("collection-901");
    wait(&mut rt, "result-1", true)?;
    rt.click("result-0");
    rt.frame(0.);
    assert_eq!(rt.state.active_title, "First Light");
    settle(&mut rt);
    rt.click("detail-more");
    rt.frame(0.);
    rt.click("add-playlist");
    wait(&mut rt, "add-to-801", true)?;
    rt.click("new-playlist");
    rt.state.handle_key(&rune::Key::Text("Weekend".into()));
    rt.state.handle_key(&rune::Key::Enter);
    settle(&mut rt);
    rt.click("crumb-1");
    settle(&mut rt);
    rt.click("library-pivot-playlists");
    let deadline = Instant::now() + Duration::from_secs(8);
    let id = loop {
        rt.update(|s, _| {
            s.poll_live();
        });
        rt.frame(0.);
        if let Ok(row) = rt.find_by_role("button", "Weekend") {
            break row.key.ok_or("playlist key")?;
        }
        assert!(
            Instant::now() < deadline,
            "creating playlist: {}",
            rt.state.status
        );
        std::thread::sleep(Duration::from_millis(20));
    };
    rt.click(&id);
    rt.frame(0.);
    rt.click("delete-playlist");
    rt.frame(0.);
    rt.click("confirm-delete-playlist");
    wait(&mut rt, &id, false)?;
    wait(&mut rt, "playlist-801", true)?;
    assert!(rt.find(&id).is_none());
    Ok(())
}
