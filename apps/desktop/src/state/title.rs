//! The window's title: what is on screen, by the names the web app gives its tabs.
use rune::Tx;

use super::{DesktopState, Page, Panel, Screen, SettingsPage, SignIn};

const APP: &str = "Multiplex";

impl DesktopState {
    /// Names the window after the page on screen. Only a new name reaches the system.
    pub(crate) fn follow_title(&mut self, tx: &mut Tx) {
        let title = self
            .screen_name()
            .map_or_else(|| APP.into(), |name| format!("{name} | {APP}"));
        if title != self.window_title {
            tx.set_title(title.as_str());
            self.window_title = title;
        }
    }

    /// `None` while signed out, where the app's own name says it all.
    fn screen_name(&self) -> Option<String> {
        match &self.sign_in {
            Some(SignIn::Reaching(reaching)) if !self.is_arriving() => {
                return Some(reaching.title());
            }
            Some(SignIn::InBrowser { .. }) => return Some("Sign in".into()),
            Some(SignIn::Welcome | SignIn::Opening(_) | SignIn::Expired) => return None,
            Some(SignIn::Reaching(_)) | None => {}
        }
        if matches!(self.panel, Panel::Search(_)) {
            return Some("Search".into());
        }
        if self.player_open()
            && let Some((title, _)) = &self.player
        {
            return Some(format!("Playing {title}"));
        }
        if self.in_lobby() && self.screen == Screen::Rooms && self.pages.is_empty() {
            return Some(format!("Watch Together: {}", self.room.room_title));
        }
        if matches!(self.page(), Some(Page::Item(_)))
            && let Some(view) = self.open_item()
        {
            return Some(view.page.item.full_title());
        }
        Some(match (self.page(), self.screen, self.settings_page) {
            (None, Screen::Settings, SettingsPage::Appearance) => "Appearance settings".into(),
            (None, Screen::Settings, SettingsPage::Playback) => "Playback settings".into(),
            (None, Screen::Settings, SettingsPage::Account) => "Account settings".into(),
            _ => crate::view::page_name(self),
        })
    }
}

#[cfg(test)]
mod tests;
