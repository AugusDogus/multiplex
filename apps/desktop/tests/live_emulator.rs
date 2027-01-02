mod support;
use mpx_desktop::{
    DEFAULT_WINDOW_SIZE,
    artwork::{ArtSlot, prefetch_artwork},
    headless::{accessibility_json_string, render_headless_png},
    headless_runtime,
    net::{Client, Error, Session},
    state::{HomeRow, LibraryPivot, LibraryTab, Screen},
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

/// The first library's titles, which the app itself leaves on the server at launch.
fn movies(origin: &str) -> TestResult<Vec<mpx_protocol::MediaItem>> {
    Ok(sign_in(origin)?.catalog()?.shelves.swap_remove(0).items)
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
        // A tuned session streams only through the transcoder.
        let tuned = host.playback_url(&catalog, live)?;
        assert_eq!(tuned.path(), "/video/:/transcode/universal/start.m3u8");
        assert!(
            tuned
                .query_pairs()
                .any(|(name, value)| name == "path" && value == "/livetv/sessions/abc")
        );
        for path in [
            "https://example.org/image",
            "//example.org/image",
            "/\\example.org/image",
        ] {
            assert!(matches!(
                host.fetch_image(path, 2, 3, false),
                Err(Error::Media)
            ));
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
        let Some(item) = shelf.items.first() else {
            // A TV library lists its shows, which are not played themselves.
            assert!(kind == MediaKind::Tv && !catalog.shows.is_empty());
            continue;
        };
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
    assert!(tree.contains("First Light"));
    rt.update(|state, _| state.open_rooms());
    settle(&mut rt);
    let tree = accessibility_json_string(&rt);
    assert!(tree.contains("Viewer") && tree.contains("2 invited"));
    assert!(rt.find("room-leave").is_some());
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
            key: rune::Key::Escape,
            mods: rune::Mods::default(),
        });
        rt.frame(1.0 / 60.0);
    }
    drop(b);
    guest.leave(&id)?;
    drop(a);
    host.leave(&id)?;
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
    assert_eq!(hubs[0].items[0].rating_key, "201");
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
    session.leave("room-1")?;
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
    session.leave("room-1")?;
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
    // Puts a title in Continue Watching.
    client
        .connect_with_token("account")?
        .timeline("101", "paused", 25_200, 120_000)?;
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state = DesktopState::interactive_with_token(client.clone(), Some("account".into()));
    build_app_spec().setup.ok_or("missing setup")?(&mut rt.state, std::sync::Arc::new(|| {}));
    let deadline = Instant::now() + Duration::from_secs(8);
    while rt.state.shelves.is_empty() {
        assert!(Instant::now() < deadline, "library did not arrive");
        std::thread::sleep(Duration::from_millis(10));
        rt.state.poll_live();
    }
    let state = &rt.state;
    assert_eq!(state.server_name.as_deref(), Some("Local"));
    assert_eq!(state.user_name.as_deref(), Some("Viewer 0"));
    assert!(state.room.room_id.is_empty());
    let hero = state.featured_item().ok_or("missing hero")?.clone();
    // Images follow the library, each once a view draws it: the poster on Home, then the backdrop
    // on the title's own page.
    let arrives = |rt: &mut rune::Runtime<DesktopState>, slot, size| {
        rt.update(|_, _| ());
        rt.frame(0.);
        while rt.state.art.pixels(&hero, slot).size() != size {
            assert!(Instant::now() < deadline, "{slot:?} did not arrive");
            std::thread::sleep(Duration::from_millis(10));
            rt.state.poll_live();
        }
    };
    arrives(&mut rt, ArtSlot::Tile, (2, 3));
    let (shelf, tile) = rt.state.selection;
    rt.state.select_tile(shelf, tile);
    arrives(&mut rt, ArtSlot::Backdrop, (16, 9));
    drop(rt);
    client.connect_with_token("account")?.leave("room-1")?;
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
    assert!(state.is_room_visible());
    let movie = movies(&origin)?.swap_remove(0);
    state.open_metadata(&(&movie).into());
    state.handle_key(&Key::Text("n".into()));
    wait(&mut state, |s| s.room.lobby.everyone_present())?;
    let id = state.room.room_id.clone();
    wait(&mut state, |s| s.local_seat().is_some_and(|p| p.is_ready))?;
    assert!(!state.handle_key(&Key::Text("y".into())));
    state.handle_key(&Key::Text("l".into()));
    wait(&mut state, |s| s.room.room_id.is_empty())?;
    // The room ended with the last one in it.
    state.join_room(&id);
    wait(&mut state, |s| s.status.contains("room has ended"))?;
    assert!(state.room.room_id.is_empty());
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
    state.shelves[0].items = movies(&origin)?;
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
    session.leave("room-1")?;
    server
        .join()
        .map_err(|_| "fixture thread")?
        .map_err(|e| e.to_string())?;

    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state
        .hydrate(catalog, mpx_desktop::state::WatchTogetherState::demo());
    let shelf = rt
        .state
        .shelves
        .iter()
        .find(|shelf| shelf.shelf_id == "recent")
        .ok_or("missing Continue Watching")?;
    assert_eq!(
        rt.state.art.pixels(&shelf.items[0], ArtSlot::Tile).size(),
        (2, 3)
    );
    rt.frame(0.);
    // Continue Watching leads Home, with each episode behind its series poster.
    assert_eq!(rt.state.home_rows()[0], HomeRow::ContinueWatching);
    assert!(rt.find("shelf-recent").is_some());
    let [_, _, w, h] = rt
        .elements()
        .into_iter()
        .find(|e| e.key.as_deref() == Some("tile-art-0-1"))
        .ok_or("missing poster")?
        .rect;
    assert!((w / h - 2. / 3.).abs() < 0.02);
    let tree = accessibility_json_string(&rt);
    assert!(tree.contains("Launch, Orbit, S1 · E2"));
    assert!(!tree.contains("The crew reaches orbit."));
    assert!(rt.find("details-share").is_none());

    // Opening the episode replaces Home with its own page, led by its series.
    let episode = rt.state.row_items(HomeRow::ContinueWatching)[1].clone();
    rt.update(|state, _| state.open_metadata(&episode));
    settle(&mut rt);
    assert!(rt.find("multiplex-shelves").is_none());
    let tree = accessibility_json_string(&rt);
    assert!(tree.contains("Launch") && tree.contains("S1 · E2"));
    for key in [
        "item-title",
        "item-subtitle",
        "details-play",
        "details-share",
    ] {
        assert!(rt.find(key).is_some(), "missing {key}");
    }
    // The trail leads to the library the episode is in.
    rt.click("crumb-0");
    settle(&mut rt);
    assert!(rt.find("item-page").is_none());
    assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Catalog));
    assert_eq!(rt.state.active_kind, MediaKind::Tv);

    // Library tabs list only kinds this server has, in mobile/Web order, never Continue Watching.
    let tabs: Vec<&str> = rt
        .state
        .library_shelves()
        .into_iter()
        .map(|i| rt.state.shelves[i].title.as_str())
        .collect();
    assert_eq!(tabs, ["Movies", "TV Shows", "Music", "Live TV", "Photos"]);

    rt.click("sidebar-downloads");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Downloads));
    rt.click("nav-home");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Home);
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
    let show = &results.items[0];
    assert_eq!(show.title, "Time & Space");
    let collection = &results.items[1];
    assert_eq!(collection.kind(), mpx_desktop::metadata::Kind::Collection);
    assert_eq!(collection.child_count, Some(2));
    let seasons = session.children(&show.rating_key)?;
    let episodes = session.children(&seasons[1].rating_key)?;
    assert_eq!(episodes[0].rating_key, "206");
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
    let recent = session.continue_watching()?.ok_or("missing recent shelf")?;
    assert_eq!(mpx_desktop::catalog::resume_ms(&recent.items[0]), 25200);
    session.scrobble("101")?;
    assert!(session.continue_watching()?.is_none());
    session.unscrobble("101")?;
    session.leave("room-1")?;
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
        .switch_profile(profile, Some("4321"))
        .err()
        .ok_or("invalid PIN accepted")?;
    assert!(matches!(&denied, Error::PinRefused(name) if *name == profile.title));
    assert!(!denied.to_string().contains("4321"));
    let switched = session.switch_profile(profile, Some("1234"))?;
    assert_eq!(switched.user.name(), profile.title);
    let users = switched.friends()?;
    assert_eq!(users.iter().map(|u| u.id).collect::<Vec<_>>(), [81, 82, 83]);
    assert_eq!(users[0].name(), "Sam & Jo");
    assert_eq!(users[2].name(), "Jordan");
    let episodes = switched.children("202")?;
    assert_eq!(episodes[1].rating_key, "204");
    let details = switched.playback_details("204")?;
    let Some(mpx_protocol::MediaItem::Tv(next)) = details.next.as_deref() else {
        return Err("missing next season".into());
    };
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
    rt.state.shelves[0].items = movies(&origin)?;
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
    rt.click("player-settings");
    rt.frame(0.);
    rt.click("setting-playback-speed");
    rt.frame(0.);
    rt.click("speed-1.5");
    wait(&mut rt.state, |s| {
        s.player
            .as_ref()
            .is_some_and(|(_, t)| t.playback_rate == 1.5)
    })?;
    rt.frame(0.);
    rt.click("setting-quality");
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

/// How long a test waits for something that is sure to happen, before it calls it a hang.
const PATIENCE: Duration = Duration::from_secs(60);

/// The film that the fixture has on Home. The rooms, which arrive when they like, take the first row,
/// so where the film's own row is depends on how fast the computer is.
fn film_on_home(
    state: &mpx_desktop::state::DesktopState,
) -> Option<mpx_desktop::metadata::Metadata> {
    let mut titles = state
        .home_rows()
        .into_iter()
        .flat_map(|row| state.row_items(row));
    titles.find(|title| title.title == "First Light")
}

#[test]
fn downloads_survive_disconnected_launch_and_sync_on_reconnect() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    // Isolate the real credential, download and page stores without changing HOME
    // for other GStreamer and Rune tests running in parallel. GStreamer still reuses
    // its warm plugin registry from the parent's cache directory.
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
            .env("XDG_CACHE_HOME", home.path().join("cache"))
            .env("MPX_ISOLATED_DOWNLOAD_TEST", "1");
        if let Some(cache_home) = cache_home {
            let registry = format!("gstreamer-1.0/registry.{}.bin", std::env::consts::ARCH);
            command.env("GST_REGISTRY", cache_home.join(registry));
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
                "60",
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
        // Only a hang takes this long. A busy computer needs a good part of it to show a picture.
        let deadline = Instant::now() + PATIENCE;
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
    // What the server hears next. The app has to run meanwhile: its library opens from disk before the
    // server is there, and it speaks only after that.
    let heard = |rt: &mut rune::Runtime<DesktopState>| -> TestResult<String> {
        let deadline = Instant::now() + PATIENCE;
        loop {
            rt.state.poll_live();
            match rx.recv_timeout(Duration::from_millis(15)) {
                Ok(heard) => return Ok(heard),
                Err(_) if Instant::now() < deadline => {}
                Err(error) => return Err(error.into()),
            }
        }
    };
    let mut rt = launch()?;
    // Item actions live on the title's own page, not on Home.
    wait(&mut rt, |rt| film_on_home(&rt.state).is_some())?;
    assert!(rt.find("details-more").is_none());
    let movie = film_on_home(&rt.state).ok_or("no film")?;
    rt.update(|state, _| state.open_metadata(&movie));
    wait(&mut rt, |rt| {
        let view = rt.state.open_item();
        view.is_some_and(|view| view.page.target.is_some())
    })?;
    rt.frame(0.);
    rt.click("details-more");
    rt.frame(0.);
    rt.click("menu-download");
    wait(&mut rt, |rt| rt.find("play-download-0").is_some())?;
    drop(rt);
    let mut rt = launch()?;
    // plex.tv fails this time. What was open last shows all the same, and says so.
    wait(&mut rt, |rt| rt.find("server-gone").is_some())?;
    assert!(film_on_home(&rt.state).is_some());
    let home = rt.accessibility_json().to_string();
    assert!(home.contains("First Light"), "Home does not show its film");
    rt.click("sidebar-downloads");
    rt.frame(0.);
    assert!(rt.find("play-download-0").is_some());
    rt.click("play-download-0");
    wait(&mut rt, |rt| {
        rt.state
            .player
            .as_ref()
            .is_some_and(|(_, t)| t.presented_frames > 0)
    })?;
    // How far it has played by now depends on the computer, so the seek starts from a pause.
    rt.update(|s, _| s.toggle_playback());
    wait(&mut rt, |rt| rt.state.is_paused())?;
    let position =
        |rt: &rune::Runtime<DesktopState>| rt.state.player.as_ref().map(|(_, t)| t.position_ms);
    let paused_at = position(&rt).ok_or("no player")?;
    rt.update(|s, _| {
        s.seek_relative_ms(2200);
        s.handle_key(&rune::Key::Escape);
    });
    rt.frame(0.);
    assert!(rt.accessibility_json().to_string().contains("Resume"));
    drop(rt);
    let mut rt = launch()?;
    wait(&mut rt, |rt| !rt.state.shelves.is_empty())?;
    let offset = heard(&mut rt)?.parse::<u64>()?;
    assert!(
        offset.abs_diff(paused_at + 2200) < 500,
        "paused at {paused_at}, resumes at {offset}"
    );
    rt.frame(0.);
    rt.click("sidebar-downloads");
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
        s.seek_relative_ms(60_000);
        s.handle_key(&rune::Key::Escape);
    });
    // Watched to the end: one mark, and no report that would count a second view.
    assert_eq!(heard(&mut rt)?, "/:/scrobble");
    assert!(rx.recv_timeout(Duration::from_millis(500)).is_err());
    rt.frame(0.);
    rt.click("delete-download-0");
    rt.frame(0.);
    assert!(rt.find("play-download-0").is_none());
    drop(rt);
    client.connect_with_token("account")?.leave("room-1")?;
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
    assert_eq!(
        nav,
        [
            "nav-home",
            "nav-watchlist",
            "nav-pin-4",
            "nav-pin-2",
            "nav-live-tv",
            "nav-more"
        ]
    );
    assert!(rt.find("sidebar-downloads").is_some());
    assert!(rt.find("nav-rooms").is_none());
    assert!(rt.find("nav-library").is_none());
    // Active Watch Together rooms load alongside Home and have a row on it.
    wait(&mut rt, |s| !s.rooms().is_empty())?;
    assert!(rt.find("home-watch-together").is_some());
    assert!(rt.find("home-room-0").is_some());
    rt.click("nav-pin-4");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Catalog));
    assert_eq!(rt.state.shelves[rt.state.selection.0].title, "Anime");
    rt.click("library-pivot-library");
    wait(&mut rt, |s| s.library_count() == Some(1))?;
    let toggle_pin = |rt: &mut rune::Runtime<DesktopState>, key: &str, label: &str| -> TestResult {
        rt.click("nav-more");
        settle(rt);
        rt.click(&format!("sidebar-options-{key}"));
        rt.frame(0.);
        rt.find_by_role("menuitem", label)
            .map_err(|e| format!("{e:?}"))?;
        rt.click("menu-pin");
        rt.frame(0.);
        rt.click("nav-back");
        settle(rt);
        Ok(())
    };
    // Unpinned libraries are listed under More.
    toggle_pin(&mut rt, "10", "Pin")?;
    wait(&mut rt, |s| s.pinned_shelves().contains(&0))?;
    assert!(rt.find("nav-pin-10").is_some());
    let session = client.connect_with_token("account")?;
    let keys = || -> TestResult<Vec<String>> {
        Ok(session
            .fetch_pinned_sources()?
            .into_iter()
            .map(|p| p.directory_id)
            .collect())
    };
    assert_eq!(keys()?, ["4", "10", "10", "2", "88", "10"]);
    toggle_pin(&mut rt, "10", "Unpin")?;
    wait(&mut rt, |s| !s.pinned_shelves().contains(&0))?;
    assert_eq!(keys()?, ["4", "10", "10", "2", "88"]);
    assert!(rt.find("nav-pin-10").is_none());
    toggle_pin(&mut rt, "12", "Pin")?;
    wait(&mut rt, |s| s.status.contains("a problem right now"))?;
    assert!(rt.find("nav-pin-12").is_none());
    drop(rt);
    session.leave("room-1")?;
    server
        .join()
        .map_err(|_| "fixture thread panicked")?
        .map_err(|e| e.to_string())?;
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn section_hubs_collections_playlists_and_history() -> TestResult {
    use mpx_desktop::{catalog::PlaylistType, metadata::Metadata};
    let session = sign_in(&std::env::var("MPX_TEST_EMULATOR")?)?;
    // Keep history independent of the concurrent movie playback tests.
    session.timeline("204", "paused", 25_200, 120_000)?;
    let recent = || -> TestResult<bool> {
        Ok(session
            .continue_watching()?
            .is_some_and(|s| s.items.iter().any(|i| i.key() == "204")))
    };
    assert!(recent()?);
    assert!(
        session
            .section_hubs("2", 12)?
            .iter()
            .any(
                |hub| hub.hub_identifier.as_deref() == Some("show.inprogress.2")
                    && hub.items.iter().any(|e| e.rating_key == "204")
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
    assert_eq!(added.items.len(), 1);
    assert_eq!(added.items[0].rating_key, "101");
    let collections = session.collections("1")?;
    assert_eq!(collections[0].title, "Sci-Fi Classics");
    assert_eq!(collections[0].child_count, Some(2));
    assert!(session.collections("2")?.is_empty());
    let found = session.search("Sci-Fi Classics")?.items;
    assert_eq!(found.len(), 1);
    assert_eq!(found[0].rating_key, collections[0].rating_key);
    assert_eq!(found[0].captions(), ["2 items"]);
    let keys = |items: Vec<Metadata>| items.into_iter().map(|e| e.rating_key).collect::<Vec<_>>();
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
    let toggle_watchlist = |rt: &mut rune::Runtime<DesktopState>, label: &str| -> TestResult {
        wait(rt, "details-more", true)?;
        rt.click("details-more");
        rt.frame(0.);
        let row = rt
            .find_by_role("menuitem", label)
            .map_err(|e| format!("{e:?}"))?;
        rt.click(&row.key.ok_or("menu key")?);
        settle(rt);
        rt.click("nav-home");
        settle(rt);
        Ok(())
    };
    // This profile's Watchlist holds Afterglow. Taking it off and putting it back round-trips.
    let on_list = |rt: &rune::Runtime<DesktopState>| {
        let mut listed = rt.state.watchlist_items().into_iter();
        listed.any(|item| item.title == "Afterglow")
    };
    let wait_listed = |rt: &mut rune::Runtime<DesktopState>, listed: bool| -> TestResult {
        let deadline = Instant::now() + Duration::from_secs(12);
        while on_list(rt) != listed {
            rt.update(|s, _| {
                s.poll_live();
            });
            assert!(Instant::now() < deadline, "watchlist: {}", rt.state.status);
            std::thread::sleep(Duration::from_millis(20));
        }
        rt.frame(0.);
        Ok(())
    };
    wait_listed(&mut rt, true)?;
    let listed = rt.state.watchlist_items();
    let open = |rt: &mut rune::Runtime<DesktopState>, title: &str| -> TestResult {
        let home = rt.state.home_rows().into_iter();
        let home = home.flat_map(|row| rt.state.row_items(row));
        let mut items = listed.iter().cloned().chain(home);
        let item = items
            .find(|item| item.title == title)
            .ok_or("missing title")?;
        drop(items);
        rt.update(|state, _| state.open_metadata(&item));
        settle(rt);
        Ok(())
    };
    open(&mut rt, "Afterglow")?;
    toggle_watchlist(&mut rt, "Remove from Watchlist")?;
    wait_listed(&mut rt, false)?;
    open(&mut rt, "Afterglow")?;
    toggle_watchlist(&mut rt, "Add to Watchlist")?;
    wait_listed(&mut rt, true)?;

    rt.click("nav-pin-1");
    settle(&mut rt);
    for (pivot, ready) in [
        ("recommended", "hub-0"),
        ("library", "poster-grid"),
        ("categories", "category-0"),
        ("playlists", "playlist-801"),
        ("collections", "collection-901"),
    ] {
        rt.click(&format!("library-pivot-{pivot}"));
        wait(&mut rt, ready, true)?;
    }
    // A category opens the grid filtered to it.
    rt.click("library-pivot-categories");
    settle(&mut rt);
    rt.click("category-0");
    wait(&mut rt, "poster-grid", true)?;
    assert_eq!(rt.state.library_pivot, LibraryPivot::Library);
    assert!(accessibility_json_string(&rt).contains("Filtered"));

    open(&mut rt, "First Light")?;
    rt.click("details-more");
    rt.frame(0.);
    rt.click("menu-add-to-playlist");
    wait(&mut rt, "add-to-801", true)?;
    rt.ime(rune::Ime::Commit("Weekend".into()));
    rt.frame(0.);
    rt.click("playlist-create");
    settle(&mut rt);
    rt.click("crumb-0");
    settle(&mut rt);
    rt.click("library-pivot-playlists");
    let deadline = Instant::now() + Duration::from_secs(8);
    let id = loop {
        rt.update(|s, _| {
            s.poll_live();
        });
        rt.frame(0.);
        if let Ok(tile) = rt.find_by_role("button", "Playlist: Weekend") {
            break tile.key.ok_or("playlist key")?;
        }
        assert!(
            Instant::now() < deadline,
            "creating playlist: {}",
            rt.state.status
        );
        std::thread::sleep(Duration::from_millis(20));
    };
    rt.click(&id);
    wait(&mut rt, "playlist-item-0", true)?;
    rt.click("delete-playlist");
    rt.frame(0.);
    rt.click("confirm-delete");
    wait(&mut rt, &id, false)?;
    wait(&mut rt, "playlist-801", true)?;
    assert!(rt.find(&id).is_none());
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn a_channel_skips_back_and_returns_to_live() -> TestResult {
    use mpx_desktop::{build_app_spec, state::DesktopState};
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state = DesktopState::interactive(Client::new(Some(&origin))?);
    build_app_spec().setup.ok_or("setup")?(&mut rt.state, std::sync::Arc::new(|| {}));
    let poll = |rt: &mut rune::Runtime<DesktopState>| {
        rt.update(|s, _| {
            s.poll_live();
        });
        rt.frame(0.);
        std::thread::sleep(Duration::from_millis(20));
    };
    let wait = |rt: &mut rune::Runtime<DesktopState>,
                what: &str,
                ready: &dyn Fn(&rune::Runtime<DesktopState>) -> bool|
     -> TestResult {
        let deadline = Instant::now() + Duration::from_secs(20);
        while !ready(rt) {
            poll(rt);
            let tel = rt.state.player.as_ref().map(|(_, tel)| tel);
            assert!(
                Instant::now() < deadline,
                "waiting for {what}: {} {tel:?}",
                rt.state.status
            );
        }
        Ok(())
    };
    wait(&mut rt, "the channels", &|rt| {
        rt.state
            .shelves
            .iter()
            .flat_map(|shelf| &shelf.items)
            .any(|item| item.media_kind() == MediaKind::LiveTv)
    })?;
    let at = |rt: &rune::Runtime<DesktopState>, kind| {
        let shelves = rt.state.shelves.iter().enumerate();
        shelves
            .flat_map(|(shelf, s)| {
                s.items
                    .iter()
                    .enumerate()
                    .map(move |(tile, i)| (shelf, tile, i))
            })
            .find(|(_, _, item)| item.media_kind() == kind)
            .map(|(shelf, tile, _)| (shelf, tile))
    };
    let (shelf, tile) = at(&rt, MediaKind::LiveTv).ok_or("no channel")?;
    rt.update(|state, _| {
        // Real playback reaches the speakers of whoever runs this.
        state.set_volume(0);
        state.selection = (shelf, tile);
        state.play_selected();
    });
    let playing = |rt: &rune::Runtime<DesktopState>| {
        let (_, tel) = rt.state.player.as_ref()?;
        Some((tel.position_ms, tel.live_range_ms?))
    };
    let room_back = |rt: &rune::Runtime<DesktopState>, ms| {
        playing(rt).is_some_and(|(at, (oldest, _))| at >= oldest + ms)
    };
    wait(&mut rt, "ten seconds to go back through", &|rt| {
        room_back(rt, 15_000)
    })?;
    let (before, _) = playing(&rt).ok_or("not playing")?;
    rt.click("transport-seek-back");
    wait(&mut rt, "the skip back", &|rt| {
        playing(rt).is_some_and(|(at, _)| at + 5_000 < before)
    })?;
    // It plays on from there, rather than from where the channel was opened.
    let (landed, (oldest, _)) = playing(&rt).ok_or("not playing")?;
    assert!(landed > oldest, "{landed} {oldest}");
    wait(&mut rt, "playing on", &|rt| {
        playing(rt).is_some_and(|(at, _)| at > landed + 1_000)
    })?;
    for _ in 0..3 {
        rt.click("transport-seek-forward");
        let until = Instant::now() + Duration::from_millis(1_500);
        while Instant::now() < until {
            poll(&mut rt);
        }
    }
    let (after, (_, newest)) = playing(&rt).ok_or("not playing")?;
    assert!(after + 6_000 > newest, "{after} is not near live, {newest}");
    Ok(())
}
