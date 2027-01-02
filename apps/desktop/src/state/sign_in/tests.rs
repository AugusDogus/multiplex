use super::*;
use crate::{
    live::{Controller, Update},
    net::Client,
    reach::{Choice, Next, Unreached, Why},
    state::{
        SettingsPage, SidebarPage,
        tests::{Live, TestResult, deliver, installed, online},
    },
};
use rune::Key;
use std::sync::{
    Arc,
    atomic::{AtomicBool, Ordering},
};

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
    assert!(reads(&rt, "Sign in with Plex") && !reads(&rt, "plex.tv/link"));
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
    assert!(reads(&rt, "Waiting for Plex sign-in"));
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
    assert!(rt.find("nav-home").is_some() && rt.find("reach-again").is_none());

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
    // Every line stands in the middle, as on the sign-in card.
    for key in ["reach-why", "reach-status", "reach-again"] {
        let (x, _) = rt.find(key).ok_or(key)?;
        assert!(
            (x - crate::DEFAULT_WINDOW_SIZE.0 / 2.).abs() < 1.,
            "{key} at {x}"
        );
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
    rt.frame(0.);
    assert!(commands.try_recv().is_err());
    rt.click("confirm-sign-out");
    assert!(matches!(commands.try_recv()?, Command::SignOut));
    Ok(())
}

/// The card for a profile without a server, with this many Plex Home profiles. `Guest` is signed in.
fn stranded(why: Why, titles: &[&str]) -> Result<(Live, Vec<Profile>), Box<dyn std::error::Error>> {
    let (mut rt, commands, updates) = arriving()?;
    let profiles: Vec<_> = titles
        .iter()
        .map(|title| Profile {
            uuid: title.to_lowercase(),
            title: (*title).into(),
            protected: *title == "Maya",
            thumb: None,
        })
        .collect();
    let state = Reaching {
        failure: Some(Unreached::plex(why)),
        next: Next::Waiting(3),
        profile: Some("guest".into()),
        ..Reaching::first(None, Some("Guest".into()))
    };
    let card = Update::SignIn(SignIn::Reaching(Box::new(state)));
    deliver(&mut rt, &updates, card)?;
    Ok(((rt, commands, updates), profiles))
}

#[test]
fn the_card_offers_another_profile_only_if_plex_tv_lists_one() -> TestResult {
    for (why, titles, is_offered) in [
        (Why::NoServers, &["Guest", "Maya"][..], true),
        (Why::Server, &["Guest", "Maya"], true),
        (Why::ServerError, &["Guest", "Maya"], true),
        (Why::Refused, &["Guest", "Maya"], true),
        (Why::NoServers, &["Guest"], false),
        (Why::Plex, &["Guest", "Maya"], false),
        (Why::PlexError, &["Guest", "Maya"], false),
    ] {
        let ((mut rt, _commands, updates), profiles) = stranded(why, titles)?;
        assert!(rt.find("reach-profiles").is_none(), "{why:?}");
        // The profiles come after the card, and take the focus from nothing.
        rt.update(|_, tx| tx.focus_and_reveal("reach-sign-out", true));
        rt.frame(0.);
        let focused = |rt: &rune::Runtime<DesktopState>| {
            let focused = rt.elements().into_iter().find(|e| e.focused);
            focused.and_then(|e| e.key)
        };
        let before = focused(&rt).ok_or("nothing has the focus")?;
        assert!(before.ends_with("reach-sign-out"), "{before}");
        deliver(&mut rt, &updates, Update::Profiles(profiles))?;
        assert_eq!(focused(&rt), Some(before));
        let offered = rt.find("reach-profiles");
        assert_eq!(offered.is_some(), is_offered, "{why:?} {titles:?}");
        // An account without a server has none to choose.
        let servers = rt.find("reach-servers");
        assert_eq!(servers.is_none(), why == Why::NoServers, "{why:?}");
        if let Some((_, y)) = offered {
            let below = |key: &str| rt.find(key).is_some_and(|(_, other)| other > y);
            assert!(below("reach-sign-out") && !below("reach-again") && !below("reach-servers"));
        }
    }
    Ok(())
}

#[test]
fn a_profile_is_chosen_from_the_card_with_the_tries_held() -> TestResult {
    let ((mut rt, commands, updates), profiles) = stranded(Why::NoServers, &["Guest", "Maya"])?;
    deliver(&mut rt, &updates, Update::Profiles(profiles))?;
    let holds = |state: &mut DesktopState| {
        state.poll_live();
        commands.try_iter().find_map(|command| match command {
            Command::HoldReaching(on) => Some(on),
            _ => None,
        })
    };
    // Close and the profile that is signed in both lead back to the card.
    for leaves in ["dialog-close", "settings-profile-guest"] {
        rt.click("reach-profiles");
        assert_eq!(holds(&mut rt.state), Some(true));
        rt.frame(0.);
        rt.click(leaves);
        assert!(matches!(rt.state.panel, Panel::Closed), "{leaves}");
        assert_eq!(holds(&mut rt.state), Some(false));
        rt.frame(0.);
    }
    rt.click("reach-profiles");
    rt.frame(0.);
    assert_eq!(rt.state.current_profile(), Some("guest"));
    assert_eq!(holds(&mut rt.state), Some(true));
    rt.click("settings-profile-maya");
    // Its PIN holds them too, also while the card changes behind it.
    assert_eq!(holds(&mut rt.state), None);
    deliver(
        &mut rt,
        &updates,
        waiting_for(Some(Why::Server), Next::Trying),
    )?;
    assert!(rt.find("profile-pin").is_some());
    if let Panel::ProfilePin { pin, .. } = &mut rt.state.panel {
        *pin = TextEdit::new("1234");
    }
    rt.state.pin_changed();
    assert!(
        commands.try_iter().any(
            |c| matches!(c, Command::Profile(p, Some(pin)) if p.uuid == "maya" && pin == "1234")
        )
    );
    assert_eq!(holds(&mut rt.state), Some(false));
    // A PIN that is wrong leaves the card where it is, and says so.
    let refused = crate::net::Error::PinRefused("Maya".into());
    let words = refused.to_string();
    deliver(&mut rt, &updates, Update::Failed(refused))?;
    assert!(rt.find("reach-again").is_some() && reads(&rt, &words));
    Ok(())
}

#[test]
fn a_profile_that_is_left_takes_its_library_along_but_not_the_searches() -> TestResult {
    let (mut rt, _commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    rt.state
        .change_prefs(|prefs| prefs.searches.remember("anna", "orbit"));
    deliver(&mut rt, &updates, Update::Switched)?;
    assert!(rt.state.shelves.is_empty() && rt.state.account.is_none());
    assert!(rt.state.is_arriving() && rt.find("nav-home").is_some());
    assert_eq!(rt.state.prefs.searches.of("anna"), ["orbit"]);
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
            .any(|cmd| matches!(cmd, Command::Profile(p, None) if p.uuid == "Kim"))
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
        |cmd| matches!(cmd, Command::Profile(p, Some(pin)) if p.uuid == "maya" && pin == "7391")
    ));
    assert!(matches!(rt.state.panel, Panel::Closed));
    Ok(())
}

/// Signed in, with the app's frame on screen while `Haus` has not answered.
fn arriving() -> Result<Live, Box<dyn std::error::Error>> {
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    let (control, commands, updates) = Controller::test_channels();
    rt.state = DesktopState::interactive_with_token(Client::new(None)?, Some("token".into()));
    rt.state.mode = Mode::Online(control);
    deliver(&mut rt, &updates, waiting_for(None, Next::Trying))?;
    Ok((rt, commands, updates))
}

#[test]
fn the_frame_shows_at_once_with_home_still_to_come() -> TestResult {
    let (mut rt, _commands, updates) = arriving()?;
    for key in [
        "nav-home",
        "nav-more",
        "sidebar-downloads",
        "search",
        "user-menu",
    ] {
        assert!(rt.find(key).is_some(), "{key}");
    }
    assert!(rt.find("rails-loading").is_some() && rt.find("live-status").is_none());
    // Only what is on its way is said, and only to those who cannot see it.
    assert!(reads(&rt, "Waiting for Haus to show Home"));
    assert!(!reads(&rt, "Connecting") && !reads(&rt, "Signed in as"));
    assert_eq!(rt.state.window_title, "Home | Multiplex");

    let place = |rt: &rune::Runtime<DesktopState>, key: &str| rt.find(key);
    let before = ["nav-home", "search", "user-menu"].map(|key| place(&rt, key));
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    assert!(rt.find("rails-loading").is_none());
    let after = ["nav-home", "search", "user-menu"].map(|key| place(&rt, key));
    assert_eq!(before, after, "the frame moved");
    Ok(())
}

#[test]
fn what_is_opened_while_the_server_is_looked_for_stays_open() -> TestResult {
    type Opened = fn(&DesktopState) -> bool;
    let places: [(&[&str], Opened); 4] = [
        (&["nav-more"], |s| s.sidebar_page == SidebarPage::All),
        (&["sidebar-downloads"], |s| {
            s.screen == Screen::Library(LibraryTab::Downloads)
        }),
        (&["user-menu", "menu-settings", "settings-playback"], |s| {
            s.screen == Screen::Settings && s.settings_page == SettingsPage::Playback
        }),
        (&["user-menu"], |s| {
            matches!(s.panel, Panel::Menu(Menu::User(_)))
        }),
    ];
    for (presses, is_open) in places {
        let (mut rt, _commands, updates) = arriving()?;
        for key in presses {
            rt.click(key);
            rt.frame(0.);
        }
        assert!(is_open(&rt.state), "{presses:?}");
        deliver(&mut rt, &updates, installed(0, 1, None))?;
        assert!(is_open(&rt.state), "{presses:?} was closed");
    }
    Ok(())
}

#[test]
fn a_search_typed_too_early_runs_once_the_server_is_there() -> TestResult {
    let (mut rt, commands, updates) = arriving()?;
    rt.click("search");
    rt.update(|state, _| state.search_for("orbit"));
    commands.try_iter().for_each(drop);
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    let palette = rt.state.search_palette().ok_or("the search closed")?;
    assert_eq!(palette.query(), "orbit");
    assert!(
        commands
            .try_iter()
            .any(|c| matches!(c, Command::Search(_, words) if words == "orbit"))
    );
    Ok(())
}

#[test]
fn the_card_covers_only_pages_that_need_the_server() -> TestResult {
    let (mut rt, _commands, updates) = arriving()?;
    rt.click("user-menu");
    rt.frame(0.);
    let card = || waiting_for(Some(Why::Server), Next::Waiting(3));
    deliver(&mut rt, &updates, card())?;
    assert!(rt.find("reach-again").is_some() && matches!(rt.state.panel, Panel::Closed));

    let (mut rt, _commands, updates) = arriving()?;
    rt.click("user-menu");
    rt.frame(0.);
    rt.click("menu-settings");
    deliver(&mut rt, &updates, card())?;
    assert!(rt.find("reach-again").is_none() && rt.find("settings-back").is_some());
    rt.click("settings-back");
    rt.frame(0.);
    assert!(rt.find("reach-again").is_some());
    Ok(())
}

#[test]
fn the_account_menu_is_short_and_its_lists_lead_back() -> TestResult {
    let (mut rt, commands, updates) = online()?;
    deliver(&mut rt, &updates, installed(0, 1, None))?;
    let open = |rt: &mut rune::Runtime<DesktopState>, key: &str| {
        rt.click(key);
        rt.frame(0.);
    };
    open(&mut rt, "user-menu");
    // One profile is nothing to switch between.
    assert!(rt.find("menu-profiles").is_none() && rt.find("menu-servers").is_some());
    for gone in ["menu-plan", "menu-account", "menu-billing"] {
        assert!(rt.find(gone).is_none(), "{gone}");
    }
    let profile = |title: &str| Profile {
        uuid: title.into(),
        title: title.into(),
        protected: false,
        thumb: None,
    };
    rt.update(|state, _| state.show_profiles(vec![profile("Kim"), profile("Maya")]));
    rt.frame(0.);
    // Nothing moves in a menu that is open. They are in it the next time.
    assert!(rt.find("menu-profiles").is_none());
    rt.update(|state, _| state.dismiss_panel());
    rt.frame(1.);
    open(&mut rt, "user-menu");
    assert!(reads(&rt, "2 profiles"));
    open(&mut rt, "menu-profiles");
    assert!(rt.find("profile-Maya").is_some() && rt.find("menu-settings").is_none());
    open(&mut rt, "account-back");
    open(&mut rt, "menu-servers");
    assert!(rt.find("account-server-2").is_some());
    // Escape leads out of the list first, and then out of the menu.
    rt.state.handle_key(&Key::Escape);
    rt.update(|_, _| {});
    rt.frame(0.);
    assert!(rt.find("menu-settings").is_some());
    open(&mut rt, "menu-servers");
    commands.try_iter().for_each(drop);
    open(&mut rt, "account-server-1");
    assert!(commands.try_iter().any(|c| matches!(c, Command::Switch(1))));
    assert!(matches!(rt.state.panel, Panel::Closed));
    Ok(())
}

#[test]
fn the_sign_in_card_keeps_its_words_and_its_size() -> TestResult {
    let (mut rt, _commands, updates) = signed_out()?;
    rt.frame(1.);
    let card = |rt: &rune::Runtime<DesktopState>, button| (rt.find("sign-in"), rt.find(button));
    let before = card(&rt, "sign-in-start");
    assert!(before.0.is_some() && before.1.is_some());
    rt.click("sign-in-start");
    rt.frame(1.);
    assert_eq!(card(&rt, "sign-in-start"), before);
    deliver(&mut rt, &updates, Update::SignInPage(PAGE.into()))?;
    rt.frame(0.);
    rt.frame(1.);
    assert!(rt.state.is_in_browser() && reads(&rt, "Welcome to Multiplex"));
    assert_eq!(card(&rt, "sign-in-open"), before);
    Ok(())
}
