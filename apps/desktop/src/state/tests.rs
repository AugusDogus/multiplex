//! State transitions, driven through the headless view where a control is involved.
use super::*;
use crate::{
    catalog::{Collection, Watchlist},
    live::{ListSource, Opening, SectionContent},
    reach::{Choice, Next, Reaching, Unreached, Why},
};
#[test]
fn removal_clears_resume_without_changing_watched() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let movie = rt.state.shelves[0].items[0].clone();
    let key = movie.key().to_owned();
    rt.state.watched.insert(key.clone());
    rt.state.shelves.push(LibraryShelf {
        shelf_id: "recent".into(),
        title: "Continue Watching".into(),
        kind: MediaKind::Movie,
        items: vec![movie],
    });
    let recent = rt.state.shelves.len() - 1;
    rt.update(|state, _| state.select_tile(recent, 0));
    rt.frame(0.);
    rt.click("details-more");
    rt.frame(0.);
    rt.click("menu-remove-recent");
    assert!(commands.try_iter().any(
        |cmd| matches!(cmd, Command::Library(_, LibraryCommand::RemoveRecent(k)) if k == key)
    ));
    let resume = |rt: &rune::Runtime<DesktopState>| {
        let view = rt.state.open_item().ok_or("no open title")?;
        Ok::<_, &str>(view.page.item.resume_ms())
    };
    assert!(resume(&rt)? > 0);
    deliver(&mut rt, &updates, Update::RemovedRecent(key.clone()))?;
    assert!(rt.state.watched.contains(&key));
    assert!(rt.state.recent().is_none());
    // Its page stays open, now starting from the beginning.
    assert_eq!(resume(&rt)?, 0);
    assert_eq!(rt.find_by_role("button", "Play").err(), None);
    Ok(())
}

#[test]
fn stale_section_and_watchlist_updates_do_not_repopulate_the_new_catalog() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let state = &mut rt.state;
    let old = Arc::downgrade(&state.library.request);
    state.load_library();
    let old_watchlist = Arc::downgrade(&state.watchlist_request);
    state.load_watchlist();
    let Some(Command::Watchlist(current)) = commands.try_iter().last() else {
        return Err("watchlist request".into());
    };
    let list = |key: &str| Watchlist {
        items: ["here", key]
            .map(|key| WatchlistItem {
                rating_key: key.into(),
                kind: "movie".into(),
                title: "Orbit".into(),
                year: None,
                thumb: None,
            })
            .into(),
        titles: [(
            "here".into(),
            Metadata::named(crate::metadata::Kind::Movie, "7", "Orbit"),
        )]
        .into(),
        error: None,
    };
    let stale = SectionContent::Collections(Ok(vec![Collection {
        rating_key: "901".into(),
        title: "Old collection".into(),
        child_count: Some(1),
        thumb: None,
    }]));
    for update in [
        Update::Watchlist(current, Ok(list("current"))),
        Update::Watchlist(old_watchlist, Ok(list("old"))),
        Update::Section(old, stale),
    ] {
        deliver(&mut rt, &updates, update)?;
    }
    let state = &mut rt.state;
    assert_eq!(state.library.collections.iter().flatten().count(), 0);
    assert_eq!(state.watchlist[1].rating_key, "current");
    // Nothing on this server matches it, so it opens as a Watchlist title.
    state.open_watchlist_item(1);
    assert!(matches!(state.panel, Panel::Watchlist(_)));
    // One the server has opens as that server's own title, and is marked with it.
    state.apply_watched("7", true);
    assert!(state.row_items(HomeRow::Watchlist)[0].is_watched());
    state.open_watchlist_item(0);
    assert!(matches!(state.page(), Some(Page::Item(key)) if key == "7"));
    Ok(())
}

#[test]
fn room_navigation_and_lobby_controls_use_the_selected_seat()
-> Result<(), Box<dyn std::error::Error>> {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (control, commands, updates) = Controller::test_channels();
    rt.state.mode = Mode::Online(control);
    rt.state.server_name = Some("Home".into());
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    rt.state.open_rooms();
    let Command::Rooms(request) = commands.try_recv()? else {
        return Err("expected a rooms request".into());
    };
    let rooms = serde_json::from_value(serde_json::json!([
        {"id":"one","title":"First Light"},{"id":"two","title":"Orbit"}
    ]))?;
    updates
        .send(Update::Rooms(request, Ok(rooms)))
        .map_err(|_| "rooms")?;
    rt.update(|state, _| {
        state.poll_live();
    });
    rt.frame(0.);
    rt.state.handle_key(&Key::Down);
    rt.state.handle_key(&Key::Enter);
    assert!(matches!(commands.try_recv()?, Command::Join(id) if id=="two"));
    rt.click("join-room-button-0");
    assert!(matches!(commands.try_recv()?, Command::Join(id) if id=="one"));

    let mut room = WatchTogetherState::demo();
    room.phase = RoomPhase::Lobby;
    room.local_user_id = 1002;
    room.syncplay = SyncplayMachine::new("desktop", 0, true, 0, 0, DriftConfig::default());
    rt.state.room = room;
    rt.state.player = Some(("First Light".into(), rt.state.video.telemetry()));
    rt.state.handle_key(&Key::Enter);
    rt.state.handle_key(&Key::Text(" ".into()));
    assert!(commands.try_recv().is_err());
    rt.state.room.local_user_id = 1001;
    rt.state.room.participants[1].is_ready = false;
    rt.state.handle_key(&Key::Text(" ".into()));
    assert!(commands.try_recv().is_err());
    rt.state.room.participants[1].is_ready = true;
    rt.state.handle_key(&Key::Enter);
    assert!(matches!(commands.try_recv()?, Command::Pause(false)));

    rt.update(|s, _| s.expand_player());
    rt.frame(0.);
    rt.click("room-invite");
    assert!(matches!(commands.try_recv()?, Command::Friends));
    updates
        .send(Update::Friends(serde_json::from_value(
            serde_json::json!([
                {"id":1002,"title":"Maya"},{"id":3,"title":"Kim"},{"id":4,"title":"Jules"}
            ]),
        )?))
        .map_err(|_| "friends")?;
    rt.update(|state, _| {
        state.poll_live();
    });
    rt.frame(0.);
    assert!(rt.find("friend-1002").is_none());
    assert!(rt.find("friend-3").is_some());
    rt.click("friend-3");
    rt.frame(0.);
    rt.click("friend-4");
    rt.frame(0.);
    assert!(rt.find_by_role("button", "Invite 2").is_ok());
    for key in [Key::Text("m".into()), Key::Right, Key::Text("l".into())] {
        rt.state.handle_key(&key);
    }
    assert!(commands.try_recv().is_err());
    rt.click("friends-confirm");
    let Command::Invite(id, users) = commands.try_recv()? else {
        return Err("missing invitations".into());
    };
    assert_eq!(id, rt.state.room.room_id);
    assert_eq!(users.iter().map(|u| u.id).collect::<Vec<_>>(), [3, 4]);
    // Two friends who may never come do not hold up the people already here.
    let could_start = rt.state.room_can_start();
    rt.state.room.invited(&users);
    assert_eq!(rt.state.room_can_start(), could_start);
    assert!(!rt.state.room.lobby.everyone_present());
    Ok(())
}

#[test]
fn start_waits_for_everyone_here_and_nobody_else() {
    let mut state = DesktopState::demo();
    state.room.phase = RoomPhase::Lobby;
    let host = state.room.local_user_id;
    for seat in &mut state.room.participants {
        seat.is_host = seat.plex_user_id == host;
        seat.is_present = true;
        seat.is_ready = true;
    }
    assert!(state.room_can_start());
    let guest = state.room.participants.iter().position(|p| !p.is_host);
    let guest = guest.unwrap_or_default();
    state.room.participants[guest].is_ready = false;
    assert!(!state.room_can_start(), "a guest here is still buffering");
    state.room.participants[guest].is_present = false;
    assert!(
        state.room_can_start(),
        "a guest who never came is not waited for"
    );
    state.room.local_user_id = state.room.participants[guest].plex_user_id;
    assert!(!state.room_can_start(), "only the host starts");
}

#[test]
fn only_video_can_create_rooms() {
    let mut state = DesktopState::demo();
    state.mode = Mode::Snapshot;
    state.room = WatchTogetherState::empty("desktop", &[]);
    let mixed = state.shelves[1].items.clone();
    for item in mixed {
        let video = matches!(item.media_kind(), MediaKind::Movie | MediaKind::Tv);
        state.open_metadata(&(&item).into());
        state.status.clear();
        state.watch_together(Some(item));
        if !video {
            assert_eq!(state.status, "Choose a movie or episode first.");
        }
        assert_eq!(matches!(state.panel, Panel::Friends { .. }), video);
        state.panel = Panel::Closed;
    }
}

#[test]
fn an_episode_leads_back_to_the_library_it_is_in() {
    let mut state = DesktopState::demo();
    state.mode = Mode::Snapshot;
    let anime = state.shelves.len();
    state.shelves.push(LibraryShelf {
        shelf_id: "4".into(),
        title: "Anime".into(),
        kind: MediaKind::Tv,
        items: vec![],
    });
    state.shows.insert("4".into(), vec![show("series", 10, 0)]);
    let episode = |section: Option<&str>, series: &str| -> Metadata {
        serde_json::from_value(serde_json::json!({
            "ratingKey": "e1", "type": "episode", "title": "One",
            "librarySectionID": section, "grandparentRatingKey": series
        }))
        .unwrap_or_default()
    };
    // The library the server names wins, then the one that lists the series.
    let library = |item: &Metadata| state.item_library(item);
    assert_eq!(library(&episode(Some("4"), "elsewhere")), Some(anime));
    assert_eq!(library(&episode(Some("99"), "series")), Some(anime));
    assert_eq!(library(&episode(None, "series")), Some(anime));
    // Nothing says which of two TV libraries this one is in, so none is named.
    assert_eq!(library(&episode(None, "elsewhere")), None);
}

#[test]
fn search_opens_titles_here_or_on_the_server_that_has_them() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    rt.state.machine_id = Some("here".into());
    let page = || crate::catalog::SearchPage {
        items: vec![Metadata::named(
            crate::metadata::Kind::Movie,
            "7",
            "First Light",
        )],
        people: vec![],
    };
    for (machine, screen) in [
        ("here", Screen::Rooms),
        ("there", Screen::Library(LibraryTab::Downloads)),
    ] {
        rt.state.pages.clear();
        rt.state.screen = screen;
        rt.state.search_for("first");
        let request = commands.try_iter().find_map(|cmd| match cmd {
            Command::Search(request, query) if query == "first" => Some(request),
            _ => None,
        });
        let request = request.ok_or("search request")?;
        let found = Update::Found(request, machine.into(), Ok(page()));
        deliver(&mut rt, &updates, found)?;
        // No action matches, so the title is the first row.
        rt.state.handle_key(&Key::Enter);
        assert!(matches!(rt.state.panel, Panel::Closed));
        if machine == "here" {
            assert_eq!(rt.state.active_title, "First Light");
            assert!(rt.state.open_item().is_some());
        } else {
            assert!(rt.state.open_item().is_none());
            assert!(commands.try_iter().any(|cmd| matches!(
                cmd,
                Command::OpenElsewhere(server, Opening::Item(item))
                    if server == "there" && item.rating_key == "7"
            )));
        }
    }
    Ok(())
}

#[test]
fn a_found_collection_opens_its_titles_on_the_server_that_has_it() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    rt.state.machine_id = Some("here".into());
    for machine in ["here", "there"] {
        rt.state.search_for("heists");
        let request = commands.try_iter().find_map(|cmd| match cmd {
            Command::Search(request, _) => Some(request),
            _ => None,
        });
        let request = request.ok_or("search request")?;
        let page = crate::catalog::SearchPage {
            items: vec![Metadata::named(
                crate::metadata::Kind::Collection,
                "901",
                "Heists",
            )],
            people: vec![],
        };
        deliver(
            &mut rt,
            &updates,
            Update::Found(request, machine.into(), Ok(page)),
        )?;
        rt.state.handle_key(&Key::Enter);
        if machine == "there" {
            let elsewhere = commands.try_iter().find_map(|cmd| match cmd {
                Command::OpenElsewhere(server, open) if server == "there" => Some(open),
                _ => None,
            });
            rt.state.machine_id = Some("there".into());
            rt.state.pages.clear();
            rt.state.open_now(elsewhere.ok_or("switch to the server")?);
        }
        assert!(matches!(
            rt.state.page(),
            Some(Page::Titles { title, .. }) if title == "Heists"
        ));
        assert!(commands.try_iter().any(|cmd| matches!(
            cmd,
            Command::List(_, ListSource::Collection(key)) if key == "901"
        )));
    }
    Ok(())
}

#[test]
fn a_search_drops_answers_to_what_was_typed_before() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    rt.state.search_for("one");
    rt.state.search_for("two");
    let requests: Vec<_> = commands
        .try_iter()
        .filter_map(|cmd| match cmd {
            Command::Search(request, _) => Some(request),
            _ => None,
        })
        .collect();
    let [old, new] = &requests[..] else {
        return Err("two searches".into());
    };
    let page = || crate::catalog::SearchPage {
        items: vec![Metadata::named(crate::metadata::Kind::Movie, "1", "One")],
        people: vec![],
    };
    deliver(
        &mut rt,
        &updates,
        Update::Found(old.clone(), "a".into(), Ok(page())),
    )?;
    let hits = |rt: &rune::Runtime<DesktopState>| {
        rt.state
            .search_palette()
            .map(|p| (p.hits.len(), p.searching, p.failed))
    };
    assert_eq!(hits(&rt), Some((0, true, false)));
    // One server failing is not a failed search. Every server failing is.
    let failure = Err(crate::net::Error::Discovery);
    deliver(
        &mut rt,
        &updates,
        Update::Found(new.clone(), "a".into(), failure),
    )?;
    deliver(&mut rt, &updates, Update::SearchDone(new.clone()))?;
    assert_eq!(hits(&rt), Some((0, false, true)));
    Ok(())
}

/// A signed-out app, with what it asks of the worker.
fn signed_out() -> Result<Live, Box<dyn std::error::Error>> {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (control, commands, updates) = Controller::test_channels();
    rt.state = DesktopState::interactive(Client::new(None)?);
    rt.state.mode = Mode::Online(control);
    rt.frame(0.);
    Ok((rt, commands, updates))
}

fn reads(rt: &rune::Runtime<DesktopState>, words: &str) -> bool {
    rt.accessibility_json().to_string().contains(words)
}

const PAGE: &str = "https://app.plex.tv/auth#?clientID=here&code=strong";

#[test]
fn an_expired_sign_in_can_be_tried_again_by_key_and_button() -> TestResult {
    let (mut rt, commands, updates) = signed_out()?;
    for keyboard in [true, false] {
        rt.state.sign_in = Some(SignIn::InBrowser {
            address: PAGE.into(),
            browser: Browser::Opened,
        });
        deliver(&mut rt, &updates, Update::SignIn(SignIn::Expired))?;
        assert!(reads(&rt, "This sign-in expired") && reads(&rt, "Try Again"));
        if keyboard {
            rt.state.handle_key(&Key::Enter);
        } else {
            rt.click("sign-in-start");
        }
        assert!(matches!(commands.try_recv()?, Command::SignIn));
        assert_eq!(rt.state.sign_in, Some(SignIn::Opening(None)));
    }
    Ok(())
}

#[test]
fn one_press_opens_the_page_and_the_window_comes_back_signed_in() -> TestResult {
    let (mut rt, commands, updates) = signed_out()?;
    // The sign-in card replaces the whole shell.
    assert!(reads(&rt, "Continue with Plex") && !reads(&rt, "plex.tv/link"));
    assert!(rt.find("multiplex-sidebar").is_none() && rt.find("live-status").is_none());
    // A page nobody asked for stays closed.
    deliver(&mut rt, &updates, Update::SignInPage(PAGE.into()))?;
    assert!(rt.take_url_requests().is_empty());

    rt.click("sign-in-start");
    assert!(matches!(commands.try_recv()?, Command::SignIn));
    // The worker's first word does not undo a press that was faster.
    deliver(&mut rt, &updates, Update::SignIn(SignIn::Welcome))?;
    deliver(&mut rt, &updates, Update::SignInPage(PAGE.into()))?;
    rt.frame(0.);
    assert_eq!(rt.take_url_requests(), [PAGE]);
    assert!(reads(&rt, "Finish signing in on Plex") && reads(&rt, "Waiting for Plex sign-in"));
    assert!(!reads(&rt, "could not be opened"));
    rt.frame(1.);
    assert!(rt.take_url_requests().is_empty(), "opened by itself");
    rt.click("sign-in-open");
    rt.frame(1.);
    assert_eq!(rt.take_url_requests(), [PAGE]);

    assert!(!rt.state.comes_back);
    updates
        .send(waiting_for(None, Next::Trying))
        .map_err(|_| "signed in")?;
    rt.state.poll_live();
    assert!(rt.state.comes_back);
    rt.frame(1.);
    assert!(!rt.state.comes_back, "asks for the front only once");
    // A server that is tried again later takes nobody away from another window.
    updates
        .send(waiting_for(Some(Why::Server), Next::Waiting(3)))
        .map_err(|_| "waiting")?;
    rt.state.poll_live();
    assert!(!rt.state.comes_back);
    Ok(())
}

#[test]
fn a_browser_that_does_not_open_leaves_a_link_to_copy() -> TestResult {
    let (mut rt, _commands, updates) = signed_out()?;
    rt.click("sign-in-start");
    deliver(&mut rt, &updates, Update::SignInPage(PAGE.into()))?;
    rt.frame(0.);
    // An answer about an earlier page says nothing about this one.
    rt.update(|state, _| state.browser_answered("https://app.plex.tv/old", false));
    rt.frame(0.);
    assert!(rt.find("sign-in-error").is_none());
    rt.update(|state, _| state.browser_answered(PAGE, false));
    rt.frame(0.);
    assert!(rt.find("sign-in-error").is_some() && reads(&rt, "could not be opened"));
    let board = rune::clipboard::memory();
    rt.use_clipboard(&board);
    rt.click("sign-in-copy");
    rt.frame(0.);
    assert_eq!(board.content().as_ref().map(|c| c.text()), Some(PAGE));
    assert!(reads(&rt, "Copied"));
    // Trying again takes the warning down.
    rt.click("sign-in-open");
    rt.frame(0.);
    assert!(rt.find("sign-in-error").is_none());
    Ok(())
}

#[test]
fn search_shortcuts_respect_text_entry_and_help_captures_keys() {
    use rune::{KeyEvent, Mods};
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    rt.state.mode = Mode::Snapshot;
    rt.state.server_name = Some("Plex".into());
    rt.frame(0.);
    for (key, mods) in [
        (Key::Command('k'), Mods::CMD),
        (Key::Text("k".into()), Mods::CTRL),
        (Key::Text("/".into()), Mods::NONE),
    ] {
        rt.key(KeyEvent { key, mods });
        rt.frame(0.);
        assert_eq!(rt.state.search_palette().map(Palette::query), Some(""));
        rt.ime(rune::Ime::Commit("?".into()));
        rt.frame(0.);
        assert_eq!(rt.state.search_palette().map(Palette::query), Some("?"));
        rt.state.handle_key(&Key::Escape);
    }
    let help = Key::Text("?".into());
    for dismiss in [Key::Escape, help.clone()] {
        rt.key(KeyEvent {
            key: help.clone(),
            mods: Mods::SHIFT,
        });
        rt.frame(0.);
        assert!(rt.find("keyboard-shortcuts").is_some());
        rt.state.handle_key(&Key::Text("m".into()));
        assert!(!rt.state.muted);
        rt.key(KeyEvent {
            key: dismiss,
            mods: Mods::NONE,
        });
        rt.frame(0.);
        assert!(rt.find("keyboard-shortcuts").is_none());
    }
    rt.state.handle_key(&Key::Text("m".into()));
    assert!(rt.state.muted);
}

#[test]
fn offline_controls_switch_embedded_tracks_and_poll_captions()
-> Result<(), Box<dyn std::error::Error>> {
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("local.mp4");
    let sub = dir.path().join("spanish.srt");
    std::fs::write(&sub, "1\n00:00:00,250 --> 00:00:04,000\nHola\n\n")?;
    assert!(
        std::process::Command::new("ffmpeg")
            .args(["-loglevel", "error"])
            .args(["-f", "lavfi", "-i", "testsrc2=size=160x90:rate=24"])
            .args(["-f", "lavfi", "-i", "anullsrc"])
            .arg("-i")
            .arg(sub)
            .args(["-map", "0:v", "-map", "1:a", "-map", "1:a", "-map", "2:s"])
            .args(["-metadata:s:a:0", "language=eng"])
            .args(["-metadata:s:a:1", "language=spa"])
            .args(["-metadata:s:s:0", "language=spa"])
            .args([
                "-t", "5", "-c:v", "libx264", "-c:a", "aac", "-c:s", "mov_text"
            ])
            .arg(&path)
            .status()?
            .success()
    );
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    rt.state.mode = Mode::Offline;
    rt.state.room = WatchTogetherState::empty("", &[]);
    rt.state.start_local(
        "Test".into(),
        url::Url::from_file_path(&path).map_err(|_| "local clip")?,
        None,
    )?;
    let start = std::time::Instant::now();
    while rt.state.local.as_ref().is_some_and(|l| !l.player.ready()) {
        assert!(start.elapsed().as_secs() < 6);
        std::thread::sleep(std::time::Duration::from_millis(10));
        rt.state.poll_local();
    }
    let streams = &rt.state.cinema.details.streams;
    assert_eq!(
        streams
            .iter()
            .map(crate::catalog::Stream::label)
            .collect::<Vec<_>>(),
        ["English", "Spanish", "Spanish"],
        "{}",
        rt.state.status
    );
    rt.frame(0.);
    let open_pane = |rt: &mut rune::Runtime<DesktopState>, pane: &str| {
        if !matches!(rt.state.panel, Panel::Menu(_)) {
            rt.click("player-settings");
            rt.frame(0.);
        }
        rt.click(pane);
        rt.frame(0.);
    };
    rt.click("player-settings");
    rt.frame(0.);
    // A file on this device has one quality and nothing to autoplay.
    assert!(rt.find("setting-quality").is_none());
    assert!(rt.find("setting-auto-play").is_none());
    open_pane(&mut rt, "setting-audio-stream");
    rt.click("stream-2");
    rt.frame(0.);
    assert_eq!(rt.state.cinema.audio, 1);
    open_pane(&mut rt, "setting-subtitles");
    rt.click("stream-3");
    rt.frame(0.);
    assert_eq!(rt.state.cinema.subtitle, Some(0));
    rt.state.send(Command::Seek(SeekTarget::Absolute(500)));
    loop {
        rt.frame(0.);
        if rt.state.cinema.caption.as_deref() == Some("Hola")
            && rt.find("player-subtitle").is_some()
        {
            break;
        }
        assert!(start.elapsed().as_secs() < 6, "{}", rt.state.status);
        std::thread::sleep(std::time::Duration::from_millis(10));
    }
    rt.state.send(Command::Pause(true));
    open_pane(&mut rt, "setting-subtitles");
    rt.click("sub-off");
    rt.frame(0.);
    assert_eq!(rt.state.cinema.subtitle, None);
    rt.state.poll_local();
    assert!(rt.state.cinema.caption.is_none());
    Ok(())
}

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

fn show(key: &str, leaf_count: u64, viewed_leaf_count: u64) -> crate::catalog::Show {
    crate::catalog::Show {
        section_key: "shows".into(),
        key: key.into(),
        title: "Severance".into(),
        thumb: None,
        art: None,
        summary: None,
        year: None,
        leaf_count,
        viewed_leaf_count,
    }
}

#[test]
fn episode_and_series_marks_keep_each_other_in_sync() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    let state = &mut rt.state;
    let Some(MediaItem::Tv(mut episode)) = state
        .shelves
        .iter()
        .flat_map(|s| &s.items)
        .find(|item| matches!(item, MediaItem::Tv(_)))
        .cloned()
    else {
        return Err("expected a demo episode".into());
    };
    episode.rating_key = "episode-1".into();
    episode.series_rating_key = "series".into();
    episode.view_offset_ms = 60_000;
    let started = Metadata::from(&MediaItem::Tv(episode.clone()));
    state.shelves = vec![LibraryShelf {
        shelf_id: "recent".into(),
        title: "Continue Watching".into(),
        kind: MediaKind::Tv,
        items: vec![MediaItem::Tv(episode)],
    }];
    let series = show("series", 2, 0);
    state.load_item(&Metadata::from(&series));
    state.load_item(&started);
    // Whether the episode and its series are watched, and episodes watched in the series.
    let marks = |state: &DesktopState| -> Option<(bool, bool, u64)> {
        let item = |key| state.item_view(key).map(|view| &view.page.item);
        Some((
            item("episode-1")?.is_watched(),
            item("series")?.is_watched(),
            item("series")?.viewed_leaf_count?,
        ))
    };
    assert_eq!(marks(state), Some((false, false, 0)));
    state.apply_watched("episode-1", true);
    assert_eq!(marks(state), Some((true, false, 1)));
    // Marking it drops its resume point everywhere it is shown.
    assert_eq!(state.row_items(HomeRow::ContinueWatching)[0].resume_ms(), 0);
    // A repeated mark does not count the same episode twice.
    state.apply_watched("episode-1", true);
    assert_eq!(marks(state), Some((true, false, 1)));
    state.apply_watched("series", true);
    assert_eq!(marks(state), Some((true, true, 2)));
    state.apply_watched("series", false);
    assert_eq!(
        marks(state).map(|(_, watched, count)| (watched, count)),
        Some((false, 0))
    );
    Ok(())
}

#[test]
fn rooms_ignore_stale_replies_and_never_borrow_another_servers_poster()
-> Result<(), Box<dyn std::error::Error>> {
    let mut state = DesktopState::new()?;
    let (controller, commands, updates) = Controller::test_channels();
    state.mode = Mode::Online(controller);
    state.server_name = Some("Home".into());
    state.machine_id = Some("here".into());
    state.room = WatchTogetherState::empty("desktop", &[]);
    let MediaItem::Movie(movie) = &mut state.shelves[0].items[0] else {
        return Err("expected a demo movie".into());
    };
    movie.artwork.thumb = Some("/thumb/7".into());
    let key = movie.rating_key.clone();
    let rooms = |ids: &[(&str, &str, &str)]| -> Result<Vec<crate::net::Room>, _> {
        serde_json::from_value(serde_json::Value::Array(
            ids.iter()
                .map(|(id, server, key)| {
                    serde_json::json!({"id": id, "title": id, "sourceUri": format!(
                        "server://{server}/com.plexapp.plugins.library/library/metadata/{key}"
                    )})
                })
                .collect(),
        ))
    };

    state.refresh_rooms();
    let Command::Rooms(stale) = commands.try_recv()? else {
        return Err("expected a rooms request".into());
    };
    state.refresh_rooms();
    let Command::Rooms(current) = commands.try_recv()? else {
        return Err("expected a rooms request".into());
    };
    updates
        .send(Update::Rooms(stale, Ok(rooms(&[("old", "here", &key)])?)))
        .map_err(|_| "stale rooms")?;
    state.poll_live();
    assert!(state.rooms().is_empty());

    updates
        .send(Update::Rooms(
            current,
            Ok(rooms(&[
                ("shelf", "here", &key),
                ("elsewhere", "there", &key),
                ("unloaded", "here", "9000"),
            ])?),
        ))
        .map_err(|_| "rooms")?;
    state.poll_live();
    let [shelf, elsewhere, _] = state.rooms() else {
        return Err("expected three rooms".into());
    };
    assert_eq!(
        state.room_shelf_title(shelf),
        Some((key.as_str(), MediaKind::Movie))
    );
    assert_eq!(state.room_shelf_title(elsewhere), None);
    // A title in a library is drawn with that library's own poster, asked for like any tile's.
    state.room_poster(shelf);
    state.room_poster(elsewhere);
    let wanted = state.art.take_wanted();
    assert!(
        matches!(&wanted[..], [poster] if poster.key == key && poster.path == "/thumb/7"),
        "{wanted:?}"
    );
    // Only a title on this server that no shelf has loaded needs its poster fetched.
    assert!(matches!(
        commands.try_recv()?,
        Command::RoomPosters(_, missing) if missing == [("unloaded".into(), "9000".into())]
    ));

    // A second press on the same room waits for the first; a failure allows a retry.
    state.open_home_room(0);
    state.open_home_room(0);
    assert!(matches!(commands.try_recv()?, Command::Join(id) if id == "shelf"));
    assert!(commands.try_recv().is_err());
    assert!(state.is_joining(&state.rooms()[0]));
    updates
        .send(Update::Status("Room is full.".into()))
        .map_err(|_| "status")?;
    state.poll_live();
    assert!(!state.is_joining(&state.rooms()[0]));
    Ok(())
}

#[test]
fn marks_follow_what_the_server_confirms() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    // Movie 0 (Blade Runner 2049) is part way through.
    let key = rt.state.shelves[0].items[0].key().to_owned();
    rt.update(|state, _| state.select_tile(0, 0));
    rt.frame(0.);
    let mark = |rt: &mut rune::Runtime<DesktopState>, watched: bool| -> TestResult {
        let sent = commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Watched(k, on) if k == key && on == watched));
        assert!(sent, "expected a mark of {watched}");
        deliver(rt, &updates, Update::Watched(key.clone(), watched))
    };
    let offers_unwatched = |rt: &mut rune::Runtime<DesktopState>| {
        rt.click("details-more");
        rt.frame(0.);
        let offered = rt.find("menu-mark-unwatched").is_some();
        rt.update(|state, _| state.dismiss_panel());
        rt.frame(0.);
        offered
    };
    // A card has no check button, so its menu offers it; the page's own menu does not repeat it.
    let listed = Metadata::from(&rt.state.shelves[0].items[0]);
    rt.click("details-more");
    rt.frame(0.);
    assert!(rt.find("menu-mark-watched").is_none());
    rt.update(|state, _| {
        state.dismiss_panel();
        state.open_item_menu("card".into(), listed);
    });
    rt.frame(0.);
    assert!(rt.find("menu-mark-watched").is_some());
    rt.update(|state, _| state.dismiss_panel());
    rt.frame(0.);
    // The check marks it watched, and the menu can clear its progress.
    assert_eq!(rt.find_by_role("button", "Mark Watched").err(), None);
    assert!(offers_unwatched(&mut rt));
    rt.click("details-more");
    rt.frame(0.);
    rt.click("menu-mark-unwatched");
    mark(&mut rt, false)?;
    // Choosing an action closes the menu. Without progress there is nothing left to clear.
    assert!(matches!(rt.state.panel, Panel::Closed));
    assert!(!offers_unwatched(&mut rt));

    rt.click("details-watched");
    mark(&mut rt, true)?;
    assert!(rt.find_by_role("button", "Mark Unwatched").is_ok());
    assert!(offers_unwatched(&mut rt));
    rt.click("details-watched");
    mark(&mut rt, false)?;

    // Three of ten episodes: the show can go either way.
    rt.state
        .open_metadata(&Metadata::from(&show("show-10", 10, 3)));
    rt.frame(0.);
    assert_eq!(rt.find_by_role("button", "Mark Watched").err(), None);
    assert!(offers_unwatched(&mut rt));
    Ok(())
}

#[test]
fn a_page_that_arrives_after_cancel_stays_closed() -> TestResult {
    let (mut rt, commands, updates) = signed_out()?;
    rt.click("sign-in-start");
    deliver(&mut rt, &updates, Update::SignInPage(PAGE.into()))?;
    rt.frame(0.);
    rt.take_url_requests();
    commands.try_iter().for_each(drop);

    rt.click("sign-in-cancel");
    assert!(matches!(commands.try_recv()?, Command::CancelSignIn));
    deliver(&mut rt, &updates, Update::SignInPage(PAGE.into()))?;
    deliver(&mut rt, &updates, Update::SignIn(SignIn::Expired))?;
    rt.frame(0.);
    assert_eq!(rt.state.sign_in, Some(SignIn::Welcome));
    assert!(rt.take_url_requests().is_empty());

    // Plex being away takes the press back and says why, until it answers.
    rt.click("sign-in-start");
    assert!(matches!(commands.try_recv()?, Command::SignIn));
    let away = Update::SignInDelayed("Plex cannot be reached.".into());
    deliver(&mut rt, &updates, away)?;
    assert_eq!(rt.state.sign_in, Some(SignIn::Welcome));
    assert!(rt.find("sign-in-error").is_some());
    deliver(&mut rt, &updates, Update::SignInPage(PAGE.into()))?;
    assert!(rt.take_url_requests().is_empty());
    deliver(&mut rt, &updates, Update::Status(String::new()))?;
    assert!(rt.find("sign-in-error").is_none());
    Ok(())
}

fn waiting_for(why: Option<Why>, next: Next) -> Update {
    let choice = |id: &str, name: &str, reachable| Choice {
        machine_id: id.into(),
        name: name.into(),
        reachable,
    };
    Update::SignIn(SignIn::Reaching(Box::new(Reaching {
        failure: why.map(|why| Unreached {
            why,
            server: Some(("haus".into(), "Haus".into())),
            servers: vec![
                choice("haus", "Haus", false),
                choice("cabin", "Cabin", true),
            ],
        }),
        next,
        ..Reaching::first(Some("Haus".into()), Some("Augie".into()))
    })))
}

#[test]
fn the_card_says_alone_that_the_server_is_out_of_reach() -> TestResult {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (control, _commands, updates) = Controller::test_channels();
    rt.state = DesktopState::interactive_with_token(Client::new(None)?, Some("token".into()));
    rt.state.mode = Mode::Online(control);
    rt.state.network = Some(Arc::new(AtomicBool::new(true)));
    let card = waiting_for(Some(Why::Plex), Next::Waiting(3));
    deliver(&mut rt, &updates, card)?;
    assert!(rt.find("reach-again").is_some() && rt.find("offline-banner").is_none());
    // Over the downloads nothing else says it.
    rt.update(|state, _| state.panel = Panel::Downloads);
    rt.frame(1.);
    assert!(rt.find("offline-banner").is_some());
    Ok(())
}

#[test]
fn a_server_that_does_not_answer_is_named_and_can_be_left() -> TestResult {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (control, commands, updates) = Controller::test_channels();
    rt.state = DesktopState::interactive_with_token(Client::new(None)?, Some("token".into()));
    rt.state.mode = Mode::Online(control);
    rt.frame(0.);
    // Never the sign-in page: this viewer is signed in.
    assert!(rt.find("sign-in-start").is_none());
    let says = |rt: &rune::Runtime<DesktopState>, words: &str| {
        rt.accessibility_json().to_string().contains(words)
    };
    deliver(&mut rt, &updates, waiting_for(None, Next::Trying))?;
    assert!(says(&rt, "Connecting to Haus") && says(&rt, "Signed in as Augie"));
    assert!(rt.find("reach-again").is_none());

    let failed = || waiting_for(Some(Why::Server), Next::Waiting(3));
    deliver(&mut rt, &updates, failed())?;
    for words in [
        "Cannot reach Haus",
        "You are still signed in as Augie.",
        "Trying again in 3 s",
        "Cabin answers.",
    ] {
        assert!(says(&rt, words), "{words}");
    }
    rt.click("reach-again");
    assert!(matches!(
        commands.try_recv()?,
        Command::TryAgain { restart: false }
    ));

    // The list holds the tries until it closes, and so do the downloads.
    let holds = |state: &mut DesktopState| {
        state.poll_live();
        commands.try_iter().find_map(|command| match command {
            Command::HoldReaching(on) => Some(on),
            _ => None,
        })
    };
    rt.click("reach-servers");
    assert_eq!(holds(&mut rt.state), Some(true));
    rt.frame(0.);
    rt.click("server-haus");
    assert!(
        commands
            .try_iter()
            .any(|c| matches!(c, Command::OpenServer(id) if id == "haus"))
    );
    rt.state.handle_key(&Key::Escape);
    assert_eq!(holds(&mut rt.state), Some(false));
    rt.state.panel = Panel::Downloads;
    assert_eq!(holds(&mut rt.state), Some(true));
    rt.state.handle_key(&Key::Escape);
    assert_eq!(holds(&mut rt.state), Some(false));
    rt.frame(0.);
    rt.click("reach-other");
    assert!(
        commands
            .try_iter()
            .any(|c| matches!(c, Command::OpenServer(id) if id == "cabin"))
    );
    rt.state.handle_key(&Key::Escape);
    rt.frame(0.);

    // Back in front, or back on a network, there is no reason to sit out the wait.
    rt.state.window_focused.set(false);
    rt.state.poll_live();
    commands.try_iter().for_each(drop);
    rt.state.window_focused.set(true);
    rt.state.poll_live();
    assert!(matches!(
        commands.try_recv()?,
        Command::TryAgain { restart: false }
    ));
    let down = Arc::new(AtomicBool::new(true));
    rt.state.network = Some(down.clone());
    rt.state.poll_live();
    down.store(false, Ordering::Release);
    rt.state.poll_live();
    assert!(matches!(
        commands.try_recv()?,
        Command::TryAgain { restart: true }
    ));

    rt.click("reach-sign-out");
    assert!(matches!(commands.try_recv()?, Command::SignOut));
    Ok(())
}

#[test]
fn watch_together_picks_friends_then_creates_a_room() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    rt.update(|state, _| state.select_tile(0, 0));
    rt.frame(0.);
    let open_picker = |rt: &mut rune::Runtime<DesktopState>| {
        rt.click("details-more");
        rt.frame(0.);
        rt.click("menu-watch-together");
        rt.frame(0.);
    };
    open_picker(&mut rt);
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Friends))
    );
    assert!(matches!(rt.state.panel, Panel::Friends { users: None, .. }));

    // Closing the picker early drops the list that was on its way.
    let friends = || serde_json::from_value(serde_json::json!([{"id":3,"title":"Kim"}]));
    rt.state.handle_key(&Key::Escape);
    deliver(&mut rt, &updates, Update::Friends(friends()?))?;
    assert!(matches!(rt.state.panel, Panel::Closed));

    open_picker(&mut rt);
    deliver(&mut rt, &updates, Update::Friends(friends()?))?;
    rt.click("friend-3");
    rt.frame(0.);
    assert!(
        rt.accessibility_json()
            .to_string()
            .contains("1 friend selected")
    );
    rt.click("friends-confirm");
    let created = commands
        .try_iter()
        .find_map(|cmd| match cmd {
            Command::Create(item, users) => Some((item.key().to_owned(), users)),
            _ => None,
        })
        .ok_or("room creation")?;
    assert_eq!(created, ("movie-blade-runner-2049".into(), vec![3]));
    assert!(rt.state.is_creating_room());
    // A room that fails leaves the choice on screen to try again.
    deliver(&mut rt, &updates, Update::Status("Room failed.".into()))?;
    assert!(!rt.state.is_creating_room());
    assert!(matches!(&rt.state.panel, Panel::Friends { selected, .. } if selected.contains(&3)));

    rt.click("friends-confirm");
    let mut lobby = WatchTogetherState::demo();
    lobby.phase = RoomPhase::Lobby;
    deliver(&mut rt, &updates, Update::Room(Box::new(lobby)))?;
    assert!(matches!(rt.state.panel, Panel::Closed));
    assert!(rt.find("lobby-hero").is_some());
    Ok(())
}

#[test]
fn a_room_waits_in_its_lobby_then_outlives_its_player() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let mut lobby = WatchTogetherState::demo();
    lobby.phase = RoomPhase::Lobby;
    lobby.participants[1].is_present = false;
    let mut tel = rt.state.video.telemetry();
    tel.state = TransportState::Paused;
    deliver(&mut rt, &updates, Update::Room(Box::new(lobby.clone())))?;
    rt.state.player = Some(("Blade Runner 2049".into(), tel));
    rt.update(|_, _| {});
    rt.frame(0.);
    // The lobby is a page of its own that lists people who have not arrived.
    assert!(rt.find("lobby-hero").is_some());
    assert!(rt.find("video-surface").is_none());
    let tree = rt.accessibility_json().to_string();
    assert!(tree.contains("In lobby") && tree.contains("Invited"));

    // Elsewhere in the app, a bar leads back to it.
    commands.try_iter().for_each(drop);
    rt.click("nav-home");
    rt.frame(0.);
    assert!(
        !commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Leave | Command::Close))
    );
    rt.click("transport-expand");
    rt.frame(0.);
    assert!(rt.find("lobby-hero").is_some());

    // The host's Start opens the player for everyone, wherever they are.
    rt.click("nav-home");
    rt.frame(0.);
    let mut started = lobby;
    started.phase = RoomPhase::Started;
    deliver(&mut rt, &updates, Update::Room(Box::new(started)))?;
    assert!(rt.state.player_open());
    assert!(rt.find("player-top-bar").is_some());

    rt.click("player-back");
    rt.frame(0.);
    assert!(rt.state.is_docked());
    assert!(
        !commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Leave | Command::Close))
    );
    rt.click("transport-expand");
    rt.frame(0.);
    rt.click("transport-toggle-room");
    rt.frame(0.);
    rt.click("room-leave");
    assert!(commands.try_iter().any(|cmd| matches!(cmd, Command::Leave)));
    // Without a room, closing does stop playback.
    let empty = WatchTogetherState::empty("", &[]);
    deliver(&mut rt, &updates, Update::Room(Box::new(empty)))?;
    rt.state.handle_key(&Key::Escape);
    assert!(commands.try_iter().any(|cmd| matches!(cmd, Command::Close)));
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
fn a_pin_field_takes_four_digits_and_then_switches() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    let profile = |title: &str, protected| Profile {
        uuid: title.into(),
        title: title.into(),
        protected,
        thumb: None,
    };
    rt.state.switch_profile(profile("Kim", false));
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Profile(id, None) if id == "Kim"))
    );
    rt.state.switch_profile(profile("Maya", true));
    let mut enter = |text: &str| {
        if let Panel::ProfilePin { pin, .. } = &mut rt.state.panel {
            *pin = TextEdit::new(text);
        }
        rt.state.pin_changed();
        let open = matches!(rt.state.panel, Panel::ProfilePin { .. });
        let sent = commands.try_iter().find_map(|cmd| match cmd {
            Command::Profile(_, pin) => pin,
            _ => None,
        });
        (open, sent)
    };
    assert_eq!(enter("12a"), (true, None));
    assert_eq!(enter("12 34 5"), (false, Some("1234".into())));
    Ok(())
}

#[test]
fn arrow_keys_move_through_rows_and_grids() {
    let rows = TileRows::Rows(vec![0, 3, 0, 1]);
    let step = |from, key| rows.step(from, &key, 1);
    assert_eq!(step(None, Key::Down), Some((1, 0)));
    assert_eq!(step(Some((1, 2)), Key::Right), Some((1, 2)));
    assert_eq!(step(Some((1, 2)), Key::Down), Some((3, 0)));
    assert_eq!(step(Some((3, 0)), Key::Up), Some((1, 0)));
    let grid = TileRows::Grid(8);
    let step = |i, key| grid.step(Some((0, i)), &key, 3).map(|(_, i)| i);
    assert_eq!(step(1, Key::Down), Some(4));
    // Six and seven are the short last row.
    assert_eq!(step(5, Key::Down), Some(7));
    assert_eq!(step(7, Key::Down), Some(7));
    assert_eq!(step(1, Key::Up), Some(1));
    assert_eq!(TileRows::Grid(0).step(None, &Key::Right, 3), None);
}

#[test]
fn home_leads_with_rooms_and_continue_watching_then_the_servers_own_rows() -> TestResult {
    let (mut rt, _commands, updates) = online()?;
    assert!(rt.state.home_rows().is_empty());
    let movie = rt.state.shelves[0].items[0].clone();
    rt.state.shelves.push(LibraryShelf {
        shelf_id: "recent".into(),
        title: "Continue Watching".into(),
        kind: MediaKind::Movie,
        items: vec![movie],
    });
    rt.state.watchlist = vec![WatchlistItem {
        rating_key: "w".into(),
        kind: "movie".into(),
        title: "Later".into(),
        year: None,
        thumb: None,
    }];
    let hub = |title: &str| Hub {
        hub_identifier: None,
        title: title.into(),
        kind: None,
        items: vec![Metadata::named(
            crate::metadata::Kind::Movie,
            "7",
            "First Light",
        )],
        path: Some("/hubs/recent".into()),
        more: true,
    };
    let request = Arc::downgrade(&rt.state.hubs_request);
    let hubs = vec![hub("Recently Added Movies"), hub("Top Rated")];
    deliver(&mut rt, &updates, Update::HomeHubs(request, Ok(hubs)))?;
    let rooms = serde_json::from_value(serde_json::json!([{"id": "one", "title": "Orbit"}]))?;
    let request = Arc::downgrade(&rt.state.rooms_request);
    deliver(&mut rt, &updates, Update::Rooms(request, Ok(rooms)))?;
    assert_eq!(
        rt.state.home_rows(),
        [
            HomeRow::WatchTogether,
            HomeRow::ContinueWatching,
            HomeRow::Watchlist,
            HomeRow::Hub(0),
            HomeRow::Hub(1)
        ]
    );
    // A hub keeps the server's name, and its title opens the whole list.
    rt.state.open_hub(&hub("Top Rated"));
    assert!(matches!(rt.state.page(), Some(Page::Titles { title, .. }) if title == "Top Rated"));
    Ok(())
}

#[test]
fn posters_on_screen_are_requested_once_from_their_own_artwork() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    rt.state.open_library(Some(0));
    rt.state.library_pivot = LibraryPivot::Collections;
    let list = |key: &str, thumb: Option<&str>| Collection {
        rating_key: key.into(),
        title: key.into(),
        child_count: None,
        thumb: thumb.map(Into::into),
    };
    let lists = vec![list("901", Some("/collection/901")), list("902", None)];
    let request = Arc::downgrade(&rt.state.library.request);
    let content = SectionContent::Collections(Ok(lists));
    deliver(&mut rt, &updates, Update::Section(request, content))?;
    for _ in 0..3 {
        rt.update(|state, _| {
            state.poll_live();
        });
        rt.frame(0.);
    }
    let wanted: Vec<_> = commands
        .try_iter()
        .filter_map(|cmd| match cmd {
            Command::Art(_, wanted) => Some(wanted),
            _ => None,
        })
        .flatten()
        .filter(|art| art.key == "901" || art.key == "902")
        .map(|art| (art.key, art.path))
        .collect();
    assert_eq!(wanted, [("901".to_owned(), "/collection/901".to_owned())]);
    Ok(())
}

#[test]
fn home_watch_together_row_renders_active_rooms_and_joins_on_click()
-> Result<(), Box<dyn std::error::Error>> {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (controller, commands, updates) = Controller::test_channels();
    rt.state.mode = Mode::Online(controller);
    rt.state.server_name = Some("Home".into());
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    rt.frame(0.);
    assert!(rt.find("home-watch-together").is_none());

    let rooms: Vec<crate::net::Room> = serde_json::from_value(serde_json::json!([
        {
            "id": "room-alpha",
            "title": "Friday Sci-Fi",
            "sourceUri": "server://pms-home-theater-01/com.plexapp.plugins.library/library/metadata/movie-blade-runner-2049",
            "users": [
                {"id": 1, "title": "Augie"},
                {"id": 2, "title": "Maya"}
            ]
        }
    ]))?;
    updates
        .send(Update::Rooms(
            Arc::downgrade(&rt.state.rooms_request),
            Ok(rooms),
        ))
        .map_err(|_| "rooms update")?;
    rt.update(|state, _| {
        state.poll_live();
    });
    rt.frame(0.);
    assert!(rt.find("home-watch-together").is_some());
    assert!(rt.find("home-room-0").is_some());
    let tree = rt.accessibility_json().to_string();
    assert!(tree.contains("Friday Sci-Fi"));
    assert!(tree.contains("Augie and Maya"));

    rt.click("home-room-0");
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Join(id) if id == "room-alpha"))
    );
    Ok(())
}

type TestResult = Result<(), Box<dyn std::error::Error>>;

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

fn signed_in(id: u64) -> Account {
    serde_json::from_value(serde_json::json!({ "id": id })).unwrap_or_default()
}

/// The demo catalog with a worker whose commands and updates the test holds.
fn online() -> Result<Live, Box<dyn std::error::Error>> {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (controller, commands, updates) = Controller::test_channels();
    rt.state.mode = Mode::Online(controller);
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    rt.frame(0.);
    Ok((rt, commands, updates))
}

fn pin(machine: &str, key: &str, title: &str) -> PinnedSource {
    PinnedSource {
        machine_identifier: machine.into(),
        provider_identifier: "com.plexapp.plugins.library".into(),
        directory_id: key.into(),
        key: String::new(),
        source_type: "tv".into(),
        title: title.into(),
        server_friendly_name: machine.into(),
        is_full_owned_server: false,
        extra: Default::default(),
    }
}

fn library(machine: &str, key: &str, title: &str) -> ServerLibrary {
    ServerLibrary {
        source: Arc::new(pin(machine, key, title)),
        kind: MediaKind::Tv,
    }
}

/// `haus`, `cabin` and `attic`, with `active` connected. Its section 1 shares its key with
/// libraries on the other servers, as real servers do.
fn installed(active: usize, account: u64, open: Option<&str>) -> Update {
    let servers = [("Haus", "haus"), ("Cabin", "cabin"), ("Attic", "attic")];
    let (name, machine) = servers[active];
    Update::Library(Box::new(Installed {
        catalog: Catalog::with_sections(
            machine,
            name,
            &[("1", &format!("{name} One")), ("2", &format!("{name} Two"))],
        ),
        art: Default::default(),
        servers: servers.map(|(name, id)| Server::new(name, id)).into(),
        active: Some(active),
        account: signed_in(account),
        open: open.map(|key| Opening::Library(key.into())),
    }))
}

type Requests = Vec<(std::sync::Weak<()>, String)>;

/// Library-list requests sent since the last call, in order.
fn listed(commands: &std::sync::mpsc::Receiver<Command>) -> Requests {
    commands
        .try_iter()
        .filter_map(|cmd| match cmd {
            Command::ServerLibraries(request, machine) => Some((request, machine)),
            _ => None,
        })
        .collect()
}

fn machines(requests: &Requests) -> Vec<&str> {
    requests.iter().map(|(_, m)| m.as_str()).collect()
}

type Live = (
    rune::Runtime<DesktopState>,
    std::sync::mpsc::Receiver<Command>,
    std::sync::mpsc::Sender<Update>,
);

/// Haus connected, Cabin listed, Attic unreachable.
fn three_servers() -> Result<Live, Box<dyn std::error::Error>> {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (controller, commands, updates) = Controller::test_channels();
    rt.state.mode = Mode::Online(controller);
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    deliver(&mut rt, &updates, installed(0, 7, None))?;
    let requests = listed(&commands);
    assert_eq!(machines(&requests), ["cabin", "attic"]);
    for (request, machine) in requests {
        let result = if machine == "cabin" {
            Ok(vec![library("cabin", "1", "Anime")])
        } else {
            Err(crate::net::Error::Transport("/library/sections".into()))
        };
        deliver(
            &mut rt,
            &updates,
            Update::ServerLibraries(request, machine, result),
        )?;
    }
    Ok((rt, commands, updates))
}

fn deliver(
    rt: &mut rune::Runtime<DesktopState>,
    updates: &std::sync::mpsc::Sender<Update>,
    update: Update,
) -> TestResult {
    updates.send(update).map_err(|_| "update")?;
    rt.update(|state, _| {
        state.poll_live();
    });
    rt.frame(0.);
    Ok(())
}

#[test]
fn more_lists_every_server_inline_and_retries_an_offline_one() -> TestResult {
    let (mut rt, commands, updates) = three_servers()?;
    rt.click("nav-more");
    rt.frame(0.);
    for key in [
        "nav-more-shelf-1",
        "nav-more-shelf-2",
        "nav-more-cabin-1",
        "sidebar-options-1",
        "sidebar-options-cabin-1",
        "sidebar-server-retry-2",
    ] {
        assert!(rt.find(key).is_some(), "missing {key}");
    }
    let tree = rt.accessibility_json().to_string();
    for text in ["Haus One", "Cabin", "Anime", "Attic is offline"] {
        assert!(tree.contains(text), "missing {text}");
    }
    assert!(!tree.contains("Other Servers"));

    rt.click("sidebar-server-retry-2");
    rt.frame(0.);
    assert!(rt.find("sidebar-server-retry-2").is_none());
    assert!(rt.find("sidebar-server-loading-2").is_some());
    let mut requests = listed(&commands);
    assert_eq!(machines(&requests), ["attic"]);
    let (request, machine) = requests.pop().ok_or("retry request")?;
    deliver(
        &mut rt,
        &updates,
        Update::ServerLibraries(request, machine, Ok(vec![library("attic", "5", "Records")])),
    )?;
    assert!(rt.find("nav-more-attic-5").is_some());
    Ok(())
}

#[test]
fn pinning_on_another_server_syncs_its_exact_source_and_joins_the_main_sidebar() -> TestResult {
    let (mut rt, commands, updates) = three_servers()?;
    let press_pin = |rt: &mut rune::Runtime<DesktopState>| {
        rt.click("nav-more");
        rt.frame(0.);
        rt.click("sidebar-options-cabin-1");
        rt.frame(0.);
        rt.click("menu-pin");
        rt.frame(0.);
    };
    press_pin(&mut rt);
    let Command::SetPinned(source, true, 7) = commands.try_recv()? else {
        return Err("expected a pin for the signed-in account".into());
    };
    assert_eq!(
        (&*source.machine_identifier, &*source.directory_id),
        ("cabin", "1")
    );
    // The connected server's section 1 is another library, so only Cabin's row is saving.
    assert!(rt.state.pin_pending(&source));
    let connected = rt.state.section(0).ok_or("no section")?;
    assert!(!rt.state.pin_pending(connected));

    let saved = (*source).clone();
    deliver(
        &mut rt,
        &updates,
        Update::PinnedSources(source, Ok(vec![saved])),
    )?;
    assert!(rt.state.pinned_shelves().is_empty());
    rt.click("nav-back");
    rt.frame(0.);
    assert!(rt.find("nav-pin-cabin-1").is_some());
    assert!(rt.find("nav-pin-1").is_none());

    press_pin(&mut rt);
    assert!(matches!(
        commands.try_recv()?,
        Command::SetPinned(source, false, 7) if source.machine_identifier == "cabin"
    ));
    Ok(())
}

#[test]
fn opening_a_library_elsewhere_switches_servers_and_keeps_pins_and_lists() -> TestResult {
    let (mut rt, commands, updates) = three_servers()?;
    rt.state.pinned_sources = vec![pin("cabin", "1", "Anime"), pin("haus", "2", "Two")];
    rt.frame(0.);
    rt.click("nav-pin-cabin-1");
    rt.frame(0.);
    rt.click("nav-pin-cabin-1");
    let opened: Vec<_> = commands
        .try_iter()
        .filter_map(|cmd| match cmd {
            Command::OpenLibrary(source) => Some(source),
            _ => None,
        })
        .collect();
    assert_eq!(opened.len(), 1);
    assert!(rt.state.is_opening(&opened[0]));
    // The current server stays up until the other one connects.
    assert_eq!(rt.state.server_name.as_deref(), Some("Haus"));

    // The new catalog could not re-read the pins, so the ones on screen stay.
    deliver(&mut rt, &updates, installed(1, 7, Some("2")))?;
    assert_eq!(rt.state.server_name.as_deref(), Some("Cabin"));
    assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Catalog));
    assert_eq!(rt.state.shelves[rt.state.selection.0].shelf_id, "2");
    assert!(rt.state.opening.is_none());
    assert!(rt.find("nav-pin-1").is_some());
    assert!(rt.find("nav-pin-haus-2").is_some());
    // Haus was listed by its own catalog; only the offline server is asked again.
    assert_eq!(machines(&listed(&commands)), ["attic"]);

    // Another profile starts from nothing: no borrowed pins or library lists.
    deliver(&mut rt, &updates, installed(0, 8, None))?;
    assert!(rt.state.sidebar_pins().is_empty());
    assert_eq!(machines(&listed(&commands)), ["cabin", "attic"]);
    Ok(())
}

#[test]
fn a_failed_or_missing_library_elsewhere_says_so_and_stale_lists_are_dropped() -> TestResult {
    let (mut rt, commands, updates) = three_servers()?;
    let anime = library("cabin", "1", "Anime").source;
    rt.state.open_elsewhere(&anime);
    deliver(&mut rt, &updates, Update::Status("Cabin timed out.".into()))?;
    assert!(!rt.state.is_opening(&anime));
    assert_eq!(rt.state.server_name.as_deref(), Some("Haus"));

    let stale = Arc::downgrade(&rt.state.servers_request);
    deliver(&mut rt, &updates, installed(1, 7, Some("99")))?;
    assert_eq!(rt.state.screen, Screen::Home);
    assert!(rt.state.status.contains("no longer on Cabin"));
    deliver(
        &mut rt,
        &updates,
        Update::ServerLibraries(
            stale,
            "attic".into(),
            Ok(vec![library("attic", "5", "Records")]),
        ),
    )?;
    assert!(matches!(rt.state.servers[2].libraries, Libraries::Loading));
    assert_eq!(machines(&listed(&commands)), ["attic"]);
    Ok(())
}

#[test]
fn a_pin_saved_during_a_server_switch_outlives_the_pins_that_switch_read() -> TestResult {
    let (mut rt, _commands, updates) = three_servers()?;
    let source = library("cabin", "1", "Anime").source;
    rt.state.toggle_pin(&source);
    let saved = vec![(*source).clone()];
    deliver(&mut rt, &updates, Update::PinnedSources(source, Ok(saved)))?;
    let Update::Library(mut catalog) = installed(1, 7, None) else {
        return Err("library".into());
    };
    catalog.catalog.pinned_sources = Some(vec![]);
    deliver(&mut rt, &updates, Update::Library(catalog))?;
    assert_eq!(rt.state.pinned_shelves(), [0]);
    Ok(())
}

#[test]
fn sidebar_uses_offcanvas_collapse_and_more_page_pins() -> Result<(), Box<dyn std::error::Error>> {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (controller, commands, _updates) = Controller::test_channels();
    rt.state.mode = Mode::Online(controller);
    rt.state.server_name = Some("Primary".into());
    rt.state.servers = vec![
        Server::new("Primary", "pms-home-theater-01"),
        Server::new("Backup", "backup"),
    ];
    rt.state.active_server = Some(0);
    rt.state.account = Some(signed_in(1));
    let movie_source = Arc::new(PinnedSource {
        machine_identifier: "pms-home-theater-01".into(),
        provider_identifier: "com.plexapp.plugins.library".into(),
        directory_id: "shelf-movies".into(),
        key: String::new(),
        source_type: "movies".into(),
        title: "Movies & Cinema".into(),
        server_friendly_name: "Primary".into(),
        is_full_owned_server: true,
        extra: Default::default(),
    });
    let tv_source = Arc::new(PinnedSource {
        machine_identifier: "pms-home-theater-01".into(),
        provider_identifier: "com.plexapp.plugins.library".into(),
        directory_id: "shelf-tv-live".into(),
        key: String::new(),
        source_type: "tv".into(),
        title: "TV, Live TV, Music & Photos".into(),
        server_friendly_name: "Primary".into(),
        is_full_owned_server: true,
        extra: Default::default(),
    });
    rt.state
        .sections
        .insert("shelf-movies".into(), movie_source.clone());
    rt.state
        .sections
        .insert("shelf-tv-live".into(), tv_source.clone());
    rt.state.pinned_sources = vec![(*movie_source).clone()];
    rt.frame(0.);

    // Main sidebar shows Home, pinned libraries, and More (no standalone Rooms or Library).
    assert!(rt.find("multiplex-sidebar").is_some());
    assert!(rt.find("nav-home").is_some());
    assert!(rt.find("nav-pin-shelf-movies").is_some());
    assert!(rt.find("nav-more").is_some());
    assert!(rt.find("nav-rooms").is_none());
    assert!(rt.find("nav-library").is_none());

    // Off-canvas collapse hides the sidebar completely.
    rt.click("sidebar-toggle");
    rt.frame(0.);
    assert!(rt.state.sidebar_collapsed);
    assert!(rt.find("multiplex-sidebar").is_none());
    rt.click("sidebar-toggle");
    rt.frame(0.);
    assert!(!rt.state.sidebar_collapsed);
    assert!(rt.find("multiplex-sidebar").is_some());

    // More lists every library with a pin/unpin button, and servers still listing theirs.
    rt.click("nav-more");
    rt.frame(0.);
    assert_eq!(rt.state.sidebar_page, SidebarPage::All);
    assert!(rt.find("nav-back").is_some());
    assert!(rt.find("nav-more-shelf-shelf-movies").is_some());
    assert!(rt.find("nav-more-shelf-shelf-tv-live").is_some());
    assert!(rt.find("sidebar-options-shelf-tv-live").is_some());
    assert!(rt.find("sidebar-server-loading-1").is_some());

    rt.click("sidebar-options-shelf-tv-live");
    rt.frame(0.);
    rt.click("menu-pin");
    assert!(matches!(
        commands.try_recv()?,
        Command::SetPinned(ref source, true, 1) if source.directory_id == "shelf-tv-live"
    ));
    Ok(())
}

#[test]
fn a_row_redraws_only_when_it_reaches_or_leaves_an_end() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    let mut scroll = |offset| rt.state.rail_scrolled("row", offset, 500.0);
    // It is taken to start at its beginning, so its first report changes nothing.
    assert!(!scroll(0.0));
    assert!(scroll(40.0));
    assert!(!scroll(200.0));
    assert!(scroll(500.0));
    assert!(scroll(300.0));
    assert!(scroll(0.0));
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
fn a_quiet_banner_shows_only_while_the_device_has_no_network() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    let down = Arc::new(AtomicBool::new(false));
    rt.state.network = Some(down.clone());
    for offline in [false, true, false] {
        down.store(offline, Ordering::Release);
        rt.update(|_, _| {});
        rt.frame(1.);
        rt.frame(1.);
        assert_eq!(rt.find("offline-banner").is_some(), offline);
    }
    Ok(())
}

#[test]
fn a_new_room_above_the_selected_one_does_not_take_its_place() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    rt.state.open_rooms();
    let rooms = |ids: &[&str]| -> serde_json::Result<Vec<crate::net::Room>> {
        let rooms = ids
            .iter()
            .map(|id| serde_json::json!({"id": id, "title": id}));
        serde_json::from_value(rooms.collect())
    };
    rt.state.show_invitations(rooms(&["one", "two", "three"])?);
    rt.state.handle_key(&Key::Down);
    rt.state
        .show_invitations(rooms(&["new", "one", "two", "three"])?);
    let joined = |state: &mut DesktopState| {
        state.joining = None;
        state.handle_key(&Key::Enter);
        commands.try_iter().find_map(|cmd| match cmd {
            Command::Join(id) => Some(id),
            _ => None,
        })
    };
    assert_eq!(joined(&mut rt.state).as_deref(), Some("two"));
    // Once the room is gone, the selection stays in the list.
    rt.state.show_invitations(rooms(&["one"])?);
    assert_eq!(joined(&mut rt.state).as_deref(), Some("one"));
    Ok(())
}

#[test]
fn a_playlist_that_fails_to_reload_keeps_its_rows() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let playlist = serde_json::from_value(serde_json::json!(
        {"ratingKey":"31","playlistType":"video","title":"Films"}
    ))?;
    rt.state.open_playlist(playlist);
    let request = || {
        commands.try_iter().find_map(|cmd| match cmd {
            Command::List(request, _) => Some(request),
            _ => None,
        })
    };
    let page = |title: &str| crate::catalog::Page {
        items: vec![Metadata::named(crate::metadata::Kind::Movie, title, title)],
        total: 1,
    };
    let titles = |rt: &rune::Runtime<DesktopState>| -> Vec<String> {
        match rt.state.pages.last() {
            Some(Page::Playlist { list, .. }) => {
                list.items.iter().map(|item| item.title.clone()).collect()
            }
            _ => vec![],
        }
    };
    let first = request().ok_or("no request")?;
    deliver(&mut rt, &updates, Update::List(first, Ok(page("Heat"))))?;
    deliver(
        &mut rt,
        &updates,
        Update::PlaylistsChanged("Renamed.".into()),
    )?;
    let failed = Update::List(request().ok_or("no reload")?, Err(crate::net::Error::Media));
    deliver(&mut rt, &updates, failed)?;
    assert_eq!(titles(&rt), ["Heat"]);
    assert_eq!(rt.state.status, crate::net::Error::Media.to_string());
    deliver(&mut rt, &updates, Update::PlaylistsChanged(String::new()))?;
    let reload = request().ok_or("no second reload")?;
    deliver(&mut rt, &updates, Update::List(reload, Ok(page("Dune"))))?;
    assert_eq!(titles(&rt), ["Dune"]);
    Ok(())
}

#[test]
fn live_tv_and_continue_watching_that_failed_say_so_and_can_be_read_again() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let mut update = installed(0, 1, None);
    if let Update::Library(installed) = &mut update {
        let catalog = &mut installed.catalog;
        catalog.shelves.push(mpx_protocol::LibraryShelf {
            shelf_id: "Live TV".into(),
            title: "Live TV".into(),
            kind: MediaKind::LiveTv,
            items: vec![],
        });
        catalog.totals.push(0);
        catalog.live_error = Some("The tuner is busy.".into());
        catalog.recent_error = Some("The server is busy.".into());
    }
    deliver(&mut rt, &updates, update)?;
    assert!(
        rt.state.status.contains("The tuner is busy."),
        "{}",
        rt.state.status
    );
    assert!(
        rt.state.status.contains("The server is busy."),
        "{}",
        rt.state.status
    );

    // Live TV stays in the sidebar, and opening it asks again.
    assert!(rt.state.library_shelves().contains(&2));
    commands.try_iter().for_each(drop);
    rt.state.open_library(Some(2));
    let asked = commands.try_iter().find_map(|cmd| match cmd {
        Command::Guide(request) => Some(request),
        _ => None,
    });
    let live = crate::catalog::LiveTv::default();
    deliver(
        &mut rt,
        &updates,
        Update::Guide(asked.ok_or("no guide")?, Ok(live)),
    )?;
    // The server answered: it has no channels.
    assert!(!rt.state.library_shelves().contains(&2));

    let asks = |rt: &mut rune::Runtime<DesktopState>| {
        rt.state.open_home();
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Recent))
    };
    assert!(asks(&mut rt));
    deliver(&mut rt, &updates, Update::Recent(None, Default::default()))?;
    assert!(!asks(&mut rt));
    Ok(())
}

#[test]
fn a_pin_is_typed_into_its_dialog_and_never_read_out() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    let profile = Profile {
        uuid: "maya".into(),
        title: "Maya".into(),
        protected: true,
        thumb: None,
    };
    rt.update(|state, _| state.switch_profile(profile));
    rt.frame(0.);
    let press = |rt: &mut rune::Runtime<DesktopState>, digit: &str| {
        rt.key(rune::KeyEvent {
            key: Key::Text(digit.into()),
            mods: Default::default(),
        });
        rt.frame(0.);
    };
    for digit in ["7", "3", "9"] {
        press(&mut rt, digit);
    }
    assert!(!rt.accessibility_json().to_string().contains("739"));
    press(&mut rt, "1");
    assert!(commands.try_iter().any(
        |cmd| matches!(cmd, Command::Profile(id, Some(pin)) if id == "maya" && pin == "7391")
    ));
    assert!(matches!(rt.state.panel, Panel::Closed));
    Ok(())
}

/// Any readable file: it starts loading like a saved video, and the test never waits for it.
fn start_download(state: &mut DesktopState, saved: Option<Saved>) -> TestResult {
    let file = std::env::current_exe()?;
    let url = url::Url::from_file_path(file).map_err(|()| "file URL")?;
    state.start_local("Heat".into(), url, saved)?;
    Ok(())
}

#[test]
fn a_download_opens_its_player_after_one_was_closed_from_the_bar() -> TestResult {
    let (mut rt, _commands, updates) = online()?;
    rt.state.player = Some(("Dune".into(), rt.state.video.telemetry()));
    rt.state.minimize_player();
    updates.send(Update::Stopped)?;
    rt.frame(0.);
    start_download(&mut rt.state, None)?;
    assert!(rt.state.player_open());
    Ok(())
}

#[test]
fn a_download_that_is_playing_is_not_deleted() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    let saved = Saved::for_tests("101", "Heat")?;
    rt.state.downloads.rows = vec![saved.clone(), Saved::for_tests("102", "Dune")?];
    start_download(&mut rt.state, Some(saved))?;
    rt.state.delete_download("101");
    assert_eq!(rt.state.downloads.rows.len(), 2);
    assert_eq!(rt.state.status, "Close this video before deleting it.");
    Ok(())
}

#[test]
fn playing_a_download_says_what_is_in_the_way() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    rt.state.downloads.rows = vec![Saved::for_tests("101", "Heat")?];
    rt.state.player = Some(("Dune".into(), rt.state.video.telemetry()));
    rt.state.minimize_player();
    rt.state.play_download("101");
    assert_eq!(
        rt.state.status,
        "Close the player before playing a download."
    );
    rt.state.room.room_id = "room-1".into();
    rt.state.play_download("101");
    assert_eq!(
        rt.state.status,
        "Leave Watch Together before playing a download."
    );
    assert!(rt.state.downloads.verifying.is_none());
    Ok(())
}

#[test]
fn the_volume_set_on_a_download_reaches_the_next_stream() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    rt.state.server_name = Some("Haus".into());
    start_download(&mut rt.state, None)?;
    rt.state.set_volume(30);
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Audio { volume: 30, .. }))
    );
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
