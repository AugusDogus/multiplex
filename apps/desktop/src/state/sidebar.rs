//! The sidebar: servers, their libraries, and the ones the account pins.
use super::{DesktopState, LibraryTab, Mode, Page, Panel, Screen};
use crate::{
    catalog::Catalog,
    live::Command,
    net::{Account, PinnedSource},
    servers::{Libraries, Server, ServerLibrary, SidebarPin},
};
use mpx_protocol::MediaKind;
use std::{collections::HashMap, sync::Arc};

/// Active sidebar view: primary pinned navigation (`Main`) or all libraries & servers (`All`).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub enum SidebarPage {
    #[default]
    Main,
    All,
}

/// Library tab order shared with the mobile and Web clients.
const LIBRARY_ORDER: [MediaKind; 5] = [
    MediaKind::Movie,
    MediaKind::Tv,
    MediaKind::Music,
    MediaKind::LiveTv,
    MediaKind::Photo,
];

pub(super) fn library_rank(kind: MediaKind) -> Option<usize> {
    LIBRARY_ORDER.iter().position(|k| *k == kind)
}

impl DesktopState {
    /// Show a newly connected server. Pins and the other servers' libraries belong to the account,
    /// so they stay in place unless another profile signed in.
    pub(super) fn adopt_servers(
        &mut self,
        servers: Vec<Server>,
        active: Option<usize>,
        account: Account,
        mut catalog: Catalog,
        art: crate::artwork::ArtworkCache,
    ) {
        let mut pending = None;
        let same_account = self.account.as_ref().is_some_and(|a| a.id == account.id);
        if same_account {
            pending = self.pending_pin.take();
            self.keep_account(servers, active, &mut catalog);
        } else {
            self.servers = servers;
            self.active_server = active;
        }
        self.account = Some(account);
        self.install(catalog, art);
        self.pending_pin = pending;
        if !same_account {
            self.profiles.clear();
            self.send_online(Command::Profiles);
        }
        self.load_missing_libraries();
    }

    /// Takes in the open server's catalog, read again, for the page that shows.
    pub(super) fn keep_libraries(
        &mut self,
        servers: Vec<Server>,
        active: Option<usize>,
        account: Account,
        mut catalog: Catalog,
    ) {
        self.keep_account(servers, active, &mut catalog);
        self.account = Some(account);
        self.take_catalog(catalog);
    }

    /// Keeps what is known of the account's pins and its other servers.
    fn keep_account(
        &mut self,
        mut servers: Vec<Server>,
        active: Option<usize>,
        catalog: &mut Catalog,
    ) {
        if self.pins_edited || catalog.pinned_sources.is_none() {
            catalog.pinned_sources = Some(std::mem::take(&mut self.pinned_sources));
        }
        let mut known = self.known_libraries();
        for server in &mut servers {
            if let Some(libraries) = known.remove(&server.machine_id) {
                server.libraries = Libraries::Loaded(libraries);
            }
        }
        self.servers = servers;
        self.active_server = active;
    }

    /// Asks the servers whose libraries are not listed yet for them.
    pub(super) fn load_missing_libraries(&mut self) {
        self.servers_request = Arc::new(());
        let missing: Vec<_> = self
            .servers
            .iter()
            .enumerate()
            .filter(|(i, s)| {
                Some(*i) != self.active_server && !matches!(s.libraries, Libraries::Loaded(_))
            })
            .map(|(_, s)| s.machine_id.clone())
            .collect();
        for machine in missing {
            self.list_libraries(machine);
        }
    }

    pub(super) fn list_libraries(&mut self, machine: String) {
        self.send_online(Command::ServerLibraries(
            Arc::downgrade(&self.servers_request),
            machine,
        ));
    }

    /// Library lists already loaded, by machine identifier. The connected server's come from its
    /// catalog, so it needs no request of its own once another server takes over.
    fn known_libraries(&mut self) -> HashMap<String, Vec<ServerLibrary>> {
        let mut known: HashMap<_, _> = std::mem::take(&mut self.servers)
            .into_iter()
            .filter_map(|server| match server.libraries {
                Libraries::Loaded(libraries) => Some((server.machine_id, libraries)),
                Libraries::Loading | Libraries::Failed(_) => None,
            })
            .collect();
        if let Some(machine) = self.machine_id.clone() {
            let mut libraries: Vec<_> = self
                .shelves
                .iter()
                .filter_map(|shelf| {
                    Some(ServerLibrary {
                        source: self.sections.get(&shelf.shelf_id)?.clone(),
                        kind: shelf.kind,
                    })
                })
                .collect();
            libraries.sort_by_key(|l| library_rank(l.kind));
            known.insert(machine, libraries);
        }
        known
    }

    pub(crate) fn retry_server(&mut self, index: usize) {
        if let Some(server) = self.servers.get_mut(index)
            && matches!(server.libraries, Libraries::Failed(_))
        {
            server.libraries = Libraries::Loading;
            let machine = server.machine_id.clone();
            self.list_libraries(machine);
        }
    }

    pub(crate) fn section(&self, index: usize) -> Option<&Arc<PinnedSource>> {
        self.sections.get(&self.shelves.get(index)?.shelf_id)
    }

    /// Resolve only the active server's library pins, in Plex order.
    pub fn pinned_shelves(&self) -> Vec<usize> {
        let mut tabs = vec![];
        for pin in &self.pinned_sources {
            if self
                .sections
                .get(&pin.directory_id)
                .is_some_and(|source| source.same_source(pin))
                && let Some(index) = self
                    .shelves
                    .iter()
                    .position(|s| s.shelf_id == pin.directory_id)
                && !tabs.contains(&index)
            {
                tabs.push(index);
            }
        }
        tabs
    }

    /// The account's pins on every known server, in Plex order. A pin whose server has not
    /// listed its libraries keeps its saved title; one its server no longer has is dropped.
    pub(crate) fn sidebar_pins(&self) -> Vec<SidebarPin> {
        let mut pins: Vec<SidebarPin> = vec![];
        let shelves = self.pinned_shelves();
        for (i, pin) in self.pinned_sources.iter().enumerate() {
            if self.pinned_sources[..i].iter().any(|p| p.same_source(pin)) {
                continue;
            }
            if let Some(&shelf) = shelves
                .iter()
                .find(|&&shelf| self.section(shelf).is_some_and(|s| s.same_source(pin)))
            {
                pins.push(SidebarPin::Shelf(shelf));
                continue;
            }
            let Some((_, server)) = self.servers.iter().enumerate().find(|(i, s)| {
                Some(*i) != self.active_server && s.machine_id == pin.machine_identifier
            }) else {
                continue;
            };
            let library = match &server.libraries {
                Libraries::Loaded(libraries) => libraries
                    .iter()
                    .find(|l| l.source.same_source(pin))
                    .cloned(),
                Libraries::Loading | Libraries::Failed(_) => {
                    pin.media_kind().map(|kind| ServerLibrary {
                        source: Arc::new(pin.clone()),
                        kind,
                    })
                }
            };
            pins.extend(library.map(SidebarPin::Elsewhere));
        }
        pins
    }

    pub(crate) fn is_pinned(&self, source: &PinnedSource) -> bool {
        self.pinned_sources.iter().any(|p| source.same_source(p))
    }

    /// Whether a pin change for this library is still being saved to Plex.
    pub(crate) fn pin_pending(&self, source: &PinnedSource) -> bool {
        self.pending_pin
            .as_ref()
            .is_some_and(|pending| pending.same_source(source))
    }

    /// Pin or unpin a library on any server in the account's synced Plex sidebar.
    pub(crate) fn toggle_pin(&mut self, source: &Arc<PinnedSource>) {
        if self.pending_pin.is_some() {
            return;
        }
        self.panel = Panel::Closed;
        let (Some(account), Mode::Online(controller)) =
            (self.account.as_ref().map(|a| a.id), &self.mode)
        else {
            return;
        };
        let pinned = !self.is_pinned(source);
        if controller
            .commands
            .send(Command::SetPinned(source.clone(), pinned, account))
            .is_ok()
        {
            self.pending_pin = Some(source.clone());
        } else {
            self.status = "Plex disconnected. Restart to sign in again.".into();
        }
    }

    /// Open a library on another server. Its server connects first, so the current page stays
    /// until the library is ready.
    pub(crate) fn open_elsewhere(&mut self, source: &Arc<PinnedSource>) {
        if self.is_opening(source) {
            return;
        }
        self.panel = Panel::Closed;
        self.send(Command::OpenLibrary(source.clone()));
        if !self.is_offline() {
            self.opening = Some(source.clone());
        }
    }

    pub(crate) fn is_opening(&self, source: &PinnedSource) -> bool {
        self.opening
            .as_ref()
            .is_some_and(|opening| opening.same_source(source))
    }

    pub fn set_sidebar_page(&mut self, page: SidebarPage) {
        self.sidebar_page = page;
    }

    /// Pinned sections first, then the remaining sections in mobile/Web order.
    #[must_use]
    pub fn library_shelves(&self) -> Vec<usize> {
        let mut tabs = self.pinned_shelves();
        let mut remaining: Vec<_> = (0..self.shelves.len())
            .filter(|&i| {
                let shelf = &self.shelves[i];
                shelf.shelf_id != "recent"
                    && !tabs.contains(&i)
                    && (!shelf.items.is_empty()
                        || self.section(i).is_some()
                        || (self.live_unread && shelf.kind == MediaKind::LiveTv))
            })
            .collect();
        remaining.sort_by_key(|&i| library_rank(self.shelves[i].kind));
        tabs.extend(remaining);
        tabs
    }

    /// Live TV, when this server has it and it is not among the pinned libraries.
    pub(crate) fn live_tv_entry(&self) -> Option<usize> {
        let pinned = self.pinned_shelves();
        let mut tabs = self.library_shelves().into_iter();
        tabs.find(|i| self.shelves[*i].kind == MediaKind::LiveTv && !pinned.contains(i))
    }

    /// The library the viewer is in, also on the page of something in it.
    pub(crate) fn current_library(&self) -> Option<usize> {
        (self.screen == Screen::Library(LibraryTab::Catalog)).then_some(self.selection.0)
    }

    /// Whether the viewer is in the Watchlist, also on the page of something in it.
    pub(crate) fn is_in_watchlist(&self) -> bool {
        matches!(self.pages.first(), Some(Page::Watchlist))
    }

    pub fn toggle_sidebar(&mut self) {
        self.sidebar_collapsed = !self.sidebar_collapsed;
    }
}

#[cfg(test)]
mod tests;
