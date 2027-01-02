//! State transitions, driven through the headless view where a control is involved.
mod steady;
use super::*;
use crate::{
    catalog::{Catalog, Collection, Watchlist},
    live::{Installed, LibraryCommand, ListSource, Opening, SectionContent, Update},
    servers::ServerLibrary,
};
use rune::Key;

#[test]
fn stale_section_and_watchlist_updates_do_not_repopulate_the_new_catalog() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let state = &mut rt.state;
    let old = Arc::downgrade(&state.library.request);
    state.load_library();
    let old_watchlist = Arc::downgrade(&state.watchlist_request);
    state.load_watchlist();
    let Some(Command::Watchlist(current, _)) = commands.try_iter().last() else {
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
        ..Default::default()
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
    assert!(state.watchlist_items()[0].is_watched());
    state.open_watchlist_item(0);
    assert!(matches!(state.page(), Some(Page::Item(key)) if key == "7"));
    Ok(())
}

#[test]
fn a_library_that_cannot_be_read_says_so_instead_of_being_empty() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    rt.state.open_library(Some(0));
    rt.state.library_pivot = LibraryPivot::Collections;
    let request = Arc::downgrade(&rt.state.library.request);
    let gone = || crate::net::Error::Transport("/library/sections/2/collections".into());
    let failed = SectionContent::Collections(Err(gone()));
    deliver(&mut rt, &updates, Update::Section(request.clone(), failed))?;
    let why = rt.state.library.failure(LibraryPivot::Collections);
    let why = why.ok_or("it says nothing")?;
    // In words, without the address that was asked.
    assert!(why.starts_with("Plex did not answer") && !why.contains("/library"));
    let tree = rt.accessibility_json().to_string();
    assert!(tree.contains("Try Again") && !tree.contains("No collections"));

    commands.try_iter().for_each(drop);
    rt.state.retry_library();
    assert!(
        commands
            .try_iter()
            .any(|c| matches!(c, Command::Section(..)))
    );
    assert!(
        rt.state
            .library
            .failure(LibraryPivot::Collections)
            .is_none()
    );
    // Once read, a list stays when it cannot be read again.
    let list = SectionContent::Collections(Ok(vec![Collection {
        rating_key: "901".into(),
        title: "Heists".into(),
        child_count: Some(1),
        thumb: None,
        ..Default::default()
    }]));
    deliver(&mut rt, &updates, Update::Section(request.clone(), list))?;
    let failed = SectionContent::Collections(Err(gone()));
    deliver(&mut rt, &updates, Update::Section(request, failed))?;
    assert!(
        rt.state
            .library
            .failure(LibraryPivot::Collections)
            .is_none()
    );
    assert_eq!(rt.state.library.collections.iter().flatten().count(), 1);
    Ok(())
}

/// The server that does not answer, as the worker tells it.
fn gone() -> Box<crate::reach::Reaching> {
    use crate::reach::{Next, Reaching, Unreached, Why};
    Box::new(Reaching {
        failure: Some(Unreached {
            why: Why::Server,
            server: Some(("haus".into(), "Haus".into())),
            servers: vec![],
        }),
        next: Next::Waiting(3),
        ..Reaching::first(Some("Haus".into()), Some("Augie".into()))
    })
}

#[test]
fn a_server_that_is_gone_is_said_once_and_its_page_fills_in_when_it_is_back() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    rt.state.open_library(Some(0));
    rt.state.library_pivot = LibraryPivot::Library;
    let lost = || crate::net::Error::Transport("/library".into());
    let request = Arc::downgrade(&rt.state.library.grid.request);
    deliver(&mut rt, &updates, Update::Grid(request, Err(lost())))?;
    let reads = |rt: &rune::Runtime<DesktopState>, words: &str| {
        rt.accessibility_json().to_string().contains(words)
    };
    assert!(reads(&rt, "Plex did not answer"));

    deliver(&mut rt, &updates, Update::Gone(Some(gone())))?;
    for words in [
        "Cannot reach Haus",
        "It does not answer.",
        "Trying again in 3 s",
        "Choose Server",
    ] {
        assert!(reads(&rt, words), "missing {words}");
    }
    // The page does not say it again.
    assert!(!reads(&rt, "Plex did not answer"));
    assert!(rt.find("retry-library").is_none());
    // A press that needs the server says what it waits for.
    deliver(&mut rt, &updates, Update::Failed(lost()))?;
    assert_eq!(rt.state.status, "That has to wait until Haus answers.");
    rt.click("gone-again");
    let asked = |cmd| matches!(cmd, Command::TryAgain { restart: false });
    assert!(commands.try_iter().any(asked));

    deliver(&mut rt, &updates, Update::Gone(None))?;
    assert!(!reads(&rt, "Cannot reach Haus"));
    assert!(rt.state.status.is_empty());
    let sent: Vec<_> = commands.try_iter().collect();
    let request = sent.iter().find_map(|cmd| match cmd {
        Command::Grid(request, ..) => Some(request.clone()),
        _ => None,
    });
    assert!(sent.iter().any(|cmd| matches!(cmd, Command::Section(..))));
    let film = Metadata::named(crate::metadata::Kind::Movie, "7", "Heat");
    let page = crate::catalog::Page {
        start: 0,
        items: vec![film],
        sent: 1,
        total: 1,
    };
    let request = request.ok_or("the grid was not read again")?;
    deliver(&mut rt, &updates, Update::Grid(request, Ok(page)))?;
    assert_eq!(rt.state.library.grid.items.len(), 1);

    // Gone again, what there is stays, and says that it is from last time.
    commands.try_iter().for_each(drop);
    deliver(&mut rt, &updates, Update::Gone(Some(gone())))?;
    assert!(reads(&rt, "You are seeing what was here last time."));
    assert_eq!(rt.state.library.grid.items.len(), 1);
    deliver(&mut rt, &updates, Update::Gone(None))?;
    let held = commands.try_iter().find_map(|cmd| match cmd {
        Command::Grid(.., held) => Some(held),
        _ => None,
    });
    assert_eq!(held, Some(1));
    assert_eq!(rt.state.library.grid.items.len(), 1);
    Ok(())
}

#[test]
fn a_page_with_nothing_on_it_says_in_its_middle_that_the_server_is_gone() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    let lost = || crate::net::Error::Transport("/library".into());
    let shows = |rt: &rune::Runtime<DesktopState>, words: &str| {
        rt.accessibility_json().to_string().contains(words)
    };
    rt.state.open_library(Some(0));
    let request = Arc::downgrade(&rt.state.library.request);
    let grid = Arc::downgrade(&rt.state.library.grid.request);
    for content in [
        SectionContent::Hubs(Err(lost())),
        SectionContent::Collections(Err(lost())),
        SectionContent::Playlists(Err(lost())),
        SectionContent::Categories(Err(lost())),
    ] {
        deliver(&mut rt, &updates, Update::Section(request.clone(), content))?;
    }
    deliver(&mut rt, &updates, Update::Grid(grid, Err(lost())))?;
    // It is only looked for yet, as when the app starts.
    let looked_for = crate::reach::Reaching::first(Some("Haus".into()), None);
    let looked_for = Update::Gone(Some(Box::new(looked_for)));
    deliver(&mut rt, &updates, looked_for)?;
    assert!(shows(&rt, "Loading recommendations"));
    assert!(rt.find("retry-library").is_none());
    deliver(&mut rt, &updates, Update::Gone(Some(gone())))?;
    for pivot in LibraryPivot::ALL {
        rt.state.library_pivot = pivot;
        rt.update(|_, _| {});
        rt.frame(0.);
        let (x, y) = rt.find("gone-title").ok_or("nothing is said")?;
        let (w, h) = crate::DEFAULT_WINDOW_SIZE;
        assert!(x > w / 2. && y > h / 3., "{pivot:?} says it at {x}, {y}");
        assert!(rt.find("gone-again").is_some() && rt.find("library-tabs").is_some());
        assert!(!shows(&rt, "Waiting for Haus to show"), "{pivot:?}");
        assert!(rt.find("retry-library").is_none());
    }
    let season = Metadata::named(crate::metadata::Kind::Season, "7", "Season 1");
    rt.state.open_metadata(&season);
    let request = commands.try_iter().find_map(|cmd| match cmd {
        Command::Item(request, ..) => Some(request),
        _ => None,
    });
    let request = request.ok_or("the season was not read")?;
    let update = Update::Item(request, "7".into(), Err(lost()));
    deliver(&mut rt, &updates, update)?;
    assert!(shows(&rt, "Waiting for Haus to show what is inside"));
    rt.state.search_for("heat");
    let request = commands.try_iter().find_map(|cmd| match cmd {
        Command::Search(request, _) => Some(request),
        _ => None,
    });
    let request = request.ok_or("nothing was searched")?;
    deliver(&mut rt, &updates, Update::SearchDone(request))?;
    assert!(shows(&rt, "The search goes on once Haus is back."));
    assert!(!shows(&rt, "Check your connection"));

    // Back, all of it is on its way. Nothing says that it failed.
    rt.state.panel = Panel::Closed;
    deliver(&mut rt, &updates, Update::Gone(None))?;
    assert!(shows(&rt, "Loading what is inside"));
    assert!(!shows(&rt, "Plex did not answer"));
    rt.state.close_page();
    for pivot in LibraryPivot::ALL {
        rt.state.library_pivot = pivot;
        rt.update(|_, _| {});
        rt.frame(0.);
        assert!(!shows(&rt, "Plex did not answer"), "{pivot:?}");
        assert!(shows(&rt, "Loading"), "{pivot:?} is blank");
    }
    Ok(())
}

#[test]
fn a_library_read_again_keeps_the_viewer_where_they_are() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    rt.state.open_library(Some(1));
    let film = Metadata::named(crate::metadata::Kind::Movie, "7", "Heat");
    rt.state.open_metadata(&film);
    commands.try_iter().for_each(drop);
    let Update::Library(mut again) = installed(0, 1, None) else {
        return Err("no library".into());
    };
    again.renews = true;
    // A library that is new on the server moves the others.
    again.catalog.shelves.swap(0, 1);
    deliver(&mut rt, &updates, Update::Library(again))?;
    assert!(matches!(rt.state.page(), Some(Page::Item(key)) if key == "7"));
    assert_eq!(rt.state.selection.0, 0);
    let read = |cmd| matches!(cmd, Command::Item(_, key, _) if key == "7");
    assert!(commands.try_iter().any(read));
    Ok(())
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
fn a_found_person_opens_their_page_on_the_server_that_knows_them() -> TestResult {
    use crate::catalog::Person;
    let (mut rt, commands, updates) = online()?;
    rt.state.machine_id = Some("here".into());
    let person = |number: Option<u64>, key: &str| Person {
        name: "Ana Reyes".into(),
        thumb: None,
        number,
        key: key.into(),
        libraries: vec!["Movies".into(), "TV Shows".into()],
    };
    let open = |rt: &mut rune::Runtime<DesktopState>, machine: &str, person| -> TestResult {
        rt.state.pages.clear();
        rt.state.search_for("ana");
        let request = commands.try_iter().find_map(|cmd| match cmd {
            Command::Search(request, _) => Some(request),
            _ => None,
        });
        let page = crate::catalog::SearchPage {
            items: vec![],
            people: vec![person],
        };
        let request = request.ok_or("search request")?;
        deliver(
            rt,
            &updates,
            Update::Found(request, machine.into(), Ok(page)),
        )?;
        assert!(
            rt.accessibility_json()
                .to_string()
                .contains("Movies · TV Shows")
        );
        rt.state.handle_key(&Key::Enter);
        Ok(())
    };
    for machine in ["here", "there"] {
        open(
            &mut rt,
            machine,
            person(Some(5), "/library/sections/1/all?actor=5"),
        )?;
        if machine == "there" {
            assert!(rt.state.page().is_none());
            let elsewhere = commands.try_iter().find_map(|cmd| match cmd {
                Command::OpenElsewhere(server, open) if server == "there" => Some(open),
                _ => None,
            });
            rt.state.machine_id = Some("there".into());
            rt.state.open_now(elsewhere.ok_or("switch to the server")?);
        }
        assert!(matches!(
            rt.state.page(),
            Some(Page::Person { number: 5, .. })
        ));
    }
    // The server has no number for a director, only a list.
    let list = "/library/sections/1/all?director=7";
    open(&mut rt, "there", person(None, list))?;
    assert!(matches!(rt.state.page(), Some(Page::Titles { title, .. }) if title == "Ana Reyes"));
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::List(_, ListSource::Path(path), _) if path == list))
    );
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
            Command::List(_, ListSource::Collection(key), _) if key == "901"
        )));
    }
    Ok(())
}

#[test]
fn a_collection_plays_its_first_title_and_songs_go_on_through_the_list() -> TestResult {
    use crate::{catalog::Page as Titles, metadata::Kind};
    let (mut rt, commands, updates) = online()?;
    let title = |key: &str, kind: &str| -> serde_json::Result<Metadata> {
        serde_json::from_value(serde_json::json!({
            "ratingKey": key, "type": kind, "title": key, "duration": 540_000,
            "Media": [{"audioCodec": "mp3", "Part": [{"key": "/file.mp3"}]}]
        }))
    };
    let open = |rt: &mut rune::Runtime<DesktopState>, pages: Vec<Titles>| -> TestResult {
        rt.state.pages.clear();
        let collection = Metadata::named(Kind::Collection, "901", "Heists");
        rt.state.open_metadata(&collection);
        let request = commands.try_iter().find_map(|cmd| match cmd {
            Command::List(request, ..) => Some(request),
            _ => None,
        });
        let request = request.ok_or("list request")?;
        for page in pages {
            // Half a list would end in the middle, so Play waits for all of it.
            rt.state.play_list();
            assert!(
                !commands
                    .try_iter()
                    .any(|cmd| matches!(cmd, Command::Play(..) | Command::PlaySongs(..)))
            );
            deliver(rt, &updates, Update::List(request.clone(), Ok(page)))?;
        }
        Ok(())
    };

    let films = vec![title("heat", "movie")?, title("ronin", "movie")?];
    open(
        &mut rt,
        vec![Titles {
            start: 0,
            items: films,
            sent: 2,
            total: 2,
        }],
    )?;
    let tree = rt.accessibility_json().to_string();
    assert!(tree.contains("2 items · 18m") && tree.contains("Collection"));
    assert!(rt.find("list-shuffle").is_none());
    rt.click("list-play");
    let played = commands.try_iter().find_map(|cmd| match cmd {
        Command::Play(item, ..) => Some(item.key().to_owned()),
        _ => None,
    });
    assert_eq!(played.as_deref(), Some("heat"));

    let page = |key: &str, start| -> serde_json::Result<Titles> {
        Ok(Titles {
            start,
            items: vec![title(key, "track")?],
            sent: 1,
            total: 2,
        })
    };
    open(&mut rt, vec![page("one", 0)?, page("two", 1)?])?;
    let queued = |command: &str, rt: &mut rune::Runtime<DesktopState>| {
        rt.click(command);
        commands.try_iter().find_map(|cmd| match cmd {
            Command::PlaySongs(songs, place) => Some((
                songs.iter().map(|s| s.key().to_owned()).collect::<Vec<_>>(),
                place,
            )),
            _ => None,
        })
    };
    let all = vec!["one".to_owned(), "two".to_owned()];
    assert_eq!(queued("list-play", &mut rt), Some((all.clone(), 0)));
    let (mut mixed, place) = queued("list-shuffle", &mut rt).ok_or("nothing was mixed")?;
    mixed.sort();
    assert_eq!((mixed, place), (all, 0));

    let show = Metadata::named(Kind::Show, "orbital", "Orbital");
    open(
        &mut rt,
        vec![Titles {
            start: 0,
            items: vec![show],
            sent: 1,
            total: 1,
        }],
    )?;
    assert!(rt.find("list-play").is_none());
    Ok(())
}

#[test]
fn a_playlist_has_the_same_header_and_keeps_its_rows() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let playlist = serde_json::from_value(serde_json::json!(
        {"ratingKey": "31", "playlistType": "video", "title": "Friday", "leafCount": 1}
    ))?;
    rt.state.open_playlist(playlist);
    let request = commands.try_iter().find_map(|cmd| match cmd {
        Command::List(request, ..) => Some(request),
        _ => None,
    });
    let film = serde_json::from_value(serde_json::json!({
        "ratingKey": "heat", "type": "movie", "title": "Heat", "duration": 540_000,
        "Media": [{"Part": [{"key": "/file.mp4"}]}]
    }))?;
    let page = crate::catalog::Page {
        start: 0,
        items: vec![film],
        sent: 1,
        total: 1,
    };
    let request = request.ok_or("list request")?;
    deliver(&mut rt, &updates, Update::List(request, Ok(page)))?;
    let tree = rt.accessibility_json().to_string();
    assert!(tree.contains("1 item · 9m") && tree.contains("Playlist"));
    for key in [
        "list-play",
        "delete-playlist",
        "rename-playlist",
        "playlist-item-0",
    ] {
        assert!(rt.find(key).is_some(), "{key}");
    }
    Ok(())
}

#[test]
fn a_playlist_of_videos_is_reordered_and_shortened_in_its_list() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    let open = |rt: &mut rune::Runtime<DesktopState>, smart: bool| -> TestResult {
        let playlist = serde_json::from_value(serde_json::json!({
            "ratingKey": "31", "playlistType": "video", "title": "Friday", "smart": smart
        }))?;
        let items = ["11", "12", "13"].map(|id| {
            let film = serde_json::json!({
                "ratingKey": id, "type": "movie", "title": format!("Film {id}"), "year": 1995,
                "duration": 5_400_000, "viewOffset": 1_800_000, "playlistItemID": id
            });
            serde_json::from_value(film)
        });
        let items = items.into_iter().collect::<Result<Vec<_>, _>>()?;
        rt.update(|state, _| {
            state.show_page(Page::Playlist {
                playlist,
                rename: Box::default(),
                list: Listing::ready(items),
                landing: None,
            });
        });
        rt.frame(0.);
        Ok(())
    };
    let sent = || -> Vec<_> {
        let changes = commands.try_iter().filter_map(|cmd| match cmd {
            Command::Library(_, LibraryCommand::MovePlaylistItem(_, id, after)) => {
                Some((id, after))
            }
            Command::Library(_, LibraryCommand::RemovePlaylistItem(_, id)) => {
                Some((id, Some("gone".into())))
            }
            _ => None,
        });
        changes.collect()
    };
    let change = |id: &str, after: &str| vec![(id.to_owned(), Some(after.to_owned()))];

    open(&mut rt, false)?;
    let tree = rt.accessibility_json().to_string();
    assert!(tree.contains("Film 11, 1995, 1h 30m, 1h left"), "{tree}");
    let (x, y) = rt.find("playlist-move-0").ok_or("no handle")?;
    let (_, below) = rt.find("playlist-item-1").ok_or("no row")?;
    rt.pointer_move(x, y);
    rt.pointer_down(x, y);
    for step in 1..=8 {
        rt.pointer_move(x, y + (below + 12. - y) * step as f32 / 8.);
        rt.frame(0.02);
    }
    assert!(rt.find("playlist-landing").is_some());
    rt.pointer_up(x, below + 12.);
    rt.frame(0.02);
    assert!(rt.find("playlist-landing").is_none());
    assert_eq!(sent(), change("11", "12"));
    // It opened no title on the way.
    assert!(matches!(rt.state.page(), Some(Page::Playlist { .. })));
    rt.click("playlist-remove-0");
    rt.frame(0.02);
    assert_eq!(sent(), change("12", "gone"));
    assert!(rt.find("playlist-item-1").is_some() && rt.find("playlist-item-2").is_none());

    open(&mut rt, true)?;
    assert!(rt.find("playlist-item-2").is_some());
    assert!(rt.find("playlist-move-0").is_none() && rt.find("playlist-remove-0").is_none());
    Ok(())
}

#[test]
fn an_album_of_long_tracks_gives_its_length_and_counts_no_songs() -> TestResult {
    use crate::{catalog::ItemPage, metadata::Kind};
    let heading = |minutes: u64| -> Result<String, Box<dyn std::error::Error>> {
        let (mut rt, _commands, _updates) = online()?;
        let track = serde_json::from_value(serde_json::json!({
            "ratingKey": "one", "type": "track", "title": "One", "duration": minutes * 60_000,
            "Media": [{"Part": [{"key": "/file.mp3"}]}]
        }))?;
        let page = ItemPage {
            item: Metadata::named(Kind::Album, "album", "Tides"),
            children: vec![track],
            target: None,
        };
        let load = Load::Ready;
        rt.update(|state, _| {
            let view = ItemView {
                page,
                load,
                is_early: false,
            };
            state.item_views.insert("album".into(), view);
            state.show_page(Page::Item("album".into()));
        });
        rt.frame(0.);
        Ok(rt.accessibility_json().to_string())
    };
    let book = heading(31 * 60 + 18)?;
    assert!(book.contains("\"31h 18m\"") && !book.contains("1 song"));
    assert!(heading(4)?.contains("\"1 song\""));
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

pub(super) fn show(key: &str, leaf_count: u64, viewed_leaf_count: u64) -> crate::catalog::Show {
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
    // They came while the viewer looked at Home, and lead it the next time.
    rt.state.open_home();
    assert_eq!(
        rt.state.home_rows(),
        [
            HomeRow::WatchTogether,
            HomeRow::ContinueWatching,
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
fn a_member_of_a_cast_opens_with_what_they_are_in() -> TestResult {
    use crate::{
        catalog::{Appearances, ItemPage},
        metadata::Kind,
    };
    let (mut rt, commands, updates) = online()?;
    let film: Metadata = serde_json::from_value(serde_json::json!({
        "ratingKey": "heat", "type": "movie", "title": "Heat",
        "Role": [
            {"id": 9, "filter": "actor=5", "tag": "Ana Reyes", "role": "Captain"},
            {"tag": "Nobody Known"}
        ]
    }))?;
    rt.state.item_views.insert(
        "heat".into(),
        ItemView {
            page: ItemPage {
                item: film,
                children: vec![],
                target: None,
            },
            load: Load::Ready,
            is_early: false,
        },
    );
    rt.state.show_page(Page::Item("heat".into()));
    rt.frame(0.);
    // Without a number the server cannot say what else somebody is in.
    rt.click("cast-1");
    assert!(matches!(rt.state.page(), Some(Page::Item(_))));
    rt.click("cast-0");
    let asked = commands.try_iter().find_map(|command| match command {
        Command::Person(request, number) => Some((request, number)),
        _ => None,
    });
    let (request, number) = asked.ok_or("nothing was asked")?;
    assert_eq!(number, 5);
    rt.frame(0.);
    assert!(rt.find("person-name").is_some());

    let gone = crate::net::Error::Transport("/library".into());
    deliver(&mut rt, &updates, Update::Person(request, Err(gone)))?;
    rt.click("retry-person");
    let again = commands.try_iter().find_map(|command| match command {
        Command::Person(request, 5) => Some(request),
        _ => None,
    });
    let found = Appearances {
        movies: vec![Metadata::named(Kind::Movie, "heat", "Heat")],
        shows: vec![Metadata::named(Kind::Show, "orbital", "Orbital")],
        episodes: vec![],
    };
    let again = again.ok_or("it did not ask again")?;
    deliver(&mut rt, &updates, Update::Person(again, Ok(found)))?;
    rt.frame(0.);
    assert!(rt.find("person-0").is_some() && rt.find("person-1").is_some());
    // The arrow keys move through both rows, and the page leads back to the film.
    for key in [Key::Down, Key::Down, Key::Enter] {
        rt.state.handle_key(&key);
    }
    assert!(matches!(rt.state.page(), Some(Page::Item(key)) if key == "orbital"));
    rt.state.close_page();
    rt.state.close_page();
    assert!(matches!(rt.state.page(), Some(Page::Item(key)) if key == "heat"));
    Ok(())
}

#[test]
fn a_continue_watching_card_plays_at_once() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    let movie = rt.state.shelves[0].items[0].clone();
    let key = movie.key().to_owned();
    rt.state.shelves.push(LibraryShelf {
        shelf_id: "recent".into(),
        title: "Continue Watching".into(),
        kind: MediaKind::Movie,
        items: vec![movie],
    });
    rt.state.open_home();
    rt.frame(0.);
    rt.click("tile-0-0-play");
    let played = commands
        .try_iter()
        .any(|cmd| matches!(cmd, Command::Play(item, ..) if item.key() == key));
    assert!(played);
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
        ..Default::default()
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
fn watch_together_on_a_show_waits_for_the_episode_it_goes_on_with() -> TestResult {
    use crate::{catalog::ItemPage, metadata::Kind};
    let (mut rt, commands, updates) = online()?;
    let show = Metadata::named(Kind::Show, "orbital", "Orbital");
    rt.state.watch_together_later(&show);
    let asked = commands.try_iter().find_map(|command| match command {
        Command::Item(request, key, _) => Some((request, key)),
        _ => None,
    });
    let (request, key) = asked.ok_or("the show was not read")?;
    assert!(matches!(rt.state.panel, Panel::Closed));
    let episode: Metadata = serde_json::from_value(serde_json::json!({
        "ratingKey": "e1", "type": "episode", "title": "Orbit 1", "duration": 100_000,
        "grandparentTitle": "Orbital", "parentIndex": 1, "index": 1,
        "Media": [{"Part": [{"key": "/e1.mp4"}]}]
    }))?;
    let page = ItemPage {
        item: show,
        children: vec![],
        target: episode.playable("").map(Box::new),
    };
    let answer = Update::Item(request, key, Ok(Box::new(page)));
    deliver(&mut rt, &updates, answer)?;
    let Panel::Friends { to, .. } = &rt.state.panel else {
        return Err("no friends to pick".into());
    };
    assert!(matches!(to, InviteTo::NewRoom(item) if item.key() == "e1"));
    Ok(())
}

#[test]
fn a_show_that_could_not_be_read_is_not_called_empty() -> TestResult {
    use crate::metadata::Kind;
    let (mut rt, commands, updates) = online()?;
    let show = Metadata::named(Kind::Show, "orbital", "Orbital");
    rt.state.watch_together_later(&show);
    let asked = commands.try_iter().find_map(|command| match command {
        Command::Item(request, key, _) => Some((request, key)),
        _ => None,
    });
    let (request, key) = asked.ok_or("the show was not read")?;
    let failed = crate::net::Error::Status("item".into(), 503);
    deliver(&mut rt, &updates, Update::Item(request, key, Err(failed)))?;
    assert_eq!(
        rt.state.status,
        "Orbital could not be opened together. Plex has a problem right now. Try again in a moment."
    );
    Ok(())
}

pub(super) type TestResult = Result<(), Box<dyn std::error::Error>>;

pub(super) fn signed_in(id: u64) -> Account {
    serde_json::from_value(serde_json::json!({ "id": id })).unwrap_or_default()
}

/// The demo catalog with a worker whose commands and updates the test holds.
pub(super) fn online() -> Result<Live, Box<dyn std::error::Error>> {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (controller, commands, updates) = Controller::test_channels();
    rt.state.mode = Mode::Online(controller);
    rt.state.room = WatchTogetherState::empty("desktop", &[]);
    rt.frame(0.);
    Ok((rt, commands, updates))
}

pub(super) fn pin(machine: &str, key: &str, title: &str) -> PinnedSource {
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

pub(super) fn library(machine: &str, key: &str, title: &str) -> ServerLibrary {
    ServerLibrary {
        source: Arc::new(pin(machine, key, title)),
        kind: MediaKind::Tv,
    }
}

/// `haus`, `cabin` and `attic`, with `active` connected. Its section 1 shares its key with
/// libraries on the other servers, as real servers do.
pub(super) fn installed(active: usize, account: u64, open: Option<&str>) -> Update {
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
        renews: false,
        is_kept: false,
        company: Default::default(),
        places: Default::default(),
    }))
}

pub(super) type Requests = Vec<(std::sync::Weak<()>, String)>;

/// Library-list requests sent since the last call, in order.
pub(super) fn listed(commands: &std::sync::mpsc::Receiver<Command>) -> Requests {
    commands
        .try_iter()
        .filter_map(|cmd| match cmd {
            Command::ServerLibraries(request, machine) => Some((request, machine)),
            _ => None,
        })
        .collect()
}

pub(super) type Live = (
    rune::Runtime<DesktopState>,
    std::sync::mpsc::Receiver<Command>,
    std::sync::mpsc::Sender<Update>,
);

pub(super) fn deliver(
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
        catalog.hubs_error = Some("The rows make no sense.".into());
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
    assert!(
        rt.state.status.contains("The rows make no sense."),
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

    // Opening Home asked for its rows as well. Failing again is said again.
    rt.state.status.clear();
    let request = Arc::downgrade(&rt.state.hubs_request);
    let failed = Err(crate::net::Error::Invalid("/hubs".into()));
    deliver(&mut rt, &updates, Update::HomeHubs(request, failed))?;
    assert!(
        rt.state
            .status
            .contains("The rows of Home could not be read.")
    );
    Ok(())
}

#[test]
fn skeletons_run_past_the_bottom_of_any_window() -> TestResult {
    for size in [(1280., 720.), (1000., 1400.), (2560., 1440.)] {
        let (mut rt, _commands, updates) = online()?;
        let mut tall = crate::headless_runtime(size, 1.);
        std::mem::swap(&mut tall.state, &mut rt.state);
        let mut rt = tall;
        deliver(&mut rt, &updates, installed(0, 1, None))?;
        rt.state.open_library(Some(0));
        for (pivot, key) in [
            (LibraryPivot::Recommended, "rails-loading"),
            (LibraryPivot::Library, "grid-loading"),
            (LibraryPivot::Collections, "grid-loading"),
            (LibraryPivot::Playlists, "grid-loading"),
        ] {
            rt.update(|state, _| state.library_pivot = pivot);
            rt.frame(0.);
            let mut found = rt.elements().into_iter();
            let blank = found.find(|e| e.key.as_deref() == Some(key));
            let [_, y, _, h] = blank.ok_or(key)?.rect;
            assert!(y + h >= size.1, "{pivot:?} ends at {} in {size:?}", y + h);
        }
    }
    Ok(())
}

#[test]
fn a_search_is_remembered_when_it_led_somewhere() -> TestResult {
    let (mut rt, _commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    let found = || crate::catalog::SearchPage {
        items: vec![Metadata::named(crate::metadata::Kind::Movie, "7", "Orbit")],
        people: vec![],
    };
    // Typing alone leaves no trace, and neither does a setting found by its name.
    rt.state.search_for("orb");
    rt.state.search_for("light");
    rt.state.choose_cursor();
    assert!(rt.state.recent_searches().is_empty());
    for words in ["Orbit", "gravity", " orbit "] {
        rt.state.search_for(words);
        let request = match &rt.state.panel {
            Panel::Search(palette) => palette.request(),
            _ => return Err("no search".into()),
        };
        deliver(
            &mut rt,
            &updates,
            Update::Found(request, "haus".into(), Ok(found())),
        )?;
        rt.state.choose_cursor();
    }
    assert_eq!(rt.state.recent_searches(), ["orbit", "gravity"]);
    // Enter before there are results counts too.
    rt.state.search_for("sintel");
    rt.state.choose_cursor();
    assert_eq!(rt.state.recent_searches(), ["sintel", "orbit", "gravity"]);

    // They come before the actions, and one is searched again from there.
    let show = |rt: &mut rune::Runtime<DesktopState>| {
        rt.update(|state, _| state.begin_search());
        rt.frame(0.);
    };
    show(&mut rt);
    let rows = rt.state.search_palette().map(Palette::rows);
    assert_eq!(
        rows.and_then(|rows| rows.first().copied()),
        Some(Row::Recent(0))
    );
    rt.click("search-row-1");
    rt.frame(0.);
    let query = |state: &DesktopState| state.search_palette().map(|p| p.query().to_owned());
    assert_eq!(query(&rt.state).as_deref(), Some("orbit"));
    show(&mut rt);
    rt.click("search-forget-0");
    rt.frame(0.);
    assert_eq!(rt.state.recent_searches(), ["orbit", "gravity"]);
    assert_eq!(query(&rt.state).as_deref(), Some(""), "its row was pressed");
    // By keyboard too: the button after the field, not the row that is selected.
    for key in [Key::Tab, Key::Enter] {
        rt.key(rune::KeyEvent {
            key,
            mods: Default::default(),
        });
        rt.frame(0.);
    }
    assert!(rt.find("search-clear-recent").is_none());
    assert!(rt.state.recent_searches().is_empty());

    // Signing out removes those of every profile.
    rt.state.search_for("sintel");
    rt.state.choose_cursor();
    deliver(&mut rt, &updates, Update::Refused)?;
    assert!(rt.state.prefs.searches.is_empty());
    Ok(())
}
