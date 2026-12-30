//! Two desktops in one Watch Together room, against a running `@multiplex/emulate`: they go on to the
//! next episode together, or stay behind and follow. Runs without a window. Cut off the sound, see
//! the README.
use mpx_desktop::{
    DEFAULT_WINDOW_SIZE, build_app_spec, headless_runtime,
    net::{Client, Session},
    state::{DesktopState, RoomPhase},
};
use rune::{Key, Runtime};
use std::time::{Duration, Instant};

type TestResult<T = ()> = Result<T, Box<dyn std::error::Error>>;
type App = Runtime<DesktopState>;

const FIRST: &str = "203";
const SECOND: &str = "204";
/// Episodes of the emulator are two minutes long.
const LENGTH_MS: u64 = 120_000;

fn step(app: &mut App) {
    app.update(|state, _| {
        state.poll_live();
    });
    app.frame(0.02);
}

/// Runs both apps until `holds`, or says what they were doing.
fn until(
    apps: &mut [App; 2],
    what: &str,
    seconds: u64,
    mut holds: impl FnMut(&[App; 2]) -> bool,
) -> TestResult {
    let began = Instant::now();
    while !holds(apps) {
        for app in apps.iter_mut() {
            step(app);
        }
        if began.elapsed() > Duration::from_secs(seconds) {
            let seen = apps.each_ref().map(|app| {
                let s = &app.state;
                let at = s
                    .player
                    .as_ref()
                    .map(|(_, t)| (t.media_key.clone(), t.state, t.position_ms));
                (s.room.room_id.clone(), s.room.phase, at, s.status.clone())
            });
            return Err(format!("waited for {what}: {seen:?}").into());
        }
        std::thread::sleep(Duration::from_millis(15));
    }
    Ok(())
}

fn run_for(apps: &mut [App; 2], ms: u64) -> TestResult {
    let began = Instant::now();
    until(apps, "time", 60, |_| {
        began.elapsed() > Duration::from_millis(ms)
    })
}

fn plays(app: &App, key: &str) -> bool {
    let playing = |t: &mpx_desktop::playback::PlaybackTelemetry| {
        t.media_key == key && t.state == mpx_desktop::playback::TransportState::Playing
    };
    app.state.room.phase == RoomPhase::Started
        && app
            .state
            .player
            .as_ref()
            .is_some_and(|(_, t)| playing(t) && t.presented_frames > 0)
}

fn position(app: &App) -> u64 {
    app.state.player.as_ref().map_or(0, |(_, t)| t.position_ms)
}

fn account(origin: &str) -> TestResult<Session> {
    let client = Client::new(Some(origin))?;
    let pin = client.pin()?;
    client.approve_local(&pin)?;
    Ok(client.poll(&pin)?.ok_or("PIN was not approved")?)
}

/// A signed-in app, with the account it uses.
fn app(origin: &str) -> TestResult<App> {
    let mut app = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    app.state = DesktopState::interactive(Client::new(Some(origin))?);
    build_app_spec().setup.ok_or("no setup")?(&mut app.state, std::sync::Arc::new(|| {}));
    Ok(app)
}

/// Both watch the first episode together, `before_end_ms` before its end. The first one made the room.
fn watching(origin: &str, before_end_ms: u64) -> TestResult<[App; 2]> {
    let first = account(origin)?.library_item(FIRST)?;
    let mut apps = [app(origin)?, app(origin)?];
    until(&mut apps, "both libraries", 15, |apps| {
        apps.iter().all(|app| !app.state.shelves.is_empty())
    })?;
    apps[0].state.open_metadata(&(&first).into());
    until(&mut apps, "the episode's page", 10, |[host, _]| {
        host.state
            .featured_item()
            .is_some_and(|item| item.key() == FIRST)
    })?;
    apps[0].state.handle_key(&Key::Text("n".into()));
    until(&mut apps, "the room", 10, |[host, _]| {
        !host.state.room.room_id.is_empty()
    })?;
    let id = apps[0].state.room.room_id.clone();
    apps[1].state.join_room(&id);
    until(&mut apps, "both in the lobby", 10, |apps| {
        apps.iter().all(|app| {
            app.state.room_can_start() && app.state.room.participants.iter().all(|p| p.is_ready)
        })
    })?;
    apps[1].state.start_room();
    until(&mut apps, "the first episode", 10, |apps| {
        apps.iter().all(|app| plays(app, FIRST))
    })?;
    let to = LENGTH_MS - before_end_ms;
    apps[0]
        .state
        .seek_relative_ms(i64::try_from(to)? - i64::try_from(position(&apps[0]))?);
    until(&mut apps, "both near the end", 15, |apps| {
        apps.iter()
            .all(|app| plays(app, FIRST) && position(app) + 1_000 >= to)
    })?;
    Ok(apps)
}

fn together(apps: &mut [App; 2], before: &str) -> TestResult {
    until(apps, "both in the next episode", 25, |apps| {
        apps.iter().all(|app| plays(app, SECOND))
    })?;
    run_for(apps, 1_500)?;
    let [one, other] = apps.each_ref().map(|app| app.state.room.room_id.clone());
    assert_eq!(one, other, "they are in two rooms");
    assert_ne!(one, before);
    let apart = position(&apps[0]).abs_diff(position(&apps[1]));
    assert!(apart < 600, "{apart} ms apart");
    println!("    {apart} ms apart, at {} ms", position(&apps[0]));
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn at_the_end_both_go_on_in_one_new_room_and_leave_the_old_one() -> TestResult {
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    let mut apps = watching(&origin, 8_000)?;
    let before = apps[0].state.room.room_id.clone();
    // The credits have begun, so the card is up. It counts down over the last five seconds only.
    assert!(apps[0].find("up-next-countdown").is_none());
    until(&mut apps, "the card with its countdown", 10, |apps| {
        apps.iter()
            .all(|app| app.find("up-next-countdown").is_some())
    })?;
    together(&mut apps, &before)?;
    // Nobody is in the old room any more, so Plex has ended it.
    let gone = account(&origin)?.room(&before);
    assert!(matches!(gone, Err(mpx_desktop::net::Error::Status(_, 404))));
    // Leaving takes out only who leaves.
    let next = apps[0].state.room.room_id.clone();
    apps[0].state.handle_key(&Key::Text("l".into()));
    until(&mut apps, "the host to be out", 5, |[host, _]| {
        host.state.room.room_id.is_empty()
    })?;
    run_for(&mut apps, 1_000)?;
    assert!(plays(&apps[1], SECOND) && apps[1].state.room.room_id == next);
    // Quitting is not leaving: the room is still there, for the one who quit.
    let stranger = account(&origin)?;
    drop(apps);
    std::thread::sleep(Duration::from_millis(500));
    let kept = stranger.room(&next);
    assert!(matches!(kept, Err(mpx_desktop::net::Error::Status(_, 403))));
    Ok(())
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn play_now_takes_along_whoever_is_offered_the_card() -> TestResult {
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    // Long before anything plays by itself, had the guest not pressed it.
    let mut apps = watching(&origin, 6_500)?;
    let before = apps[0].state.room.room_id.clone();
    until(&mut apps, "the card", 10, |apps| {
        apps.iter().all(|app| app.find("next-play").is_some())
    })?;
    apps[1].click("next-play");
    until(&mut apps, "the guest in the next room", 6, |[_, guest]| {
        guest.state.room.room_id != before
    })?;
    together(&mut apps, &before)
}

#[test]
#[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
fn whoever_cancels_or_closes_the_player_stays_and_can_follow() -> TestResult {
    let origin = std::env::var("MPX_TEST_EMULATOR")?;
    for cancels in [true, false] {
        let mut apps = watching(&origin, 7_000)?;
        let before = apps[0].state.room.room_id.clone();
        if cancels {
            until(&mut apps, "the card", 10, |[_, guest]| {
                guest.find("next-dismiss").is_some()
            })?;
            apps[1].click("next-dismiss");
        } else {
            apps[1].state.handle_key(&Key::Escape);
        }
        until(
            &mut apps,
            "the host in the next episode",
            25,
            |[host, _]| plays(host, SECOND),
        )?;
        assert_eq!(apps[1].state.room.room_id, before, "taken along");
        assert!(!plays(&apps[1], SECOND));
        if cancels {
            apps[1].state.handle_key(&Key::Escape);
        }
        apps[1].state.open_rooms();
        until(&mut apps, "word of the others", 10, |[_, guest]| {
            guest.find("room-follow").is_some()
        })?;
        apps[1].click("room-follow");
        together(&mut apps, &before)?;
        for app in &mut apps {
            app.state.handle_key(&Key::Text("l".into()));
        }
        run_for(&mut apps, 500)?;
    }
    Ok(())
}
