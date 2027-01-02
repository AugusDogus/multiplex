use super::*;
use crate::{
    live::{Controller, Update},
    metadata::Metadata,
    quality::Quality,
    state::{
        Menu, WatchTogetherState,
        tests::{TestResult, deliver, online},
    },
};

#[test]
fn player_controls_wake_and_tracks_follow_plex_selection() -> Result<(), Box<dyn std::error::Error>>
{
    let details = PlaybackDetails {
        streams: serde_json::from_value(serde_json::json!([
            {"id":1,"streamType":2,"language":"English"},
            {"id":2,"streamType":2,"language":"French","selected":1},
            {"id":3,"streamType":3,"language":"English","key":"/sidecar.vtt","forced":true},
            {"id":4,"streamType":3,"displayTitle":"English (MOV_TEXT)","hearingImpaired":1},
            {"id":5,"streamType":3,"displayTitle":"English (MOV_TEXT)","sdh":true,"selected":true}
        ]))?,
        ..Default::default()
    };
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    rt.state.cinema = Cinema::new(rune::NativeSurface::new(), details);
    rt.state.cinema.caption = Some("Still visible".into());
    let mut tel = rt.state.video.telemetry();
    tel.state = TransportState::Playing;
    rt.state.player = Some(("Test".into(), tel));
    rt.state.cinema.activity = Some(std::time::Instant::now() - std::time::Duration::from_secs(4));
    assert!(rt.state.update_chrome());
    rt.frame(0.);
    assert!(rt.find("player-fullscreen").is_none());
    assert!(rt.find("player-subtitle").is_some());
    rt.pointer_move(320., 240.);
    rt.frame(0.);
    assert!(rt.find("player-fullscreen").is_some());
    rt.click("player-fullscreen");
    assert!(rt.take_full_screen_request().is_some());
    rt.key(rune::KeyEvent {
        key: Key::Text("f".into()),
        mods: Default::default(),
    });
    rt.frame(0.);
    assert!(rt.take_full_screen_request().is_some());
    rt.click("player-settings");
    rt.frame(0.);
    // The menu opens on what is playing now.
    let tree = rt.accessibility_json().to_string();
    for line in [
        "Quality, Original",
        "Audio Stream, French",
        "Subtitles, English · SDH #2",
    ] {
        assert!(tree.contains(line), "missing {line}");
    }
    let checked = |rt: &rune::Runtime<DesktopState>| -> Vec<String> {
        let nodes = crate::headless::accessibility_dump(rt).nodes;
        nodes
            .iter()
            .filter(|(_, node)| node.toggled() == Some(rune::a11y::Toggled::True))
            .filter_map(|(_, node)| node.label().map(str::to_owned))
            .collect()
    };
    rt.click("setting-subtitles");
    rt.frame(0.);
    assert_eq!(checked(&rt), ["English · SDH #2", "Medium"]);
    let tree = rt.accessibility_json().to_string();
    assert!(tree.contains("English · Forced · External"));
    assert!(!tree.contains("MOV_TEXT"));
    Ok(())
}

#[test]
fn a_dropped_connection_keeps_the_player_on_screen() -> TestResult {
    let (mut rt, _commands, updates) = online()?;
    let mut room = WatchTogetherState::demo();
    room.phase = RoomPhase::Started;
    rt.state.player = Some(("Blade Runner 2049".into(), rt.state.video.telemetry()));
    deliver(&mut rt, &updates, Update::Room(Box::new(room.clone())))?;
    room.phase = RoomPhase::Reconnecting;
    deliver(&mut rt, &updates, Update::Room(Box::new(room)))?;
    assert!(rt.state.player_open());
    assert!(!rt.state.in_lobby());
    Ok(())
}

#[test]
fn holding_the_video_doubles_its_speed_except_in_a_room() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    rt.state.player = Some(("First Light".into(), rt.state.video.telemetry()));
    let holds = |rt: &mut rune::Runtime<DesktopState>| -> Vec<bool> {
        commands.try_iter().for_each(drop);
        rt.state.hold(true);
        rt.state.hold(true);
        rt.frame(0.);
        rt.state.hold(false);
        let sent = commands.try_iter().filter_map(|cmd| match cmd {
            Command::Hold(on) => Some(on),
            _ => None,
        });
        sent.collect()
    };
    assert_eq!(holds(&mut rt), [true, false]);
    let mut room = WatchTogetherState::demo();
    room.phase = RoomPhase::Started;
    rt.state.room = room;
    assert!(holds(&mut rt).is_empty());
    Ok(())
}

#[test]
fn auto_play_turns_off_and_is_sent_to_the_player() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    rt.state.player = Some(("First Light".into(), rt.state.video.telemetry()));
    rt.frame(0.);
    rt.click("player-settings");
    rt.frame(0.);
    rt.click("setting-auto-play");
    assert!(!rt.state.prefs.auto_play);
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::AutoPlay(false)))
    );
    Ok(())
}

#[test]
fn queue_actions_wait_for_something_of_the_same_kind_to_play() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    let movie = Metadata::from(&rt.state.shelves[0].items[1]);
    rt.state.load_item(&movie);
    assert!(!rt.state.can_queue(&movie));
    let mut tel = rt.state.video.telemetry();
    tel.media_kind = MediaKind::Tv;
    rt.state.player = Some(("Severance".into(), tel.clone()));
    assert!(rt.state.can_queue(&movie));
    rt.state
        .queue(&movie.rating_key, crate::live::QueueEnd::Next);
    assert!(commands.try_iter().any(|cmd| matches!(
        cmd,
        Command::Queue(item, crate::live::QueueEnd::Next) if item.key() == movie.rating_key
    )));
    tel.media_kind = MediaKind::Music;
    rt.state.player = Some(("Time".into(), tel));
    assert!(!rt.state.can_queue(&movie));
    Ok(())
}

#[test]
fn the_settings_say_what_a_subtitle_costs_that_the_server_draws_in() -> TestResult {
    let (mut rt, _commands, updates) = online()?;
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    let mut tel = rt.state.video.telemetry();
    tel.media_kind = MediaKind::Movie;
    rt.state.player = Some(("Heat".into(), tel));
    rt.state.expand_player();
    rt.state.cinema.details.streams = serde_json::from_value(serde_json::json!([
        {"id": 1, "streamType": 2, "codec": "truehd", "channels": 8},
        {"id": 2, "streamType": 2, "codec": "aac", "channels": 6},
        {"id": 3, "streamType": 2, "codec": "ac3", "channels": 2},
        {"id": 4, "streamType": 3, "codec": "pgs"}, {"id": 5, "streamType": 3, "codec": "srt"},
        {"id": 6, "streamType": 3, "codec": "vobsub", "key": "/library/streams/6"}
    ]))?;
    let mut notes = |audio, subtitle: Setting, quality| {
        for setting in [Setting::Audio(audio), subtitle, Setting::Quality(quality)] {
            updates.send(Update::Setting(setting))?;
        }
        let mut shown = |pane| {
            rt.update(|state, _| state.panel = Panel::Menu(Menu::Player(pane)));
            rt.frame(0.);
            rt.find("subtitle-loss").is_some()
        };
        let both = (shown(PlayerPane::Root), shown(PlayerPane::Subtitles));
        assert!(!shown(PlayerPane::Quality));
        assert_eq!(both.0, both.1);
        Ok::<_, Box<dyn std::error::Error>>(both.0)
    };
    let image = Setting::Subtitle(Some(0));
    assert!(notes(0, image, Quality::Original)?);
    assert!(notes(0, Setting::External(6), Quality::Original)?);
    assert!(!notes(1, image, Quality::Original)?, "AAC is passed on");
    assert!(!notes(2, image, Quality::Original)?, "it was stereo");
    assert!(!notes(0, Setting::Subtitle(Some(1)), Quality::Original)?);
    assert!(!notes(0, Setting::Subtitle(None), Quality::Original)?);
    assert!(!notes(0, image, Quality::P1080)?);
    updates.send(Update::Converted(true))?;
    assert!(!notes(0, image, Quality::Original)?, "converted anyway");
    Ok(())
}

#[test]
fn the_queue_opens_from_the_player_and_closes_when_it_empties() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    let movie = rt.state.shelves[0].items[1].clone();
    let mut tel = rt.state.video.telemetry();
    tel.media_kind = MediaKind::Movie;
    rt.state.player = Some(("Heat".into(), tel));
    rt.state.expand_player();
    rt.frame(0.);
    assert!(rt.find("player-queue").is_none());
    rt.click("player-minimize");
    rt.frame(0.);
    assert!(rt.state.is_docked() && rt.find("transport-close").is_some());
    // Between two titles of the queue nothing plays for a moment.
    let playing = rt.state.player.clone();
    updates.send(Update::Stopped)?;
    rt.frame(0.);
    rt.state.player = playing;
    rt.frame(0.);
    assert!(rt.state.is_docked());
    rt.click("transport-expand");
    rt.frame(0.);
    assert!(rt.state.player_open());

    updates.send(Update::Queue(vec![movie.clone(), movie.clone()]))?;
    rt.frame(0.);
    rt.frame(0.);
    // Queued titles play whatever Auto Play says.
    let next = rt.state.cinema.next(false).map(MediaItem::key);
    assert_eq!(next, Some(movie.key()));
    rt.click("player-queue");
    rt.frame(0.);
    rt.click("unqueue-1");
    rt.click("queue-0");
    let sent: Vec<_> = commands.try_iter().collect();
    assert!(
        sent.iter()
            .any(|cmd| matches!(cmd, Command::Unqueue(1, key) if key == movie.key()))
    );
    assert!(
        sent.iter()
            .any(|cmd| matches!(cmd, Command::PlayQueued(0, key) if key == movie.key()))
    );

    rt.state.panel = Panel::Menu(Menu::Player(PlayerPane::Queue));
    updates.send(Update::Queue(vec![]))?;
    rt.frame(0.);
    assert!(matches!(rt.state.panel, Panel::Closed));
    Ok(())
}

#[test]
fn a_channel_being_tuned_says_so_until_it_plays_or_fails() -> TestResult {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (controller, commands, updates) = Controller::test_channels();
    rt.state.mode = Mode::Online(controller);
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    let is_live = |item: &MediaItem| item.media_kind() == MediaKind::LiveTv;
    let live = rt
        .state
        .shelves
        .iter()
        .position(|shelf| shelf.items.iter().any(is_live))
        .ok_or("live shelf")?;
    let shelf = &mut rt.state.shelves[live];
    shelf.kind = MediaKind::LiveTv;
    shelf.items.retain(is_live);
    rt.state.open_library(Some(live));
    let now = crate::net::now_ms();
    let airing = serde_json::json!({
        "airingId": "a", "channelKey": "live-ch-4-1", "title": "Evening News",
        "subtitle": null, "seasonNumber": null, "episodeNumber": null,
        "startsAtMs": now - 60_000, "endsAtMs": now + 3_600_000, "isLive": true
    });
    rt.state.guide = vec![serde_json::from_value(airing)?];
    rt.frame(0.);
    let tuning = |rt: &rune::Runtime<DesktopState>| {
        rt.accessibility_json()
            .to_string()
            .contains("Tuning Evening News Live")
    };
    assert!(!tuning(&rt));
    rt.click("airing-a");
    rt.frame(0.);
    assert!(commands.try_iter().any(|c| matches!(c, Command::Play(_))));
    assert!(tuning(&rt));
    // A second press while waiting must not tune twice.
    rt.click("airing-a");
    assert!(!commands.try_iter().any(|c| matches!(c, Command::Play(_))));
    updates
        .send(Update::Status("No tuner".into()))
        .map_err(|_| "status")?;
    rt.update(|state, _| {
        state.poll_live();
    });
    rt.frame(0.);
    assert!(!tuning(&rt));
    Ok(())
}

#[test]
fn pressing_the_video_pauses_and_holding_it_plays_at_double_speed() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    rt.update(|state, _| {
        state.player = Some(("First Light".into(), state.video.telemetry()));
    });
    rt.frame(0.);
    let sent = || -> Vec<&str> {
        commands
            .try_iter()
            .filter_map(|cmd| match cmd {
                Command::Toggle => Some("toggle"),
                Command::Hold(true) => Some("hold"),
                Command::Hold(false) => Some("release"),
                _ => None,
            })
            .collect()
    };
    sent();
    let (x, y) = rt.find("video-press").ok_or("no video")?;
    rt.pointer_move(x, y);
    rt.pointer_down(x, y);
    rt.pointer_up(x, y);
    rt.frame(0.1);
    assert_eq!(sent(), ["toggle"]);

    rt.pointer_down(x, y);
    for _ in 0..10 {
        rt.frame(0.1);
    }
    assert!(rt.find("player-hold").is_some());
    rt.pointer_up(x, y);
    rt.frame(0.1);
    assert!(!rt.state.cinema.holding);
    assert_eq!(sent(), ["hold", "release"]);
    Ok(())
}

#[test]
fn a_wheel_turns_the_volume_and_a_channel_skips_only_where_it_can() -> TestResult {
    let mut state = DesktopState::demo();
    state.set_volume(50);
    state.scroll_volume(Some(1.0), 0.0);
    assert_eq!(state.audible_volume(), 60);
    state.scroll_volume(None, -3.0);
    assert_eq!(state.audible_volume(), 59);
    for _ in 0..12 {
        state.scroll_volume(Some(-1.0), 0.0);
    }
    assert_eq!((state.audible_volume(), state.muted), (0, true));

    let mut tel = state.video.telemetry();
    tel.media_kind = MediaKind::LiveTv;
    tel.duration_ms = 0;
    let mut resolve = |position_ms, delta| {
        tel.position_ms = position_ms;
        tel.live_range_ms = Some((2_000, 60_000));
        SeekTarget::Relative(delta).resolve(&tel)
    };
    assert_eq!(resolve(50_000, -SKIP_MS), Some(40_000));
    assert_eq!(resolve(8_000, -SKIP_MS), Some(2_000));
    assert_eq!(resolve(3_000, -SKIP_MS), None);
    assert_eq!(resolve(52_000, SKIP_MS), Some(60_000));
    assert_eq!(resolve(58_000, SKIP_MS), None);
    Ok(())
}

#[test]
fn play_shows_that_it_waits_for_the_server_and_asks_once() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let item: Metadata = serde_json::from_value(serde_json::json!({
        "ratingKey": "7", "type": "movie", "title": "Heat", "duration": 120_000,
        "Media": [{"Part": [{"key": "/library/parts/7/file.mp4"}]}]
    }))?;
    rt.state.open_metadata(&item);
    rt.frame(0.);
    commands.try_iter().for_each(drop);
    rt.click("details-play");
    rt.state.play_selected();
    let plays = commands.try_iter();
    let plays = plays.filter(|cmd| matches!(cmd, Command::Play(_)));
    assert_eq!(plays.count(), 1);
    assert!(rt.state.is_starting("7"));
    deliver(&mut rt, &updates, Update::Status("No answer.".into()))?;
    deliver(&mut rt, &updates, Update::PlayAnswered)?;
    assert!(!rt.state.is_starting("7"));
    rt.click("details-play");
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Play(_)))
    );
    Ok(())
}

#[test]
fn a_lost_stream_offers_to_try_again_on_the_player() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let tel = rt.state.video.telemetry();
    let title = || "First Light".to_owned();
    deliver(&mut rt, &updates, Update::Player(title(), tel, None))?;
    assert!(rt.find("player-trouble").is_none());
    let lost = || Update::Flow(Flow::Stopped("Playback stopped.".into()));
    deliver(&mut rt, &updates, lost())?;
    assert!(
        rt.accessibility_json()
            .to_string()
            .contains("Playback stopped.")
    );
    commands.try_iter().for_each(drop);
    rt.click("player-try-again");
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Reopen))
    );
    // One press is enough until it is answered.
    rt.frame(0.);
    rt.click("player-try-again");
    assert!(commands.try_iter().next().is_none());
    // The server is still gone: the button is there for another go.
    deliver(&mut rt, &updates, lost())?;
    rt.click("player-try-again");
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Reopen))
    );
    deliver(&mut rt, &updates, Update::Flow(Flow::Playing))?;
    assert!(rt.find("player-trouble").is_none());
    Ok(())
}

#[test]
fn a_song_plays_in_the_bar_with_the_rest_of_its_album_and_names_its_artist() -> TestResult {
    use crate::{
        catalog::ItemPage,
        metadata::{Kind, Metadata},
        state::{ItemView, Load, Page},
    };
    let (mut rt, commands, updates) = online()?;
    let song = |key: &str, title: &str| -> Result<Metadata, serde_json::Error> {
        serde_json::from_value(serde_json::json!({
            "ratingKey": key, "type": "track", "title": title, "duration": 200_000,
            "parentTitle": "Signals", "grandparentTitle": "The Oscillators",
            "Media": [{"container": "mp3", "audioCodec": "mp3", "Part": [{"key": format!("/{key}.mp3")}]}]
        }))
    };
    let songs = vec![song("1", "One")?, song("2", "Two")?, song("3", "Three")?];
    let view = ItemView {
        page: ItemPage {
            item: Metadata::named(Kind::Album, "album", "Signals"),
            children: songs.clone(),
            target: None,
        },
        load: Load::Ready,
        is_early: false,
    };
    rt.state.item_views.insert("album".into(), view);
    rt.state.pages.push(Page::Item("album".into()));
    rt.frame(0.);
    rt.click("track-1");
    let sent = commands.try_iter().find_map(|command| match command {
        Command::PlaySongs(list, place) => Some((list.len(), place)),
        _ => None,
    });
    assert_eq!(sent, Some((3, 1)));

    let playing = songs[1].clone().playable("").ok_or("a song")?;
    let details = PlaybackDetails {
        item: Some(Box::new(Metadata::from(&playing))),
        ..Default::default()
    };
    let mut tel = rt.state.video.telemetry();
    tel.media_kind = MediaKind::Music;
    tel.state = TransportState::Playing;
    tel.presented_frames = 0;
    updates.send(Update::Details(details, rune::NativeSurface::new()))?;
    updates.send(Update::Player("Two".into(), tel, None))?;
    rt.update(|state, _| {
        state.poll_live();
    });
    rt.frame(0.);
    // The page stays, with the song in a bar under it.
    assert!(rt.state.is_docked());
    let words = |rt: &rune::Runtime<DesktopState>| rt.accessibility_json().to_string();
    assert!(words(&rt).contains("The Oscillators · Signals"));
    rt.update(|state, _| state.expand_player());
    rt.frame(0.);
    for shown in ["player-song-line", "player-cover", "transport-next"] {
        assert!(rt.find(shown).is_some(), "{shown}");
    }
    // There is no picture to wait for.
    assert!(rt.find("player-buffering").is_none());
    rt.click("transport-previous");
    assert!(commands.try_iter().any(|c| matches!(c, Command::Previous)));
    Ok(())
}
