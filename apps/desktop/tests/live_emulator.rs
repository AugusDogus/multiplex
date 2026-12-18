mod support;
use mpx_desktop::{
    DEFAULT_WINDOW_SIZE,
    headless::{accessibility_json_string, render_headless_png},
    headless_runtime,
    net::{Client, Session},
    syncplay_ws::Syncplay,
};
use mpx_protocol::MediaKind;
use std::time::{Duration, Instant};

type TestResult<T = ()> = Result<T, Box<dyn std::error::Error>>;

fn sign_in(origin: &str) -> TestResult<Session> {
    let client = Client::new(Some(origin))?;
    let pin = client.pin()?;
    assert!(client.poll(&pin)?.is_none());
    client.approve_local(&pin)?;
    Ok(client.poll(&pin)?.ok_or("PIN was not approved")?)
}

fn exercise(origin: &str) -> TestResult {
    let host = sign_in(origin)?;
    let guest = sign_in(origin)?;
    assert_eq!(host.endpoint.machine_identifier, "multiplex-local-pms");
    let catalog = host.catalog()?;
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
    let mut a = Syncplay::connect(&host, room)?;
    let mut b = Syncplay::connect(&guest, guest.join(&id)?)?;
    let deadline = Instant::now() + Duration::from_secs(5);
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
    a.chat("Lights down")?;
    a.react("CLAP")?;
    while b.state.social.last_reaction().is_none() {
        a.poll()?;
        b.poll()?;
        assert!(Instant::now() < deadline, "social relay timed out");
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
    assert_eq!(
        b.state.social.messages().back().map(|m| m.body.as_str()),
        Some("Lights down")
    );
    assert_eq!(
        b.state.social.last_reaction().map(|m| m.emoji.as_str()),
        Some("CLAP")
    );
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    rt.state.hydrate(catalog, b.state.clone());
    let dir = tempfile::tempdir()?;
    let report = render_headless_png(&mut rt, 1280, 720, &dir.path().join("live.png"))?;
    assert!(report.png_bytes > 4096 && report.distinct_rgb_samples >= 8);
    let tree = accessibility_json_string(&rt);
    assert!(tree.contains("First Light") && tree.contains("Viewer"));
    assert!(rt.find("room-chat").is_some());
    assert!(tree.contains("Lights down") && tree.contains("CLAP"));
    for tab in 1..=5 {
        rt.key(rune::KeyEvent {
            key: rune::Key::Text(tab.to_string()),
            mods: rune::Mods::default(),
        });
        rt.frame(1.0 / 60.0);
        assert_eq!(rt.state.active_kind, rt.state.shelves[tab - 1].kind);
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
fn plex_and_syncplay_over_loopback() -> TestResult {
    if let Ok(origin) = std::env::var("MPX_TEST_EMULATOR") {
        return exercise(&origin);
    }
    let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
    let origin = format!("http://{}", listener.local_addr()?);
    let server = std::thread::spawn(move || support::serve(listener));
    exercise(&origin)?;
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
    wait(&mut state, |s| s.shelves.len() == 5)?;
    state.handle_key(&Key::Text("r".into()));
    assert!(state.show_room_panel);
    state.handle_key(&Key::Text("n".into()));
    wait(&mut state, |s| s.room.lobby.everyone_present())?;
    let id = state.room.room_id.clone();
    state.handle_key(&Key::Text("c".into()));
    state.handle_key(&Key::Text("Desktop keyboard".into()));
    state.handle_key(&Key::Enter);
    state.handle_key(&Key::Text("f".into()));
    wait(&mut state, |s| s.room.social.last_reaction().is_some())?;
    assert_eq!(
        state.room.social.messages().back().map(|m| m.body.as_str()),
        Some("Desktop keyboard")
    );
    state.handle_key(&Key::Text("l".into()));
    wait(&mut state, |s| s.room.room_id.is_empty())?;
    state.handle_key(&Key::Text("j".into()));
    state.handle_key(&Key::Text(id.clone()));
    state.handle_key(&Key::Enter);
    wait(&mut state, |s| !s.room.room_id.is_empty())?;
    assert_eq!(state.room.room_id, id);
    Ok(())
}
