//! Taking in what the worker reports, a connected server's catalog first.
use super::{
    Cinema, DesktopState, Downloads, Failed, FocusTarget, LibraryPivot, LibraryTab, LibraryView,
    Menu, Mode, Page, Panel, PlayerPane, RoomPhase, Screen, SidebarPage, SignIn, Transfer,
    TransportControl, WatchTogetherState, browse::hubs_unread, library_rank,
    media_item_duration_ms, sign_in::HAS_TO_WAIT,
};
use crate::{
    catalog::Catalog,
    live::{Command, Flow, Installed, Update},
    net::{Account, Error},
    playback::PlaybackBackend,
    reach::Reaching,
    servers::{Libraries, Server},
};
use mpx_protocol::MediaKind;
use std::{sync::Arc, time::Instant};

/// Until Plex answers again, or the viewer dismisses it.
const UNSAVED: &str = "The server does not hear where you are right now. Multiplex keeps your place and sends it later.";

/// Whether a message only says that there was no answer.
fn is_lost_message(message: &str) -> bool {
    message == Error::Transport(String::new()).to_string()
}

/// What was open before the library was.
struct Place {
    screen: Screen,
    sidebar_page: SidebarPage,
    pages: Vec<Page>,
    panel: Panel,
}

impl DesktopState {
    pub fn poll_live(&mut self) -> bool {
        let revision = self.cinema.surface.revision();
        let mut handled =
            self.update_chrome() || (self.player.is_some() && self.cinema.revision != revision);
        self.cinema.revision = revision;
        while let Some(call) = self.mcp.as_ref().and_then(|m| m.calls.try_recv().ok()) {
            call.apply(self);
            handled = true;
        }
        self.follow_reaching();
        handled |= self.poll_local();
        handled |= self.poll_themes();
        self.refresh_guide();
        let wanted = self.art.take_wanted();
        if !wanted.is_empty() {
            self.send_online(Command::Art(Arc::downgrade(&self.catalog_request), wanted));
        }
        let Mode::Online(controller) = &self.mode else {
            return handled;
        };
        let updates: Vec<_> = controller.updates.try_iter().collect();
        let changed = handled || !updates.is_empty();
        for update in updates {
            match update {
                Update::Status(message) => {
                    if !message.is_empty() {
                        self.joining = None;
                        self.creating_room = false;
                        self.opening = None;
                        self.tuning = None;
                        self.stop_waiting();
                    }
                    self.status = message;
                }
                Update::Failed(error) => {
                    self.complain(&error);
                    self.stop_waiting();
                }
                Update::Gone(state) => {
                    let is_back = self.gone.is_some() && state.is_none();
                    if self.gone.is_none() && state.is_some() && is_lost_message(&self.status) {
                        self.status.clear();
                    }
                    self.gone = state;
                    if is_back {
                        if self.status.starts_with(HAS_TO_WAIT) {
                            self.status.clear();
                        }
                        if matches!(self.panel, Panel::Servers) && self.reaching().is_none() {
                            self.panel = Panel::Closed;
                        }
                        self.server_is_back();
                    }
                }
                Update::SignInPage(address) => {
                    // One that arrives after Cancel is not opened.
                    if let Some(SignIn::Opening(page)) = &mut self.sign_in {
                        *page = Some(address);
                        self.status.clear();
                    }
                }
                Update::SignInDelayed(why) => {
                    if matches!(self.sign_in, Some(SignIn::Opening(_))) {
                        self.sign_in = Some(SignIn::Welcome);
                    }
                    self.status = why;
                }
                // A press since is not taken back.
                Update::SignIn(SignIn::Welcome)
                    if matches!(self.sign_in, Some(SignIn::Opening(_))) => {}
                // Nobody is waiting for the page that expired.
                Update::SignIn(SignIn::Expired) if self.sign_in == Some(SignIn::Welcome) => {}
                Update::SignIn(next) => {
                    // An automatic retry keeps the reason for the last failure on screen.
                    let goes_on = matches!(
                        (&self.sign_in, &next),
                        (Some(SignIn::Reaching(_)), SignIn::Reaching(_))
                    );
                    if !matches!(next, SignIn::Welcome | SignIn::Opening(_)) && !goes_on {
                        self.status.clear();
                    }
                    // Its list belongs to a server that is waited for.
                    if !matches!(next, SignIn::Reaching(_)) && matches!(self.panel, Panel::Servers)
                    {
                        self.panel = Panel::Closed;
                    }
                    self.comes_back |= matches!(next, SignIn::Reaching(_)) && self.is_in_browser();
                    self.sign_in = Some(next);
                    // The card covers the button that a menu hangs on.
                    if self.reaching().is_some()
                        && !self.is_arriving()
                        && matches!(self.panel, Panel::Menu(_))
                    {
                        self.panel = Panel::Closed;
                    }
                }
                Update::SignInFailed(client, message) => {
                    self.mode = Mode::SignedOut(client);
                    self.sign_in = Some(SignIn::Welcome);
                    self.status = message;
                }
                Update::Rooms(request, result) => {
                    // A reply from before a server switch, sign-out, or join is out of date.
                    if request.upgrade().is_none() {
                        continue;
                    }
                    match result {
                        Ok(rooms) => {
                            self.show_invitations(rooms);
                            self.load_room_posters();
                            self.load_faces();
                        }
                        Err(error) => {
                            // Those that were read before stay when nobody answers.
                            if !error.is_lost() {
                                self.invitations = None;
                            }
                            // Home says nothing of it; only the room surfaces report the failure.
                            if self.screen == Screen::Rooms {
                                self.status = error.to_string();
                            }
                        }
                    }
                }
                Update::Artwork(request, art) => {
                    if request.upgrade().is_some() {
                        self.art.extend(art);
                    }
                }
                Update::Downloads(scope, rows, posters) => {
                    if self.downloads.scope.as_ref() != Some(&scope) {
                        if self.is_offline() {
                            self.close_local();
                        }
                        self.downloads = Downloads {
                            scope: Some(scope),
                            rows,
                            posters,
                            ..Default::default()
                        };
                    }
                }
                Update::Progress(scope, wanted, step, control) => {
                    if self.downloads.scope.as_ref() == Some(&scope) {
                        self.forget_download(&wanted.key);
                        self.downloads.transfer = Some(Transfer {
                            wanted,
                            step,
                            control,
                        });
                    }
                }
                Update::Downloaded(scope, result) => {
                    if self.downloads.scope.as_ref() == Some(&scope) {
                        let transfer = self.downloads.transfer.take();
                        match (result, transfer) {
                            (Ok(saved), _) => self.downloads.rows.push(saved),
                            (Err(e), Some(Transfer { wanted, .. })) if !e.is_canceled() => {
                                let why = e.to_string();
                                // Its page says it already.
                                let is_seen = self.pages.is_empty()
                                    && self.screen == Screen::Library(LibraryTab::Downloads);
                                if !is_seen {
                                    self.status =
                                        format!("{} was not downloaded. {why}", wanted.title);
                                }
                                self.downloads.failed.push(Failed { wanted, why });
                            }
                            (Err(e), _) => self.status = e.to_string(),
                        }
                    }
                }
                Update::Synced(saved, known) => {
                    // It plays on, so there will be more to tell, but it is known what of it arrived.
                    if let Some(playing) = self.local.as_mut().and_then(|l| l.saved.as_mut())
                        && playing.key == saved.key
                        && playing.scope == saved.scope
                    {
                        playing.heard(known);
                        continue;
                    }
                    if let Some(row) = self.downloads.rows.iter_mut().find(|s| **s == saved)
                        && let Err(e) = row.synced(known)
                    {
                        self.status = e.to_string();
                    }
                }
                Update::RetrySync => self.sync_downloads(),
                Update::Library(installed) => {
                    let Installed {
                        catalog,
                        art,
                        servers,
                        active,
                        account,
                        open,
                        renews,
                        is_kept,
                        company,
                        places,
                    } = *installed;
                    self.unsent_places = places;
                    let is_live_due = catalog.is_live_due && !is_kept;
                    if renews {
                        self.renew(servers, active, account, catalog);
                        if is_live_due {
                            self.read_guide();
                        }
                        continue;
                    }
                    let downloads = self.screen == Screen::Library(LibraryTab::Downloads)
                        || matches!(self.panel, Panel::Downloads);
                    let page = self.sidebar_page;
                    let place = self.reaching().is_some().then(|| self.place());
                    self.adopt_servers(servers, active, account, catalog, art);
                    if let Some(place) = place {
                        self.go_on_at(place);
                    }
                    if is_kept {
                        // What was not kept is missing only until the server is there.
                        self.status.clear();
                    }
                    if is_live_due {
                        self.read_guide();
                    }
                    self.load_watchlist();
                    self.refresh_rooms();
                    self.take_company(company);
                    self.send_auto_play();
                    self.send_playback_defaults();
                    if downloads {
                        self.screen = Screen::Library(LibraryTab::Downloads);
                    }
                    self.sync_downloads();
                    if let Some(open) = open {
                        self.sidebar_page = page;
                        self.open_now(open);
                    }
                    if !is_kept {
                        self.join_pending();
                    }
                }
                Update::Server(server) => {
                    let machine = server.machine_id.clone();
                    self.servers.push(server);
                    self.list_libraries(machine);
                }
                Update::ServerLibraries(request, machine, result) => {
                    if request.upgrade().is_some()
                        && let Some(server) =
                            self.servers.iter_mut().find(|s| s.machine_id == machine)
                    {
                        server.libraries = match result {
                            Ok(mut libraries) => {
                                libraries.sort_by_key(|l| library_rank(l.kind));
                                Libraries::Loaded(libraries)
                            }
                            Err(error) => Libraries::Failed(error.to_string()),
                        };
                    }
                }
                Update::Section(..)
                | Update::Meta(..)
                | Update::Grid(..)
                | Update::FilterValues(..)
                | Update::HomeHubs(..) => self.library_update(update),
                Update::Item(..)
                | Update::List(..)
                | Update::Songs(..)
                | Update::Person(..)
                | Update::Guide(..) => self.page_update(update),
                Update::Xml(request, file) => {
                    if request.upgrade().is_some() {
                        self.xml_arrived(file);
                    }
                }
                Update::Found(..) | Update::SearchDone(_) => self.search_update(update),
                Update::ChoosePlaylist(wanted, found) => {
                    if let Panel::AddToPlaylist { key, lists, .. } = &mut self.panel
                        && *key == wanted
                    {
                        *lists = Some(found);
                    }
                }
                Update::PlaylistsChanged(message) => {
                    self.status = message;
                    self.reload_section();
                    self.reload_playlist();
                }
                Update::Watchlist(request, result) => {
                    if request.upgrade().is_none() {
                        continue;
                    }
                    self.watchlist_unread = false;
                    self.watchlist_failure = result.as_ref().err().map(ToString::to_string);
                    if let Ok(watchlist) = result {
                        self.watchlist = watchlist.items;
                        self.watchlist_titles = watchlist.titles;
                        if let Some(error) = watchlist.error {
                            self.status = format!(
                                "Part of your Watchlist could not be looked up on {}. {error}",
                                self.server_name.as_deref().unwrap_or("this server")
                            );
                        }
                    }
                }
                Update::WatchlistChanged => self.load_watchlist(),
                Update::RemovedRecent(key) => {
                    self.set_offset(&key, 0);
                    if let Some(i) = self.shelves.iter().position(|s| s.shelf_id == "recent") {
                        self.shelves[i].items.retain(|item| item.key() != key);
                        if self.shelves[i].items.is_empty() {
                            self.shelves.remove(i);
                        }
                    }
                }
                Update::PinnedSources(source, result) => {
                    if self
                        .pending_pin
                        .as_ref()
                        .is_some_and(|pending| Arc::ptr_eq(pending, &source))
                    {
                        self.pending_pin = None;
                        match result {
                            Ok(pins) => {
                                self.pinned_sources = pins;
                                self.pins_edited = true;
                            }
                            Err(error) => {
                                self.status = format!("Could not save library pins. {error}")
                            }
                        }
                    }
                }
                Update::Refused => {
                    self.forget_account();
                    self.sign_in = Some(SignIn::Welcome);
                }
                Update::Switched => {
                    self.leave_account();
                    self.holds_reaching = false;
                    let first = Reaching::first(None, None);
                    self.sign_in = Some(SignIn::Reaching(Box::new(first)));
                }
                Update::SignedOut(client) => {
                    // The next step is almost always another sign-in, so have its page ready. The
                    // emulator approves its own PINs, which would undo the sign-out.
                    let prefetch = !client.is_emulator();
                    self.mode = Mode::SignedOut(client);
                    self.sign_in = Some(SignIn::Welcome);
                    self.forget_account();
                    if prefetch {
                        self.restart_worker();
                    }
                }
                Update::Profiles(users) => self.show_profiles(users),
                Update::Friends(users) => {
                    self.keep_faces(&users);
                    self.show_friends(users);
                }
                Update::Faces(users) => self.keep_faces(&users),
                Update::PlayAnswered => self.starting = None,
                Update::Dismissed => {
                    self.cinema.details.next = None;
                    self.cinema.queue.clear();
                }
                Update::NextEpisode(next) => self.cinema.next_episode = next,
                Update::RoomsChanged => self.refresh_rooms(),
                Update::Queue(queue) => {
                    self.cinema.queue = queue;
                    if self.cinema.queue.is_empty()
                        && matches!(self.panel, Panel::Menu(Menu::Player(PlayerPane::Queue)))
                    {
                        self.panel = Panel::Closed;
                    }
                }
                Update::Watched(key, watched) => {
                    self.apply_watched(&key, watched);
                }
                Update::Recent(shelf, art) => {
                    self.recent_unread = false;
                    self.art.extend(art);
                    self.shelves.truncate(self.library_shelf_count);
                    if let Some(shelf) = shelf {
                        for item in &shelf.items {
                            self.set_offset(item.key(), crate::catalog::resume_ms(item));
                        }
                        self.shelves.push(shelf);
                    }
                    // Section hubs carry Continue Watching rows, and the open title its progress.
                    self.reload_section();
                    self.reload_open_item();
                }
                Update::Details(details, surface) => {
                    if let Some(wake) = &self.wake {
                        surface.set_waker(wake.clone());
                    }
                    self.cinema = Cinema::new(surface, details);
                    self.tuning = None;
                    self.panel = Panel::Closed;
                }
                Update::Setting(setting) => self.cinema.apply_setting(setting),
                Update::Converted(converted) => self.cinema.converted = converted,
                Update::Picked(pick) => self.change_prefs(|prefs| prefs.picks.remember(pick)),
                Update::Room(room) => {
                    let changed = self.room.room_id != room.room_id;
                    let left = room.room_id.is_empty();
                    // Only what plays already makes a room that is under way at once.
                    let goes_on = self.creating_room && room.phase == RoomPhase::Started;
                    if changed {
                        self.invitations = None;
                        self.rooms_request = Arc::new(());
                        self.joining = None;
                        self.creating_room = false;
                        self.docked = false;
                    }
                    // Someone started: everyone's player comes back to the front.
                    if self.room.phase == RoomPhase::Lobby && room.phase == RoomPhase::Started {
                        self.docked = false;
                    }
                    let arriving = room.arriving;
                    self.room = *room;
                    self.load_faces();
                    match (changed, left) {
                        (true, false) if arriving => {}
                        (true, false) if goes_on => self.panel = Panel::Closed,
                        (true, false) => self.show_lobby(),
                        (true, true) if self.screen == Screen::Rooms => self.open_home(),
                        (true, true) => self.refresh_rooms(),
                        (false, _) => {}
                    }
                }
                // A docked player stays docked: the next title in the queue may follow at once.
                Update::Stopped => {
                    self.show_transport_overlay = false;
                    self.player = None;
                    self.cinema = Cinema::default();
                    if matches!(self.panel, Panel::Menu(Menu::Player(_) | Menu::Room)) {
                        self.panel = Panel::Closed;
                    }
                    self.focus = FocusTarget::HeroCta;
                }
                Update::Left(key, place) => self.set_offset(&key, place),
                Update::Flow(flow) => {
                    // The player's own card says it, unless the player is a bar under the library and
                    // nothing else does.
                    if let Flow::Stopped(why) = &flow
                        && !self.player_open()
                        && self.notice().is_none()
                    {
                        self.status = why.clone();
                    }
                    self.cinema.is_reopening = false;
                    self.cinema.flow = flow;
                }
                Update::Unsaved(true) => self.status = UNSAVED.into(),
                Update::Unsaved(false) => {
                    if self.status == UNSAVED {
                        self.status.clear();
                    }
                }
                Update::Player(title, tel, caption) => {
                    self.cinema.caption = caption;
                    if self.player.is_none() {
                        self.show_transport_overlay = true;
                        self.focus = FocusTarget::Transport(TransportControl::PlayPause);
                    }
                    if tel.volume > 0 {
                        self.volume = tel.volume;
                    }
                    self.muted = tel.muted || tel.volume == 0;
                    if tel.media_kind == MediaKind::LiveTv && tel.presented_frames > 0 {
                        let began = crate::net::now_ms().saturating_sub(tel.position_ms);
                        self.cinema.live_since_ms.get_or_insert(began);
                    }
                    self.player = Some((title, tel));
                }
            }
        }
        self.tell_watching();
        let changed = self.settle_grid(Instant::now()) || changed;
        if changed {
            self.settle_home();
        }
        self.update_chrome() || changed
    }

    /// Shows who was there the last time, until their own answers are here.
    fn take_company(&mut self, company: crate::net::Company) {
        if !company.profiles.is_empty() {
            self.show_profiles(company.profiles);
        }
        if let Some(friends) = company.friends {
            self.keep_faces(&friends);
        }
        if let Some(rooms) = company.rooms {
            self.show_invitations(rooms);
        }
    }

    /// Where the viewer went while the server was looked for. What was open over the card about that is
    /// not wanted any more.
    fn place(&mut self) -> Place {
        let panel = match std::mem::take(&mut self.panel) {
            Panel::Servers | Panel::Profiles | Panel::ProfilePin { .. } | Panel::Downloads => {
                Panel::Closed
            }
            panel => panel,
        };
        Place {
            screen: self.screen,
            sidebar_page: self.sidebar_page,
            pages: std::mem::take(&mut self.pages),
            panel,
        }
    }

    /// Goes on there, now that the library is here.
    fn go_on_at(&mut self, place: Place) {
        self.screen = place.screen;
        self.sidebar_page = place.sidebar_page;
        self.pages = place.pages;
        self.panel = place.panel;
        let recent = self.recent_searches().to_vec();
        if let Some(palette) = self.search_palette_mut() {
            palette.recent = recent;
            self.search_changed();
        }
    }

    /// Forgets whose library it was, and all of it.
    fn forget_account(&mut self) {
        self.leave_account();
        if !self.prefs.searches.is_empty() {
            self.change_prefs(|prefs| prefs.searches.clear());
        }
    }

    /// Takes the library of a profile off the screen.
    fn leave_account(&mut self) {
        self.downloads = Downloads::default();
        self.gone = None;
        self.status.clear();
        self.screen = Screen::Home;
        self.docked = false;
        self.creating_room = false;
        self.server_name = None;
        self.user_name = None;
        self.servers.clear();
        self.servers_request = Arc::new(());
        self.account = None;
        self.profiles.clear();
        self.starting = None;
        self.opening = None;
        self.active_server = None;
        self.machine_id = None;
        self.rooms_request = Arc::new(());
        self.joining = None;
        self.shows.clear();
        self.sections.clear();
        self.forget_pages();
        self.watchlist.clear();
        self.watchlist_titles.clear();
        self.watchlist_request = Arc::new(());
        self.watchlist_unread = true;
        self.watchlist_failure = None;
        self.pinned_sources.clear();
        self.pending_pin = None;
        self.library_shelf_count = 0;
        self.shelves.clear();
        self.guide.clear();
        self.watched.clear();
        self.panel = Panel::Closed;
        self.sidebar_page = SidebarPage::Main;
        self.invitations = None;
        self.faces = None;
        self.room = WatchTogetherState::empty("", &[]);
        self.art = Default::default();
        self.active_title = "Multiplex".into();
    }

    /// Closes a dialog whose answer is not coming.
    fn stop_waiting(&mut self) {
        if matches!(
            self.panel,
            Panel::Friends { users: None, .. } | Panel::AddToPlaylist { lists: None, .. }
        ) {
            self.panel = Panel::Closed;
        }
    }

    /// Whether the message on screen is only that the viewer's place is not being saved.
    pub(crate) fn is_unsaved_notice(&self) -> bool {
        self.status == UNSAVED
    }

    /// Deterministic headless rendering of data fetched through the live client.
    pub fn hydrate(&mut self, catalog: Catalog, room: WatchTogetherState) {
        self.mode = Mode::Snapshot;
        self.room = room;
        self.install(catalog, crate::artwork::take_staged());
        let snap = self.room.syncplay.snapshot();
        if let Some(item) = self
            .shelves
            .get(self.selection.0)
            .and_then(|s| s.items.first())
        {
            let result = self
                .video
                .load(item.key(), item.media_kind(), media_item_duration_ms(item))
                .and_then(|()| self.video.seek_ms(snap.position_ms))
                .and_then(|()| {
                    if snap.paused {
                        self.video.pause()
                    } else {
                        self.video.play()
                    }
                });
            if let Err(error) = result {
                self.status = error.to_string();
            }
        }
    }

    /// Takes in the library that is open, read again. What the viewer looks at stays, and is read again
    /// too.
    fn renew(
        &mut self,
        servers: Vec<Server>,
        active: Option<usize>,
        account: Account,
        catalog: Catalog,
    ) {
        let shelf = |state: &Self, index: usize| Some(state.shelves.get(index)?.shelf_id.clone());
        let selected = shelf(self, self.selection.0);
        let browsed = self.library.index.and_then(|index| shelf(self, index));
        self.keep_libraries(servers, active, account, catalog);
        let find = |id: Option<String>| {
            let id = id?;
            self.shelves.iter().position(|shelf| shelf.shelf_id == id)
        };
        let (selected, browsed) = (find(selected), find(browsed));
        // It is read again here.
        self.gone = None;
        self.library.index = browsed;
        self.load_missing_libraries();
        if let Some(selected) = selected {
            self.selection.0 = selected;
        } else {
            self.open_home();
        }
        if self.profiles.is_empty() {
            self.send_online(Command::Profiles);
        }
        self.load_watchlist();
        self.server_is_back();
        self.sync_downloads();
        self.join_pending();
    }

    /// Joins the room that the app was started for.
    fn join_pending(&mut self) {
        if let Some(id) = self.pending_room.take() {
            self.send(Command::Join(id));
        }
    }

    /// The library itself: what is on Home and in the sidebar.
    pub(super) fn take_catalog(&mut self, catalog: Catalog) {
        self.machine_id = Some(catalog.machine_identifier);
        self.shows.clear();
        for show in catalog.shows {
            self.shows
                .entry(show.section_key.clone())
                .or_default()
                .push(show);
        }
        self.catalog_id = catalog.id;
        self.sections = catalog.sections;
        self.take_hubs(catalog.hubs);
        self.pinned_sources = catalog.pinned_sources.unwrap_or_default();
        self.pins_edited = false;
        self.watched = catalog.watched;
        self.server_name = catalog.server_name;
        self.user_name = catalog.user_name;
        self.shelves = catalog.shelves;
        self.guide = catalog.guide;
        self.library_shelf_count = catalog.totals.len();
        self.live_unread =
            catalog.live_error.is_some() || (catalog.is_live_due && catalog.has_tuner);
        self.recent_unread = catalog.recent_error.is_some();
        let live = catalog
            .live_error
            .map(|e| format!("Live TV could not be read. {e} Open Live TV to try again."));
        let recent = catalog
            .recent_error
            .map(|e| format!("Continue Watching could not be read. {e} Open Home to try again."));
        let hubs = catalog.hubs_error.map(|e| hubs_unread(&e));
        let failures: Vec<_> = live.into_iter().chain(recent).chain(hubs).collect();
        self.status = failures.join(" ");
    }

    pub(super) fn install(&mut self, catalog: Catalog, art: crate::artwork::ArtworkCache) {
        self.comes_back |= self.is_in_browser();
        self.sign_in = None;
        self.panel = Panel::Closed;
        self.sidebar_page = SidebarPage::Main;
        self.invitations = None;
        self.rooms_request = Arc::new(());
        self.joining = None;
        self.library_pivot = LibraryPivot::default();
        self.forget_pages();
        self.watchlist.clear();
        self.watchlist_titles.clear();
        self.pending_pin = None;
        self.opening = None;
        self.art = art;
        self.art.wake_with(self.wake.clone());
        self.screen = Screen::Home;
        self.take_catalog(catalog);
        let first = self
            .shelves
            .iter()
            .position(|s| !s.items.is_empty() || self.sections.contains_key(&s.shelf_id))
            .unwrap_or(0);
        let first = self
            .shelves
            .iter()
            .position(|s| s.shelf_id == "recent")
            .unwrap_or(first);
        self.browse(first, 0);
    }

    /// Drops every page and answer that belongs to the server being left.
    fn forget_pages(&mut self) {
        self.catalog_request = Arc::new(());
        self.hubs_request = Arc::new(());
        self.library = LibraryView::empty();
        self.spots = Default::default();
        self.home_order.clear();
        self.hubs_gone.clear();
        self.home_scroll.set(0.0);
        self.libraries_before.clear();
        self.plays_when_here = None;
        self.hubs.clear();
        self.pages.clear();
        self.item_views.clear();
        self.live_unread = false;
        self.recent_unread = false;
        self.guide_read = None;
        self.shared_key = None;
    }
}
