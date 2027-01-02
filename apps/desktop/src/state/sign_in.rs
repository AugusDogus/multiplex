//! Signing in through the browser, waiting for the server, and Plex Home profiles.
use super::{AccountPane, DesktopState, LibraryTab, Menu, Mode, Panel, Screen};
use crate::{live::Command, net::Profile, reach::Reaching};
use rune::{TextEdit, Tx};

/// Rune's name for the window it opens first.
const MAIN_WINDOW: &str = "main";

/// What the sign-in screen shows while no library is installed.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum SignIn {
    /// Signed in, with a saved login or an approved PIN, but the server has not answered yet.
    Reaching(Box<Reaching>),
    /// Signed out. The browser opens only from a press.
    Welcome,
    /// Pressed. The page at this address opens on the next frame, or once Plex has one.
    Opening(Option<String>),
    /// Waiting for someone to sign in on Plex's page.
    InBrowser { address: String, browser: Browser },
    /// The page that was open is no good any more.
    Expired,
}

/// Whether the system took the address of Plex's sign-in page.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Browser {
    Opened,
    Refused,
}

/// Begins what is said to a press that needs a server that is gone.
pub(super) const HAS_TO_WAIT: &str = "That has to wait until";

/// Digits in a Plex Home PIN.
pub(crate) const PIN_LENGTH: usize = 4;

impl DesktopState {
    /// Switches Plex Home profile, asking for the PIN of a protected one first.
    pub(crate) fn switch_profile(&mut self, profile: Profile) {
        if profile.protected {
            self.panel = Panel::ProfilePin {
                profile,
                pin: TextEdit::default(),
            };
        } else {
            self.panel = Panel::Closed;
            self.send(Command::Profile(profile, None));
        }
    }

    pub(crate) fn submit_pin(&mut self) {
        if let Panel::ProfilePin { profile, pin } = &self.panel
            && pin.text.len() == PIN_LENGTH
        {
            let (profile, pin) = (profile.clone(), pin.text.clone());
            self.panel = Panel::Closed;
            self.send(Command::Profile(profile, Some(pin)));
        }
    }

    /// Keeps a PIN field to four digits, whatever is typed or pasted. The last digit submits it.
    pub(crate) fn pin_changed(&mut self) {
        if let Panel::ProfilePin { pin, .. } = &mut self.panel {
            let digits: String = pin.text.chars().filter(char::is_ascii_digit).collect();
            if digits != pin.text || digits.len() > PIN_LENGTH {
                *pin = TextEdit::new(digits.chars().take(PIN_LENGTH).collect::<String>());
            }
        }
        self.submit_pin();
    }

    /// Asks for Plex's sign-in page, which opens as soon as it is there.
    pub(crate) fn begin_sign_in(&mut self) {
        self.status.clear();
        self.restart_worker();
        if matches!(self.mode, Mode::SignedOut(_)) {
            return;
        }
        self.sign_in = Some(SignIn::Opening(None));
        self.send_online(Command::SignIn);
    }

    /// Does what a sign-in asks of the window: opens Plex's page, and later comes back in front.
    pub(crate) fn follow_sign_in(&mut self, tx: &mut Tx) -> bool {
        if std::mem::take(&mut self.comes_back) {
            // The system may refuse, and then only marks the window as wanting attention.
            tx.focus_window(MAIN_WINDOW);
        }
        let Some(SignIn::Opening(Some(address))) = &self.sign_in else {
            return false;
        };
        self.open_sign_in_page(address.clone(), tx);
        true
    }

    /// Opens Plex's page in the browser. Its address lets someone sign this app in, so it is kept
    /// out of the logs.
    pub(crate) fn open_sign_in_page(&mut self, address: String, tx: &mut Tx) {
        let asked = address.clone();
        let taken = tx.open_url_redacted_then(&address, move |state: &mut Self, opened, _| {
            state.browser_answered(&asked, opened.is_ok());
        });
        self.sign_in = Some(SignIn::InBrowser {
            address,
            browser: if taken.is_ok() {
                Browser::Opened
            } else {
                Browser::Refused
            },
        });
    }

    fn browser_answered(&mut self, asked: &str, opened: bool) {
        if let Some(SignIn::InBrowser { address, browser }) = &mut self.sign_in
            && address == asked
        {
            *browser = if opened {
                Browser::Opened
            } else {
                Browser::Refused
            };
        }
    }

    pub(super) fn is_in_browser(&self) -> bool {
        matches!(self.sign_in, Some(SignIn::InBrowser { .. }))
    }

    /// The server that is waited for, on every start until it answers.
    pub fn reaching(&self) -> Option<&Reaching> {
        match &self.sign_in {
            Some(SignIn::Reaching(reaching)) => Some(reaching),
            _ => None,
        }
    }

    /// Whether the app's own frame shows though the server has not answered: until there is something to
    /// say about that, and on the pages that need no server.
    pub(crate) fn is_arriving(&self) -> bool {
        let needs_none = self.pages.is_empty()
            && matches!(
                self.screen,
                Screen::Settings | Screen::Library(LibraryTab::Downloads)
            );
        self.reaching()
            .is_some_and(|reaching| needs_none || !reaching.has_card())
    }

    /// The server that does not answer, whether or not its library is open.
    pub(crate) fn unreached(&self) -> Option<&Reaching> {
        self.reaching().or(self.gone.as_deref())
    }

    /// What there is to say over the page that is open. A server that was there a moment ago is only
    /// looked for at first.
    pub(crate) fn notice(&self) -> Option<&Reaching> {
        let gone = self.gone.as_deref();
        gone.filter(|gone| self.sign_in.is_none() && gone.has_card())
    }

    /// The server that is not there, or is still looked for: what could not be read of it comes once it
    /// answers.
    pub(crate) fn awaited_server(&self) -> Option<&Reaching> {
        self.gone.as_deref().filter(|_| self.sign_in.is_none())
    }

    /// Says why something the viewer asked for did not work. That the server does not answer is said
    /// over the page already.
    pub(super) fn complain(&mut self, error: &crate::net::Error) {
        self.joining = None;
        self.creating_room = false;
        self.opening = None;
        self.tuning = None;
        self.status = match self.notice() {
            Some(gone) if error.is_lost() => {
                format!("{HAS_TO_WAIT} {} answers.", gone.server_name())
            }
            _ => error.to_string(),
        };
    }

    /// Has the state looked at again after this frame.
    pub(crate) fn wake_soon(&self) {
        if let Some(wake) = &self.wake {
            wake();
        }
    }

    pub(crate) fn try_again(&mut self) {
        self.send_online(Command::TryAgain { restart: false });
    }

    pub(crate) fn choose_server(&mut self) {
        self.panel = Panel::Servers;
    }

    /// Whether the card offers another Plex Home profile: plex.tv answers, and lists more than one.
    pub(crate) fn offers_profiles(&self) -> bool {
        self.profiles.len() > 1 && self.reaching().is_some_and(|r| !r.is_plex_away())
    }

    pub(crate) fn choose_profile(&mut self) {
        self.panel = Panel::Profiles;
    }

    /// The Plex Home profile that is signed in, as far as it is known.
    pub(crate) fn current_profile(&self) -> Option<&str> {
        let account = self.account.as_ref().and_then(|a| a.uuid.as_deref());
        account.or_else(|| self.reaching()?.profile.as_deref())
    }

    pub(crate) fn open_other_server(&mut self, machine_id: String) {
        self.choose_server();
        self.send_online(Command::OpenServer(machine_id));
    }

    /// Holds the tries while the viewer chooses a server or a profile, or uses a download, and hurries them for a
    /// network that is back, or a viewer who is.
    pub(super) fn follow_reaching(&mut self) {
        let busy = self.reaching().is_some()
            && (self.local.is_some()
                || matches!(
                    self.panel,
                    Panel::Servers | Panel::Profiles | Panel::ProfilePin { .. } | Panel::Downloads
                ));
        if std::mem::replace(&mut self.holds_reaching, busy) != busy {
            self.send_online(Command::HoldReaching(busy));
        }
        let (down, focused) = (self.is_network_down(), self.window_focused.get());
        let was = std::mem::replace(&mut self.seen_around, (down, focused));
        if self.unreached().is_none() {
            return;
        }
        if was.0 && !down {
            self.send_online(Command::TryAgain { restart: true });
        } else if !was.1 && focused {
            self.try_again();
        }
    }

    pub(crate) fn has_unsent_places(&self) -> bool {
        !self.unsent_places.is_empty()
    }

    pub(crate) fn sign_out(&mut self) {
        self.panel = Panel::Closed;
        self.send(Command::SignOut);
    }

    pub(crate) fn cancel_sign_in(&mut self) {
        self.status.clear();
        self.send_online(Command::CancelSignIn);
        self.sign_in = Some(SignIn::Welcome);
    }

    /// Plex Home profiles this account can switch to.
    pub fn profiles(&self) -> &[Profile] {
        &self.profiles
    }

    pub fn show_profiles(&mut self, users: Vec<Profile>) {
        self.profiles = users;
    }

    pub fn open_user_menu(&mut self) {
        self.account_lists = (self.profiles.len() > 1, self.servers.len() > 1);
        self.open_account(AccountPane::Root);
    }

    pub fn open_profiles(&mut self) {
        self.open_account(AccountPane::Profiles);
    }

    pub(crate) fn open_account(&mut self, pane: AccountPane) {
        self.panel = Panel::Menu(Menu::User(pane));
    }
}

#[cfg(test)]
mod tests;
