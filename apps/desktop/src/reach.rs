//! Signed in, but the server has not answered yet: why, when it is tried again, and the words for
//! both. Every Multiplex app uses the same ones.
use std::time::Duration;

use crate::net::Error;

/// How long the first try may take before the viewer is told.
pub(crate) const PATIENCE: Duration = Duration::from_secs(6);

/// The wait after `tries` failed: 3 s, then twice as long each time, up to 30 s as in the web app.
pub(crate) fn delay(tries: u32) -> Duration {
    Duration::from_secs((3 << tries.min(10)).min(30))
}

/// How long a server may take to say who it is: longer each time, for one that is only slow.
pub(crate) fn identity_limit(tries: u32) -> Duration {
    Duration::from_secs((3 << tries.min(10)).min(20))
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Why {
    /// plex.tv does not answer, or only with an error. It says where the servers are.
    Plex,
    PlexError,
    /// The server does not answer, or only with an error.
    Server,
    ServerError,
    /// The server refuses the access token that plex.tv gives for it.
    Refused,
    NoServers,
}

/// One of the account's servers, and whether it answered just now.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Choice {
    pub machine_id: String,
    pub name: String,
    pub reachable: bool,
}

/// Why the account could not be opened, though its sign-in is still good.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Unreached {
    pub why: Why,
    /// The server that was wanted, by machine identifier and name.
    pub server: Option<(String, String)>,
    /// Every server of the account, as far as plex.tv said.
    pub servers: Vec<Choice>,
}

impl Unreached {
    pub(crate) fn plex(why: Why) -> Self {
        Self {
            why,
            server: None,
            servers: vec![],
        }
    }

    /// What a failed request to plex.tv means. A refused sign-in stays what it is.
    pub(crate) fn from_plex(error: Error) -> Error {
        match error {
            Error::Status(_, 401) | Error::Unreached(_) => error,
            Error::Transport(_) => Self::plex(Why::Plex).into(),
            _ => Self::plex(Why::PlexError).into(),
        }
    }

    /// Another of the viewer's servers that answers, to offer in place of the one that does not.
    pub fn other(&self) -> Option<&Choice> {
        let wanted = self.server.as_ref().map(|(id, _)| id.as_str());
        self.servers
            .iter()
            .find(|s| s.reachable && Some(s.machine_id.as_str()) != wanted)
    }
}

impl From<Unreached> for Error {
    fn from(unreached: Unreached) -> Self {
        Self::Unreached(Box::new(unreached))
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Next {
    Trying,
    /// Seconds until the next try.
    Waiting(u64),
}

/// The server picked from the list, while it opens or once it did not.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Picked {
    Opening(String),
    Failed(String),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Reaching {
    /// The server and the viewer this computer remembers.
    pub server: Option<String>,
    pub user: Option<String>,
    /// The Plex Home profile that is signed in, once plex.tv has said so.
    pub profile: Option<String>,
    /// Why the last try failed; none has yet without it.
    pub failure: Option<Unreached>,
    /// Whether the first try has taken long enough to say so.
    pub slow: bool,
    pub next: Next,
    pub picked: Option<Picked>,
}

impl Reaching {
    pub(crate) fn first(server: Option<String>, user: Option<String>) -> Self {
        Self {
            server,
            user,
            profile: None,
            failure: None,
            slow: false,
            next: Next::Trying,
            picked: None,
        }
    }

    pub(crate) fn server_name(&self) -> &str {
        let failed = self.failure.as_ref().and_then(|f| f.server.as_ref());
        failed
            .map(|(_, name)| name.as_str())
            .or(self.server.as_deref())
            .unwrap_or("your Plex server")
    }

    /// Whether there is more to say than that it connects.
    pub fn has_card(&self) -> bool {
        self.failure.is_some() || self.slow
    }

    /// Whether it is plex.tv that does not answer, or only with an error.
    pub(crate) fn is_plex_away(&self) -> bool {
        let why = self.failure.as_ref().map(|failure| failure.why);
        matches!(why, Some(Why::Plex | Why::PlexError))
    }

    /// Whether there may be a server to choose: not once plex.tv said that the account has none.
    pub(crate) fn may_have_servers(&self) -> bool {
        let why = self.failure.as_ref().map(|failure| failure.why);
        why != Some(Why::NoServers)
    }

    pub fn title(&self) -> String {
        match &self.failure {
            None => format!("Waiting for {}", self.server_name()),
            Some(failure) if failure.why == Why::NoServers => "No server to connect to".into(),
            Some(_) if self.is_plex_away() => "Cannot reach plex.tv".into(),
            Some(_) => format!("Cannot reach {}", self.server_name()),
        }
    }

    /// Why there is no server, for a card that stands alone.
    pub fn reason(&self) -> String {
        let why = self.why();
        self.user.as_ref().map_or_else(
            || format!("{why} You are still signed in."),
            |user| format!("{why} You are still signed in as {user}."),
        )
    }

    pub fn why(&self) -> &'static str {
        match self.failure.as_ref().map(|failure| failure.why) {
            None => "It is taking a long time to answer.",
            Some(Why::Plex) => {
                "It says where your servers are, and it does not answer. Check this computer's network connection."
            }
            Some(Why::PlexError) => {
                "It says where your servers are, and it answers only with an error. It may work again soon."
            }
            Some(Why::Server) => {
                "It does not answer. It may be off, or on a network this computer cannot get to."
            }
            Some(Why::ServerError) => {
                "It answers, but only with an error. It may still be starting."
            }
            Some(Why::Refused) => {
                "It refuses this sign-in. Its owner may have removed your access, or it cannot check with plex.tv right now."
            }
            Some(Why::NoServers) => {
                "This Plex account has no server yet. Add or share one at plex.tv."
            }
        }
    }

    pub fn status(&self) -> String {
        match self.next {
            Next::Waiting(seconds) => format!("Trying again in {seconds} s"),
            Next::Trying if self.failure.is_none() => "Still trying".into(),
            Next::Trying => "Trying again".into(),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn failed(why: Why) -> Reaching {
        let choice = |id: &str, name: &str, reachable| Choice {
            machine_id: id.into(),
            name: name.into(),
            reachable,
        };
        Reaching {
            failure: Some(Unreached {
                why,
                server: Some(("haus".into(), "Haus".into())),
                servers: vec![
                    choice("haus", "Haus", false),
                    choice("cabin", "Cabin", true),
                ],
            }),
            next: Next::Waiting(3),
            ..Reaching::first(Some("Haus".into()), Some("Augie".into()))
        }
    }

    #[test]
    fn tries_are_further_apart_each_time_up_to_half_a_minute() {
        let waits: Vec<_> = (0..7).map(|tries| delay(tries).as_secs()).collect();
        assert_eq!(waits, [3, 6, 12, 24, 30, 30, 30]);
        assert_eq!(delay(u32::MAX).as_secs(), 30);
        assert_eq!(identity_limit(0).as_secs(), 3);
        assert_eq!(identity_limit(9).as_secs(), 20);
    }

    #[test]
    fn it_says_what_it_waits_for_and_why() {
        let first = Reaching::first(Some("Haus".into()), Some("Augie".into()));
        assert!(!first.has_card());
        let slow = Reaching {
            slow: true,
            ..first
        };
        assert_eq!(slow.title(), "Waiting for Haus");
        assert_eq!(slow.status(), "Still trying");
        let card = failed(Why::Server);
        assert_eq!(card.title(), "Cannot reach Haus");
        assert!(card.reason().starts_with("It does not answer."));
        assert!(card.reason().ends_with("You are still signed in as Augie."));
        assert_eq!(card.status(), "Trying again in 3 s");
        let refused = failed(Why::Refused);
        assert_eq!(refused.title(), "Cannot reach Haus");
        assert!(refused.reason().starts_with("It refuses this sign-in."));
        assert_eq!(failed(Why::NoServers).title(), "No server to connect to");
        // It is plex.tv that is gone, not the server.
        assert_eq!(failed(Why::Plex).title(), "Cannot reach plex.tv");
        assert_eq!(failed(Why::PlexError).title(), "Cannot reach plex.tv");
        assert_eq!(
            Reaching::first(None, None).server_name(),
            "your Plex server"
        );
    }

    #[test]
    fn only_another_server_that_answers_is_offered() {
        let failure = failed(Why::Server).failure;
        let other = failure.as_ref().and_then(Unreached::other);
        assert_eq!(other.map(|s| s.name.as_str()), Some("Cabin"));
        assert_eq!(Unreached::plex(Why::Plex).other(), None);
    }

    #[test]
    fn only_a_refused_sign_in_gives_it_up() {
        let why = |error| match Unreached::from_plex(error) {
            Error::Unreached(unreached) => Some(unreached.why),
            _ => None,
        };
        assert_eq!(why(Error::Status("user".into(), 401)), None);
        assert_eq!(why(Error::Status("user".into(), 403)), Some(Why::PlexError));
        assert_eq!(why(Error::Status("user".into(), 502)), Some(Why::PlexError));
        assert_eq!(why(Error::Transport("user".into())), Some(Why::Plex));
    }
}
