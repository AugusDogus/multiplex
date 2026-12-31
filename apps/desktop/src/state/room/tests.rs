use super::*;
use crate::{
    live::{Controller, Update},
    playback::{PlaybackBackend, TransportState},
    state::{
        Mode,
        tests::{TestResult, deliver, online},
    },
};
use rune::Key;

#[test]
fn a_picture_that_stands_still_is_not_called_in_sync() {
    let mut room = WatchTogetherState::demo();
    assert_eq!(room.sync_status(), "In sync");
    room.stands = true;
    assert_eq!(room.sync_status(), "Catching up");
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
    // Neither before the room has said where it is, nor without anything to play.
    rt.state.player = Some(("First Light".into(), rt.state.video.telemetry()));
    rt.state.handle_key(&Key::Enter);
    hear_from(&mut rt.state.room);
    let player = rt.state.player.take();
    rt.state.handle_key(&Key::Text(" ".into()));
    assert!(commands.try_recv().is_err());
    rt.state.player = player;
    // A guest starts like the host, while somebody here is not ready.
    rt.state.room.participants[0].is_ready = false;
    rt.state.handle_key(&Key::Text(" ".into()));
    assert!(matches!(commands.try_recv()?, Command::Pause(false)));
    rt.update(|s, _| s.expand_player());
    rt.frame(0.);
    rt.click("room-start");
    assert!(matches!(commands.try_recv()?, Command::Pause(false)));
    assert!(rt.find("room-invite").is_none(), "only the host invites");
    rt.state.room.local_user_id = 1001;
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

/// The room says where it is, as it does right after somebody joined.
fn hear_from(room: &mut WatchTogetherState) {
    room.syncplay.apply(SyncplayEvent::RemoteState {
        now_ms: 0,
        from_device_id: "server".into(),
        command_id: 0,
        paused: true,
        position_ms: 0,
        local_position_ms: None,
    });
}

#[test]
fn anyone_in_the_lobby_can_start_and_nobody_is_waited_for() {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let room = &mut rt.state.room;
    room.phase = RoomPhase::Lobby;
    room.syncplay = SyncplayMachine::new("desktop", 0, true, 0, 0, DriftConfig::default());
    assert!(!room.can_start(), "the room has not said where it is");
    hear_from(room);
    for seat in &mut room.participants {
        seat.is_ready = false;
    }
    let seats = room.participants.clone();
    rt.state.open_rooms();
    let mut says = |seats: &[Participant], user, words: &str| {
        rt.state.room.participants = seats.to_vec();
        rt.state.room.local_user_id = user;
        rt.update(|_, _| {});
        rt.frame(0.);
        assert!(rt.state.room_can_start());
        assert!(rt.find("room-start").is_some());
        let tree = rt.accessibility_json().to_string();
        assert!(tree.contains(words), "{words}");
    };
    for user in [1001, 1002] {
        says(&seats, user, "Everyone is here. Start when you like.");
    }
    says(&seats[..1], 1001, "Invite friends, or start alone.");
    let mut missing = seats;
    missing[2].is_present = false;
    says(&missing, 1002, "Kenji has not joined yet.");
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
fn watch_together_picks_friends_then_creates_a_room() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    rt.update(|state, _| state.select_tile(0, 0));
    rt.frame(0.);
    let open_picker = |rt: &mut rune::Runtime<DesktopState>| {
        rt.click("details-watch-together");
        rt.frame(0.);
    };
    // The page has its own button beside Play, so its menu does not repeat it. A card's does.
    let listed = crate::metadata::Metadata::from(&rt.state.shelves[0].items[0]);
    for (anchor, offered) in [("details-more", false), ("card", true)] {
        rt.update(|state, _| state.open_item_menu(anchor.into(), listed.clone()));
        rt.frame(0.);
        assert_eq!(rt.find("menu-watch-together").is_some(), offered);
        rt.update(|state, _| state.dismiss_panel());
        rt.frame(0.);
    }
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
fn what_plays_can_become_a_room_without_leaving_the_player() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    rt.state.machine_id = Some("den".into());
    let film: crate::metadata::Metadata = serde_json::from_value(serde_json::json!({
        "ratingKey":"101","type":"movie","title":"First Light","duration":600_000,
        "Media":[{"Part":[{"key":"/library/parts/42/video.mp4"}]}]
    }))?;
    let details = crate::catalog::PlaybackDetails {
        item: Some(Box::new(film)),
        ..Default::default()
    };
    let opened = Update::Details(details, rune::NativeSurface::new());
    deliver(&mut rt, &updates, opened)?;
    let mut tel = rt.state.video.telemetry();
    (tel.media_key, tel.state) = ("101".into(), TransportState::Paused);
    let plays = |tel: &crate::playback::PlaybackTelemetry| {
        Update::Player("First Light".into(), tel.clone(), None)
    };
    // Neither a channel nor a song has anybody to share it with.
    for kind in [MediaKind::LiveTv, MediaKind::Music] {
        let mut other = tel.clone();
        other.media_kind = kind;
        deliver(&mut rt, &updates, plays(&other))?;
        assert!(rt.find("player-together").is_none());
    }
    tel.media_kind = MediaKind::Movie;
    deliver(&mut rt, &updates, plays(&tel))?;
    // It stands right before the settings, also with a queue.
    let queued = rt.state.playing_to_share().ok_or("nothing to share")?;
    deliver(&mut rt, &updates, Update::Queue(vec![queued]))?;
    rt.frame(0.);
    let places = ["player-queue", "player-together", "player-settings"].map(|key| rt.find(key));
    let [Some(queue), Some(people), Some(settings)] = places else {
        return Err("a button is missing".into());
    };
    assert!(queue.0 < people.0 && people.0 < settings.0);
    commands.try_iter().for_each(drop);

    rt.click("player-together");
    rt.frame(0.);
    assert!(matches!(commands.try_recv()?, Command::Friends));
    // Closing the list changes nothing.
    rt.state.handle_key(&Key::Escape);
    assert!(rt.state.player_open() && commands.try_recv().is_err());

    // The key on the keyboard is for what plays too, whatever the page behind shows.
    rt.state.handle_key(&Key::Text("i".into()));
    let friends = serde_json::from_value(serde_json::json!([{"id":3,"title":"Kim"}]))?;
    deliver(&mut rt, &updates, Update::Friends(friends))?;
    rt.click("friends-confirm");
    let created = commands.try_iter().find_map(|cmd| match cmd {
        Command::Create(item, _) => Some(item.key().to_owned()),
        _ => None,
    });
    assert_eq!(created.as_deref(), Some("101"));

    let screen = rt.state.screen;
    let mut room = WatchTogetherState::demo();
    room.phase = RoomPhase::Started;
    deliver(&mut rt, &updates, Update::Room(Box::new(room)))?;
    assert!(rt.state.player_open(), "the viewer stays in the player");
    assert_eq!(rt.state.screen, screen);
    assert!(matches!(rt.state.panel, Panel::Closed));
    assert!(rt.find("player-together").is_none());
    assert!(rt.find("transport-toggle-room").is_some(), "in its place");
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
    assert!(tree.contains("Ready") && tree.contains("Invited"));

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

    // Anybody's Start opens the player for everyone, wherever they are.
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

#[test]
fn friends_are_read_once_for_their_pictures_when_somebody_is_on_screen() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let asked = || {
        let sent = commands.try_iter();
        sent.filter(|cmd| matches!(cmd, Command::Faces)).count()
    };
    let rooms = |state: &DesktopState, ids: &[u64]| -> Result<Update, serde_json::Error> {
        let users: Vec<_> = ids.iter().map(|id| serde_json::json!({"id": id})).collect();
        let rooms = serde_json::json!([{"id": "room", "title": "Room", "users": users}]);
        let request = Arc::downgrade(&state.rooms_request);
        Ok(Update::Rooms(request, Ok(serde_json::from_value(rooms)?)))
    };
    let alone = rooms(&rt.state, &[1])?;
    deliver(&mut rt, &updates, alone)?;
    assert_eq!(asked(), 0);

    for _ in 0..2 {
        let company = rooms(&rt.state, &[1, 2])?;
        deliver(&mut rt, &updates, company)?;
    }
    assert_eq!(asked(), 1);
    assert_eq!(rt.state.face_of(2), None);

    let friends = serde_json::json!([{"id": 2, "title": "Maya", "thumb": "https://plex.tv/maya"}]);
    let friends = Update::Faces(serde_json::from_value(friends)?);
    deliver(&mut rt, &updates, friends)?;
    assert_eq!(rt.state.face_of(2), Some("https://plex.tv/maya"));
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
