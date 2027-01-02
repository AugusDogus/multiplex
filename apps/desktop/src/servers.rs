//! Every discovered server and the libraries the sidebar's More page lists for it.
use std::sync::Arc;

use mpx_protocol::MediaKind;

use crate::net::{PinnedSource, VerifiedServerCandidate};

/// One library section, with the exact pin Plex Web writes for it.
#[derive(Clone)]
pub struct ServerLibrary {
    pub source: Arc<PinnedSource>,
    pub kind: MediaKind,
}

/// What a server's `/library/sections` answered. The connected server uses its catalog instead.
pub enum Libraries {
    Loading,
    Loaded(Vec<ServerLibrary>),
    Failed(String),
}

pub struct Server {
    pub name: String,
    pub machine_id: String,
    /// `Owned · Local`, as far as it is known.
    pub about: String,
    pub libraries: Libraries,
}

impl Server {
    pub fn new(name: impl Into<String>, machine_id: impl Into<String>) -> Self {
        Self {
            name: name.into(),
            machine_id: machine_id.into(),
            about: String::new(),
            libraries: Libraries::Loading,
        }
    }

    pub(crate) fn of(server: &VerifiedServerCandidate) -> Self {
        let endpoint = &server.endpoint;
        Self {
            about: server.about(),
            ..Self::new(&endpoint.server_name, &endpoint.machine_identifier)
        }
    }
}

/// A pinned library in the main sidebar.
pub(crate) enum SidebarPin {
    /// A shelf on the connected server.
    Shelf(usize),
    /// A library on another server. Opening it connects to that server first.
    Elsewhere(ServerLibrary),
}
