use super::*;
use crate::{
    live::Update,
    state::{
        HomeRow,
        tests::{TestResult, deliver, online, show},
    },
};
use mpx_protocol::{LibraryShelf, MediaKind};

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
fn a_playlist_that_fails_to_reload_keeps_its_rows() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    let playlist = serde_json::from_value(serde_json::json!(
        {"ratingKey":"31","playlistType":"video","title":"Films"}
    ))?;
    rt.state.open_playlist(playlist);
    let request = || {
        commands.try_iter().find_map(|cmd| match cmd {
            Command::List(request, ..) => Some(request),
            _ => None,
        })
    };
    let page = |title: &str| crate::catalog::Page {
        start: 0,
        items: vec![Metadata::named(crate::metadata::Kind::Movie, title, title)],
        sent: 1,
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
