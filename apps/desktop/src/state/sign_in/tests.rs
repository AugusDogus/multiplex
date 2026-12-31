use super::*;
use crate::{
    live::{Controller, Update},
    net::Client,
    reach::{Choice, Next, Unreached, Why},
    state::tests::{Live, TestResult, deliver, online},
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
    assert!(matches!(commands.try_recv()?, Command::SignOut));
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
