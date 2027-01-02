//! What is on screen stays where it is when an answer arrives, and a button waits after its press.
use super::*;
use crate::{
    catalog::{ItemPage, LiveTv, Page as Titles},
    metadata::Kind,
    state::pages::ItemView,
};
use mpx_protocol::LiveTvChannel;
use serde_json::json;

type Found<T> = Result<T, Box<dyn std::error::Error>>;

fn at(rt: &rune::Runtime<DesktopState>, key: &str) -> Found<(f32, f32)> {
    rt.find(key)
        .ok_or_else(|| format!("{key} is not there").into())
}

fn films(names: &[&str]) -> Vec<Metadata> {
    let named = |name: &&str| Metadata::named(Kind::Movie, name, name);
    names.iter().map(named).collect()
}

fn hub(title: &str) -> Hub {
    Hub {
        hub_identifier: Some(title.into()),
        title: title.into(),
        kind: Some("movie".into()),
        items: films(&["7", "8"]),
        path: None,
        more: false,
    }
}

/// Home with so many rows that the last ones are out of sight.
fn home() -> Found<Live> {
    let (mut rt, commands, updates) = online()?;
    let mut update = installed(0, 1, None);
    if let Update::Library(installed) = &mut update {
        installed.catalog.hubs = ["One", "Two", "Three", "Four"].map(hub).into();
    }
    deliver(&mut rt, &updates, update)?;
    rt.frame(1.);
    Ok((rt, commands, updates))
}

#[test]
fn rooms_and_rows_that_come_late_move_nothing_the_viewer_sees() -> TestResult {
    let (mut rt, _commands, updates) = home()?;
    let before = (at(&rt, "hub-0")?, at(&rt, "hub-1")?);
    let rooms = |rooms| -> Found<Update> {
        let request = Arc::downgrade(&Arc::new(()));
        Ok(Update::Rooms(request, Ok(serde_json::from_value(rooms)?)))
    };
    let answer = |rt: &mut rune::Runtime<DesktopState>, list| -> TestResult {
        let Update::Rooms(_, list) = rooms(list)? else {
            return Err("no rooms".into());
        };
        let request = Arc::downgrade(&rt.state.rooms_request);
        deliver(rt, &updates, Update::Rooms(request, list))?;
        rt.frame(1.);
        Ok(())
    };
    answer(&mut rt, json!([{"id": "one", "title": "Orbit"}]))?;
    assert_eq!((at(&rt, "hub-0")?, at(&rt, "hub-1")?), before);
    assert!(rt.state.home_rows().contains(&HomeRow::WatchTogether));
    // Its poster is not here yet, and nothing else stands for it.
    assert!(rt.state.room_poster(&rt.state.rooms()[0]).is_none());

    // The next Home leads with them. One that ends leaves the rows under it alone too.
    rt.update(|state, _| state.open_home());
    rt.frame(1.);
    assert_eq!(rt.state.home_rows()[0], HomeRow::WatchTogether);
    let under = at(&rt, "hub-0")?;
    answer(&mut rt, json!([]))?;
    assert_eq!(at(&rt, "hub-0")?, under);
    rt.update(|state, _| state.open_home());
    assert!(!rt.state.home_rows().contains(&HomeRow::WatchTogether));
    Ok(())
}

#[test]
fn a_row_that_the_server_has_no_more_stays_while_it_is_seen() -> TestResult {
    let (mut rt, _commands, updates) = home()?;
    let titles = |rt: &rune::Runtime<DesktopState>| -> Vec<String> {
        let hubs = rt
            .state
            .home_rows()
            .into_iter()
            .filter_map(|row| match row {
                HomeRow::Hub(index) => Some(rt.state.hubs[index].title.clone()),
                _ => None,
            });
        hubs.collect()
    };
    let under = at(&rt, "hub-1")?;
    let request = Arc::downgrade(&rt.state.hubs_request);
    let fresh = ["Two", "Five", "Three"].map(hub).into();
    deliver(&mut rt, &updates, Update::HomeHubs(request, Ok(fresh)))?;
    rt.frame(1.);
    assert_eq!(titles(&rt)[..2], ["One", "Two"]);
    assert_eq!(at(&rt, "hub-0")?, under);
    rt.update(|state, _| state.open_home());
    assert_eq!(titles(&rt), ["Two", "Five", "Three"]);
    Ok(())
}

#[test]
fn rooms_stay_when_nobody_answers_and_go_with_the_profile() -> TestResult {
    let (mut rt, _commands, updates) = home()?;
    let rooms = serde_json::from_value(json!([{"id": "one", "title": "Orbit"}]))?;
    rt.update(|state, _| {
        state.show_invitations(rooms);
        state.open_home();
    });
    let request = Arc::downgrade(&rt.state.rooms_request);
    let lost = crate::net::Error::Transport("/rooms".into());
    deliver(&mut rt, &updates, Update::Rooms(request, Err(lost)))?;
    assert_eq!(rt.state.rooms().len(), 1);
    deliver(&mut rt, &updates, Update::Switched)?;
    assert!(rt.state.home_rows().is_empty());
    Ok(())
}

#[test]
fn a_server_that_is_looked_for_is_said_over_the_page() -> TestResult {
    let (mut rt, _commands, updates) = home()?;
    let before = at(&rt, "hub-0")?;
    deliver(&mut rt, &updates, Update::Gone(Some(gone())))?;
    rt.frame(1.);
    assert!(rt.find("server-gone").is_some());
    assert_eq!(at(&rt, "hub-0")?, before);
    Ok(())
}

#[test]
fn live_tv_and_the_watchlist_are_one_press_away() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let mut update = installed(0, 1, None);
    if let Update::Library(installed) = &mut update {
        let catalog = &mut installed.catalog;
        catalog.shelves.push(LibraryShelf {
            shelf_id: "Live TV".into(),
            title: "Live TV".into(),
            kind: MediaKind::LiveTv,
            items: vec![],
        });
        catalog.totals.push(0);
        (catalog.is_live_due, catalog.has_tuner) = (true, true);
    }
    deliver(&mut rt, &updates, update)?;
    rt.frame(1.);
    // The guide is read behind Home, and the way to it is there before it is.
    let asked = commands.try_iter().find_map(|command| match command {
        Command::Guide(request) => Some(request),
        _ => None,
    });
    let asked = asked.ok_or("the guide is not read")?;
    let more = at(&rt, "nav-more")?;
    assert!(rt.state.status.is_empty());
    rt.click("nav-live-tv");
    assert!(rt.state.is_guide());
    let channel = MediaItem::LiveTv(LiveTvChannel {
        number: "4.1".into(),
        channel_key: "c1".into(),
        call_sign: "ONE".into(),
        title: "One".into(),
        is_hd: false,
        artwork: Default::default(),
        server_machine_id: "haus".into(),
    });
    let live = LiveTv {
        channels: vec![channel],
        ..Default::default()
    };
    deliver(&mut rt, &updates, Update::Guide(asked, Ok(live)))?;
    rt.frame(1.);
    assert_eq!(at(&rt, "nav-more")?, more);

    rt.click("nav-watchlist");
    assert!(matches!(rt.state.page(), Some(Page::Watchlist)));
    assert!(rt.state.is_in_watchlist());
    Ok(())
}

/// Frames with the app's own look at its state between them, as it runs.
fn run(rt: &mut rune::Runtime<DesktopState>) {
    for _ in 0..3 {
        rt.update(|state, tx| state.follow_place(tx));
        rt.frame(1.);
    }
}

#[test]
fn back_leads_to_where_the_viewer_was() -> TestResult {
    let (mut rt, _commands, _updates) = home()?;
    run(&mut rt);
    let top = at(&rt, "hub-1")?;
    rt.update(|_, tx| tx.scroll_to_instant(crate::state::spot::HOME, 0.0, 240.0));
    run(&mut rt);
    let left = at(&rt, "hub-1")?;
    assert_eq!(left.1, top.1 - 240.0);
    // Another title from a page that is scrolled starts at its own top.
    let film = Metadata::named(Kind::Movie, "heat", "Heat");
    rt.update(|state, _| state.open_metadata(&film));
    run(&mut rt);
    rt.update(|state, _| state.close_page());
    run(&mut rt);
    assert_eq!(at(&rt, "hub-1")?, left);
    // A press on Home leads to its top.
    rt.update(|state, _| state.open_library(Some(0)));
    run(&mut rt);
    rt.update(|state, _| state.open_home());
    run(&mut rt);
    assert_eq!(at(&rt, "hub-1")?, top);
    Ok(())
}

#[test]
fn a_watchlist_that_cannot_be_read_is_not_called_empty() -> TestResult {
    let (mut rt, commands, updates) = home()?;
    let asked = |commands: &std::sync::mpsc::Receiver<Command>| {
        commands
            .try_iter()
            .filter_map(|command| match command {
                Command::Watchlist(request, _) => Some(request),
                _ => None,
            })
            .last()
    };
    let request = asked(&commands).ok_or("it is not read")?;
    let failed = Err(crate::net::Error::Transport("/watchlist".into()));
    deliver(&mut rt, &updates, Update::Watchlist(request, failed))?;
    // Going there asks again, and says so only if that fails too.
    rt.click("nav-watchlist");
    rt.frame(1.);
    assert!(rt.find("retry-watchlist").is_none());
    let request = asked(&commands).ok_or("it is not read again")?;
    let failed = Err(crate::net::Error::Transport("/watchlist".into()));
    deliver(&mut rt, &updates, Update::Watchlist(request, failed))?;
    rt.frame(1.);
    assert!(!rt.accessibility_json().to_string().contains("is empty"));
    rt.click("retry-watchlist");
    assert!(asked(&commands).is_some());
    Ok(())
}

/// A library whose grid is open, in the order its server calls its own.
fn grid() -> Found<Live> {
    let (mut rt, commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    rt.update(|state, _| state.open_library(Some(0)));
    rt.state.library_pivot = LibraryPivot::Library;
    let request = Arc::downgrade(&rt.state.library.request);
    let meta = serde_json::from_value(json!({"Type": [{
        "key": "/library/sections/1/all?type=1", "title": "Movies", "active": true,
        "Sort": [{"key": "titleSort", "title": "Title", "active": true},
            {"key": "addedAt", "title": "Date Added", "defaultDirection": "desc"}]
    }]}))?;
    deliver(&mut rt, &updates, Update::Meta(request, meta))?;
    list(&mut rt, &updates, &["Heat", "Ronin"], 2)?;
    Ok((rt, commands, updates))
}

fn list(
    rt: &mut rune::Runtime<DesktopState>,
    updates: &std::sync::mpsc::Sender<Update>,
    names: &[&str],
    total: usize,
) -> TestResult {
    let library = &rt.state.library;
    let request = library.grid_request();
    let page = Titles {
        start: 0,
        items: films(names),
        sent: names.len(),
        total,
    };
    deliver(rt, updates, Update::Grid(request, Ok(page)))?;
    rt.frame(1.);
    Ok(())
}

fn listed(rt: &rune::Runtime<DesktopState>) -> Vec<&str> {
    let items = rt.state.library.grid.items.iter();
    items.map(|item| &*item.title).collect()
}

#[test]
fn a_new_order_keeps_the_tiles_and_their_count_until_it_is_here() -> TestResult {
    let (mut rt, commands, updates) = grid()?;
    let old = rt.state.library.grid_request();
    let sort = rt.state.library.meta.types[0].sorts[1].clone();
    let count = at(&rt, "library-count")?;
    rt.update(|state, _| state.choose_sort(&sort));
    rt.frame(1.);
    assert_eq!(listed(&rt), ["Heat", "Ronin"]);
    assert_eq!(rt.state.library_count(), Some(2));
    assert_eq!(rt.state.library.waits_for(), Some(Choice::Sort));
    assert!(rt.find("grid-loading").is_none() && at(&rt, "library-count")?.1 == count.1);
    // A page of the last order that was on its way is not wanted any more.
    assert!(old.upgrade().is_none());
    assert!(
        commands
            .try_iter()
            .any(|command| matches!(command, Command::Grid(_, _, Some(_), 0)))
    );
    list(&mut rt, &updates, &["Ronin", "Heat", "Tenet"], 3)?;
    assert_eq!(listed(&rt), ["Ronin", "Heat", "Tenet"]);
    assert_eq!(rt.state.library_count(), Some(3));
    assert_eq!(rt.state.library.waits_for(), None);
    Ok(())
}

#[test]
fn back_to_a_long_library_leads_to_the_same_tile() -> TestResult {
    let (mut rt, _commands, updates) = grid()?;
    let names: Vec<_> = (0..400).map(|i| format!("Film {i}")).collect();
    let names: Vec<_> = names.iter().map(String::as_str).collect();
    list(&mut rt, &updates, &names, 400)?;
    run(&mut rt);
    // Every row on the way is drawn once.
    for step in 1..=12 {
        let down = step as f32 * 151.0;
        rt.update(|_, tx| tx.scroll_to_instant(crate::state::spot::PAGE, 0.0, down));
        run(&mut rt);
    }
    let left = at(&rt, "tile-0-42")?;
    let film = Metadata::named(Kind::Movie, "heat", "Heat");
    rt.update(|state, _| state.open_metadata(&film));
    run(&mut rt);
    rt.update(|state, _| state.close_page());
    run(&mut rt);
    assert_eq!(at(&rt, "tile-0-42")?, left);
    Ok(())
}

#[test]
fn posters_are_asked_for_before_they_are_scrolled_to() -> TestResult {
    let (mut rt, commands, updates) = grid()?;
    let names: Vec<_> = (0..400).map(|i| i.to_string()).collect();
    let mut items = films(&names.iter().map(String::as_str).collect::<Vec<_>>());
    for item in &mut items {
        item.thumb = Some(format!("/{}", item.rating_key));
    }
    let page = Titles {
        start: 0,
        sent: items.len(),
        total: items.len(),
        items,
    };
    let request = rt.state.library.grid_request();
    deliver(&mut rt, &updates, Update::Grid(request, Ok(page)))?;
    let furthest = |rt: &mut rune::Runtime<DesktopState>, down: f32| {
        run(rt);
        rt.update(|_, tx| tx.scroll_to_instant(crate::state::spot::PAGE, 0.0, down));
        run(rt);
        rt.update(|state, _| {
            state.poll_live();
        });
        let asked = commands.try_iter().filter_map(|command| match command {
            Command::Art(_, wanted) => Some(wanted),
            _ => None,
        });
        asked
            .flatten()
            .filter_map(|art| art.key.parse::<usize>().ok())
            .max()
    };
    let (row, across) = (rt.state.grid_pitch.get(), rt.state.grid_columns.get());
    let window = rt.state.window_height.get();
    for down in [0.0, 2000.0] {
        let last = furthest(&mut rt, down).ok_or("nothing asked for")?;
        let seen = ((down + window) / row).ceil() as usize * across;
        assert!(last >= seen + 2 * across, "{down}: {last} of {seen}");
        assert!(last < 200, "{last}");
    }
    Ok(())
}

#[test]
fn a_new_order_waits_a_moment_for_its_pictures() -> TestResult {
    use std::time::{Duration, Instant};
    let (mut rt, _commands, updates) = grid()?;
    let sort = rt.state.library.meta.types[0].sorts[1].clone();
    rt.update(|state, _| state.choose_sort(&sort));
    let mut film = films(&["Tenet"]);
    film[0].thumb = Some("/tenet".into());
    let page = Titles {
        start: 0,
        items: film,
        sent: 1,
        total: 1,
    };
    let request = rt.state.library.grid_request();
    deliver(&mut rt, &updates, Update::Grid(request, Ok(page)))?;
    assert_eq!(listed(&rt), ["Heat", "Ronin"]);
    assert!(!rt.state.settle_grid(Instant::now()));
    assert!(
        rt.state
            .settle_grid(Instant::now() + Duration::from_secs(1))
    );
    assert_eq!(listed(&rt), ["Tenet"]);
    Ok(())
}

#[test]
fn a_library_that_was_open_is_there_at_once() -> TestResult {
    let (mut rt, commands, updates) = grid()?;
    rt.update(|state, _| state.open_home());
    commands.try_iter().for_each(drop);
    rt.update(|state, _| state.open_library(Some(0)));
    rt.state.library_pivot = LibraryPivot::Library;
    assert_eq!(listed(&rt), ["Heat", "Ronin"]);
    // And is read again behind that, in place of as many titles.
    assert!(
        commands
            .try_iter()
            .any(|command| matches!(command, Command::Grid(_, _, _, 2)))
    );
    // Nothing of it is left for another profile.
    deliver(&mut rt, &updates, Update::Switched)?;
    assert!(rt.state.libraries_before.is_empty());
    Ok(())
}

/// The page of a film of which only its name is known.
fn early_film() -> Found<Live> {
    let (mut rt, commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    let film = Metadata::named(Kind::Movie, "heat", "Heat");
    rt.update(|state, _| state.open_metadata(&film));
    rt.frame(1.);
    Ok((rt, commands, updates))
}

fn whole_film() -> Found<Update> {
    let film: Metadata = serde_json::from_value(json!({
        "ratingKey": "heat", "type": "movie", "title": "Heat", "duration": 100_000, "rating": 8.3,
        "Director": [{"tag": "Ana Reyes"}], "Genre": [{"tag": "Crime"}],
        "Media": [{"Part": [{"key": "/heat.mp4"}]}]
    }))?;
    let page = ItemPage {
        target: film.clone().playable("haus").map(Box::new),
        item: film,
        children: vec![],
    };
    Ok(Update::Item(
        std::sync::Weak::new(),
        "heat".into(),
        Ok(Box::new(page)),
    ))
}

fn arrive(
    rt: &mut rune::Runtime<DesktopState>,
    updates: &std::sync::mpsc::Sender<Update>,
) -> TestResult {
    let Update::Item(_, key, page) = whole_film()? else {
        return Err("no film".into());
    };
    let request = Arc::downgrade(&rt.state.catalog_request);
    deliver(rt, updates, Update::Item(request, key, page))?;
    rt.frame(1.);
    Ok(())
}

#[test]
fn play_waits_after_the_press_and_the_page_does_not_move() -> TestResult {
    let (mut rt, commands, updates) = early_film()?;
    let before = at(&rt, "details-play")?;
    commands.try_iter().for_each(drop);
    rt.click("details-play");
    rt.frame(1.);
    assert!(rt.state.plays_later(&PlaysLater::Title("heat".to_owned())));
    assert_eq!(at(&rt, "details-play")?, before);
    let played = |commands: &std::sync::mpsc::Receiver<Command>| {
        commands
            .try_iter()
            .any(|command| matches!(command, Command::Play(item) if item.key() == "heat"))
    };
    assert!(!played(&commands));
    arrive(&mut rt, &updates)?;
    assert!(played(&commands));
    assert_eq!(at(&rt, "details-play")?, before);
    Ok(())
}

#[test]
fn a_page_that_was_left_plays_nothing() -> TestResult {
    let (mut rt, commands, updates) = early_film()?;
    rt.click("details-play");
    rt.update(|state, _| state.close_page());
    commands.try_iter().for_each(drop);
    arrive(&mut rt, &updates)?;
    assert!(
        !commands
            .try_iter()
            .any(|command| matches!(command, Command::Play(_)))
    );
    Ok(())
}

#[test]
fn the_menu_of_an_episode_leads_to_its_show_and_its_season() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    let episode: Metadata = serde_json::from_value(json!({
        "ratingKey": "e1", "type": "episode", "title": "Orbit 1", "grandparentTitle": "Orbital",
        "grandparentRatingKey": "orbital", "parentTitle": "Season 1", "parentRatingKey": "s1"
    }))?;
    rt.state.load_item(&episode);
    for (row, key) in [("menu-show", "orbital"), ("menu-season", "s1")] {
        rt.update(|state, _| state.show_page(Page::Item("e1".into())));
        rt.frame(1.);
        rt.update(|state, _| state.open_item_menu("details-more".into(), episode.clone()));
        rt.frame(1.);
        rt.click(row);
        assert!(rt.state.is_open_title(key), "{row}");
    }
    // On the page of the season there is no way to where the viewer is.
    rt.update(|state, _| state.open_item_menu("details-more".into(), episode.clone()));
    rt.frame(1.);
    assert!(rt.find("menu-show").is_some() && rt.find("menu-season").is_none());
    Ok(())
}

#[test]
fn get_info_folds_its_tracks_to_a_line_each() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    let subtitle = |id: u64, language: &str| json!({"id": id, "streamType": 3, "codec": "srt", "language": language, "displayTitle": language});
    let film: Metadata = serde_json::from_value(json!({
        "ratingKey": "heat", "type": "movie", "title": "Heat",
        "Media": [{"Part": [{"key": "/heat.mp4", "Stream": [
            {"id": 1, "streamType": 1, "codec": "h264"},
            {"id": 2, "streamType": 2, "codec": "aac", "language": "English"},
            subtitle(3, "English"), subtitle(4, "French"), subtitle(5, "French")
        ]}]}]
    }))?;
    let view = ItemView {
        page: ItemPage {
            item: film,
            children: vec![],
            target: None,
        },
        load: Load::Ready,
        is_early: false,
    };
    rt.state.item_views.insert("heat".into(), view);
    rt.update(|state, _| state.show_info("heat".into()));
    rt.frame(1.);
    let reads = |rt: &rune::Runtime<DesktopState>, words: &str| {
        rt.accessibility_json().to_string().contains(words)
    };
    // One track of a kind needs no line.
    assert!(reads(&rt, "Subtitles, 2 languages") && reads(&rt, "Audio stream"));
    assert!(!reads(&rt, "Subtitle stream"));
    rt.click("info-subtitle-0");
    rt.frame(1.);
    assert!(reads(&rt, "Subtitle stream, French"));
    rt.click("info-subtitle-0");
    rt.frame(1.);
    assert!(!reads(&rt, "Subtitle stream"));
    Ok(())
}

#[test]
fn signing_out_asks_first() -> TestResult {
    let (mut rt, commands, _updates) = home()?;
    commands.try_iter().for_each(drop);
    let signs_out = |commands: &std::sync::mpsc::Receiver<Command>| {
        commands
            .try_iter()
            .any(|command| matches!(command, Command::SignOut))
    };
    for (answer, goes) in [("dialog-cancel", false), ("confirm-sign-out", true)] {
        rt.click("user-menu");
        rt.frame(1.);
        rt.click("menu-log-out");
        rt.frame(1.);
        assert!(!signs_out(&commands));
        rt.click(answer);
        assert_eq!(signs_out(&commands), goes);
        assert!(matches!(rt.state.panel, Panel::Closed));
    }
    Ok(())
}

#[test]
fn the_account_menu_is_as_high_with_every_list() -> TestResult {
    let (mut rt, _commands, _updates) = home()?;
    rt.click("user-menu");
    rt.frame(1.);
    let root = at(&rt, "menu")?;
    for pane in [AccountPane::Servers, AccountPane::Profiles] {
        rt.update(|state, _| state.open_account(pane));
        rt.frame(1.);
        let list = at(&rt, "menu")?;
        assert!((list.1 - root.1).abs() < 0.6, "{root:?} {list:?}");
    }
    Ok(())
}
