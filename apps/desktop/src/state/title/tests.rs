use super::*;
use crate::{
    metadata::{Kind, Metadata},
    state::tests::{TestResult, online},
};

/// Something the viewer opens, and what the window is called then.
type Step = (fn(&mut DesktopState), &'static str);

#[test]
fn the_window_is_named_after_the_page_on_screen() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    assert_eq!(rt.state.window_title, "Home | Multiplex");
    let steps: [Step; 6] = [
        (|s| s.open_library(Some(0)), "Movies & Cinema | Multiplex"),
        (|s| s.open_downloads(), "Downloads | Multiplex"),
        (|s| s.open_rooms(), "Watch Together | Multiplex"),
        (
            |s| s.open_settings(SettingsPage::Playback),
            "Playback settings | Multiplex",
        ),
        (|s| s.begin_search(), "Search | Multiplex"),
        (|s| s.open_home(), "Home | Multiplex"),
    ];
    for (open, name) in steps {
        rt.update(|state, _| open(state));
        rt.frame(0.);
        assert_eq!(rt.state.window_title, name);
    }
    Ok(())
}

#[test]
fn an_episode_is_named_with_its_series() {
    let mut episode = Metadata::named(Kind::Episode, "9", "Pilot");
    assert_eq!(episode.full_title(), "Pilot");
    episode.grandparent_title = Some("Open Films".into());
    assert_eq!(episode.full_title(), "Open Films: Pilot");
}
