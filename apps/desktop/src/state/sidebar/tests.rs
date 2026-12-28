use super::*;
use crate::{
    live::{Controller, Update},
    state::{
        LibraryTab, Screen, WatchTogetherState,
        tests::{Live, Requests, TestResult, deliver, installed, library, listed, pin, signed_in},
    },
};

fn machines(requests: &Requests) -> Vec<&str> {
    requests.iter().map(|(_, m)| m.as_str()).collect()
}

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
