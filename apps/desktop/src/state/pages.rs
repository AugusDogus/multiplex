//! Pages opened on top of a screen: one title, or a grid of them.
use std::sync::Arc;

use mpx_protocol::{MediaItem, MediaKind};

use super::{DesktopState, LibraryTab, Menu, Panel, PlaysLater, Screen, live_now::refreshed};
use crate::{
    catalog::{Appearances, Hub, ItemPage, Page as Titles, Playlist, WatchlistItem},
    live::{Command, LibraryCommand, ListSource, Look, Opening, QueueEnd, Update},
    metadata::{Kind, Metadata},
    play_list,
};

/// Something being read from the server. What is already known stays on screen meanwhile.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub enum Load {
    #[default]
    Loading,
    Ready,
    Failed(String),
}

impl Load {
    fn settle<T>(&mut self, result: crate::net::Result<T>) -> Option<T> {
        match result {
            Ok(value) => {
                *self = Self::Ready;
                Some(value)
            }
            Err(error) => {
                *self = Self::Failed(error.to_string());
                None
            }
        }
    }
}

/// Titles that arrive a page at a time.
#[derive(Default)]
pub struct Listing {
    pub items: Vec<Metadata>,
    /// How many there are in all, which can be more than have arrived.
    pub total: usize,
    pub load: Load,
    /// How many the server has sent, with those that cannot be shown.
    pub(super) sent: usize,
    /// Whether the last of them has arrived.
    pub(super) is_whole: bool,
    /// What to read again when the server is back.
    source: Option<ListSource>,
    pub(super) request: Arc<()>,
}

impl Listing {
    pub(super) fn ready(items: Vec<Metadata>) -> Self {
        Self {
            total: items.len(),
            sent: items.len(),
            items,
            load: Load::Ready,
            is_whole: true,
            ..Default::default()
        }
    }

    /// One that is still to be read.
    fn of(source: ListSource) -> Self {
        Self {
            source: Some(source),
            ..Default::default()
        }
    }

    pub(crate) fn extend(&mut self, page: crate::net::Result<Titles>) {
        // A page that fails keeps the titles before it.
        if let Some(page) = self.load.settle(page) {
            if page.start == 0 {
                self.items.clear();
                self.sent = 0;
            }
            self.sent += page.sent;
            self.items.extend(page.items);
            self.is_whole = page.sent == 0 || self.sent >= page.total;
            self.total = page.total.max(self.items.len());
        }
    }

    /// Whether nothing more is coming: it is all here, or the rest failed.
    pub fn is_settled(&self) -> bool {
        self.is_whole || matches!(self.load, Load::Failed(_))
    }

    pub fn is_empty(&self) -> bool {
        self.items.is_empty() && self.load == Load::Ready
    }
}

/// One title's page: what the row it was opened from knew, then the full item.
pub struct ItemView {
    pub page: ItemPage,
    pub load: Load,
    /// Whether its page was opened before all of it was known. Lines that come later have a place on it
    /// from the start, so that the buttons under them stay where they are.
    pub is_early: bool,
}

pub enum Page {
    /// A title, by rating key. Its [`ItemView`] is kept apart, so going back shows it at once.
    Item(String),
    /// A member of a cast, with what they are in on this server.
    Person {
        name: String,
        thumb: Option<String>,
        number: u64,
        found: Appearances,
        load: Load,
        request: Arc<()>,
    },
    /// A hub's or collection's titles.
    Titles {
        title: String,
        /// Heads the page of a collection, which a hub has nothing for.
        collection: Option<Box<Metadata>>,
        list: Listing,
    },
    Playlist {
        playlist: Playlist,
        rename: Box<rune::TextEdit>,
        list: Listing,
        /// The gap that a dragged row would land in, counted from the top.
        landing: Option<usize>,
    },
    Watchlist,
}

impl DesktopState {
    pub fn page(&self) -> Option<&Page> {
        self.pages.last()
    }

    /// The title whose own page is open.
    pub fn open_item(&self) -> Option<&ItemView> {
        match self.pages.last()? {
            Page::Item(key) => self.item_views.get(key),
            _ => None,
        }
    }

    /// Whether the page on screen is that of this title.
    pub(crate) fn is_open_title(&self, key: &str) -> bool {
        matches!(self.pages.last(), Some(Page::Item(open)) if open == key)
    }

    pub(crate) fn item_view(&self, key: &str) -> Option<&ItemView> {
        self.item_views.get(key)
    }

    /// Opens a title's page. Its row fills the header until the full item arrives.
    pub fn open_metadata(&mut self, item: &Metadata) {
        match item.kind() {
            Kind::Collection => {
                let source = ListSource::Collection(item.rating_key.clone());
                let collection = Some(Box::new(item.clone()));
                self.open_list(item.title.clone(), collection, source);
                return;
            }
            Kind::Channel => {
                self.play_channel(&item.rating_key);
                return;
            }
            Kind::Photo => {
                self.open_photo(item);
                return;
            }
            _ => {}
        }
        if let Some(view) = self.item_views.get_mut(&item.rating_key) {
            view.is_early = view.load != Load::Ready;
        }
        self.load_item(item);
        self.show_page(Page::Item(item.rating_key.clone()));
        self.active_title = item.title.clone();
    }

    /// Reads a title in full, keeping any earlier copy on screen while it does.
    pub(crate) fn load_item(&mut self, item: &Metadata) {
        let mut look = Look::Again;
        if !self.item_views.contains_key(&item.rating_key) {
            let machine = self.machine_id.clone().unwrap_or_default();
            // Rows from the server can play as they are. One built from the catalog leaves out where
            // its file is, which the catalog's own copy knows.
            let known = || {
                let mut items = self.shelves.iter().flat_map(|shelf| &shelf.items);
                items.find(|known| known.key() == item.rating_key).cloned()
            };
            let view = ItemView {
                page: ItemPage {
                    target: item.clone().playable(&machine).or_else(known).map(Box::new),
                    item: item.clone(),
                    children: vec![],
                },
                load: if self.is_online() {
                    Load::Loading
                } else {
                    Load::Ready
                },
                is_early: self.is_online(),
            };
            self.item_views.insert(item.rating_key.clone(), view);
            look = Look::First;
        }
        self.request_item(item.rating_key.clone(), look);
    }

    /// Starts reading a title before it is opened, once per server.
    pub(crate) fn prefetch_item(&mut self, item: &Metadata) {
        let opens_a_page = !matches!(item.kind(), Kind::Collection | Kind::Channel | Kind::Photo);
        if opens_a_page && !self.item_views.contains_key(&item.rating_key) {
            self.load_item(item);
        }
    }

    fn request_item(&mut self, key: String, look: Look) {
        let request = Arc::downgrade(&self.catalog_request);
        self.send_online(Command::Item(request, key, look));
    }

    pub(super) fn reload_open_item(&mut self) {
        if let Some(Page::Item(key)) = self.pages.last() {
            self.request_item(key.clone(), Look::Again);
        }
    }

    pub(crate) fn retry_item(&mut self) {
        if let Some(Page::Item(key)) = self.pages.last()
            && let Some(view) = self.item_views.get_mut(key)
        {
            view.load = Load::Loading;
        }
        self.reload_open_item();
    }

    pub(super) fn item_arrived(&mut self, key: &str, page: crate::net::Result<Box<ItemPage>>) {
        let Some(view) = self.item_views.get_mut(key) else {
            return;
        };
        // What was read before stays, and the server is looked for already.
        if view.load == Load::Ready && page.as_ref().is_err_and(crate::net::Error::is_lost) {
            return;
        }
        if let Some(mut page) = view.load.settle(page) {
            // A show resumes from Continue Watching, wherever in it that episode is.
            if page.item.kind() == Kind::Show
                && let Some(episode) = self
                    .shelves
                    .iter()
                    .find(|s| s.shelf_id == "recent")
                    .and_then(|recent| {
                        recent.items.iter().find(
                            |item| matches!(item, MediaItem::Tv(ep) if ep.series_rating_key == key),
                        )
                    })
            {
                page.target = Some(Box::new(episode.clone()));
            }
            view.page = *page;
        }
    }

    pub(super) fn show_page(&mut self, page: Page) {
        self.panel = Panel::Closed;
        self.plays_when_here = None;
        self.shared_key = None;
        // Reopening the page on top replaces it instead of stacking a copy.
        if let (Some(Page::Item(top)), Page::Item(new)) = (self.pages.last(), &page)
            && top == new
        {
            self.pages.pop();
        }
        self.pages.push(page);
    }

    /// Returns to the page this one was opened from.
    pub(crate) fn close_page(&mut self) {
        self.pages.pop();
        self.returns();
        self.plays_when_here = None;
        self.panel = Panel::Closed;
        if let Some(view) = self.open_item() {
            self.active_title = view.page.item.title.clone();
        }
        // One that could not be read may be there by now.
        if self.has_failed() && self.gone.is_none() {
            self.read_again();
        } else {
            self.reload_open_item();
        }
    }

    pub(crate) fn open_titles(&mut self, title: String, source: ListSource) {
        self.open_list(title, None, source);
    }

    fn open_list(&mut self, title: String, collection: Option<Box<Metadata>>, source: ListSource) {
        let list = Listing::of(source);
        self.request_list(&list);
        self.show_page(Page::Titles {
            title,
            collection,
            list,
        });
    }

    /// Titles of the open collection or playlist, once they are all here.
    fn listed(&self) -> &[Metadata] {
        match self.pages.last() {
            Some(Page::Titles { list, .. } | Page::Playlist { list, .. }) if list.is_settled() => {
                &list.items
            }
            _ => &[],
        }
    }

    /// Whether the open collection or playlist is still on its way: songs would stop in the middle.
    fn is_list_coming(&self) -> bool {
        matches!(
            self.pages.last(),
            Some(Page::Titles { list, .. } | Page::Playlist { list, .. }) if !list.is_settled()
        )
    }

    /// Plays the open collection or playlist. Songs go on through it.
    pub(crate) fn play_list(&mut self) {
        if self.is_list_coming() {
            self.plays_when_here = Some(PlaysLater::List);
            return;
        }
        let Some(first) = play_list::first(self.listed()).cloned() else {
            return;
        };
        if first.kind() != Kind::Track {
            return self.play_metadata(&first);
        }
        let songs = play_list::songs(self.listed());
        let place = songs.iter().position(|s| s.rating_key == first.rating_key);
        self.play_songs(&songs, place.unwrap_or_default());
    }

    pub(crate) fn shuffle_list(&mut self) {
        if self.is_list_coming() {
            self.plays_when_here = Some(PlaysLater::Shuffled);
            return;
        }
        let songs = play_list::shuffled(self.listed());
        if !songs.is_empty() {
            self.play_songs(&songs, 0);
        }
    }

    /// Opens a hub's full grid.
    pub(crate) fn open_hub(&mut self, hub: &Hub) {
        if let Some(path) = &hub.path {
            self.open_titles(hub.title.clone(), ListSource::Path(path.clone()));
        }
    }

    pub(crate) fn open_playlist(&mut self, playlist: Playlist) {
        let list = Listing::of(ListSource::Playlist(playlist.rating_key.clone()));
        self.request_list(&list);
        self.show_page(Page::Playlist {
            playlist,
            rename: Box::default(),
            list,
            landing: None,
        });
    }

    fn request_list(&mut self, list: &Listing) {
        if let Some(source) = list.source.clone() {
            let request = Arc::downgrade(&list.request);
            self.send_online(Command::List(request, source, list.sent));
        }
    }

    pub(super) fn reload_playlist(&mut self) {
        if matches!(self.pages.last(), Some(Page::Playlist { .. })) {
            self.reload_list();
        }
    }

    /// Reads the open list again. Its rows stay until their replacements arrive.
    fn reload_list(&mut self) {
        let Some(Page::Playlist { list, .. } | Page::Titles { list, .. }) = self.pages.last_mut()
        else {
            return;
        };
        list.load = Load::Loading;
        list.request = Arc::new(());
        let command = list
            .source
            .clone()
            .map(|source| Command::List(Arc::downgrade(&list.request), source, list.sent));
        if let Some(command) = command {
            self.send_online(command);
        }
    }

    /// The server answers again. What is on screen is read again, and stays until that is here.
    pub(super) fn server_is_back(&mut self) {
        self.art.ask_again();
        // Home reads it when it is opened.
        self.recent_unread = true;
        if self.search_palette().is_some_and(|palette| palette.failed) {
            self.search_changed();
        }
        self.read_again();
    }

    pub(crate) fn read_again(&mut self) {
        match (self.pages.last(), self.screen) {
            (Some(Page::Item(key)), _) => {
                if let Some(view) = self.item_views.get_mut(key)
                    && matches!(view.load, Load::Failed(_))
                {
                    view.load = Load::Loading;
                }
                self.reload_open_item();
            }
            (Some(Page::Titles { .. } | Page::Playlist { .. }), _) => self.reload_list(),
            (
                Some(Page::Person {
                    load: Load::Failed(_),
                    ..
                }),
                _,
            ) => {
                self.retry_person();
            }
            (Some(Page::Person { .. }), _) => self.reload_person(),
            (Some(Page::Watchlist), _) => self.load_watchlist(),
            (None, Screen::Home) => {
                if self.player.is_none() {
                    self.send_online(Command::Recent);
                }
                self.load_hubs();
                self.load_watchlist();
                if !self.in_room() {
                    self.refresh_rooms();
                }
            }
            (None, Screen::Library(LibraryTab::Catalog)) if self.is_guide() => self.reload_guide(),
            (None, Screen::Library(LibraryTab::Catalog)) => self.reload_library(),
            (None, _) => {}
        }
    }

    fn has_failed(&self) -> bool {
        let load = match self.pages.last() {
            Some(Page::Item(key)) => self.item_views.get(key).map(|view| &view.load),
            Some(Page::Titles { list, .. } | Page::Playlist { list, .. }) => Some(&list.load),
            Some(Page::Person { load, .. }) => Some(load),
            Some(Page::Watchlist) => None,
            None => return self.library.has_failures(),
        };
        matches!(load, Some(Load::Failed(_)))
    }

    /// Whether the page on screen has nothing at all to show, not even what it is about.
    pub(crate) fn page_is_bare(&self) -> bool {
        match (self.pages.last(), self.screen) {
            (
                Some(Page::Titles {
                    collection: None,
                    list,
                    ..
                }),
                _,
            ) => list.items.is_empty() && self.page_lacks() == Some(true),
            (Some(_), _) => false,
            (None, Screen::Library(LibraryTab::Catalog)) if self.is_guide() => {
                self.live_unread && self.shelves[self.selection.0].items.is_empty()
            }
            (None, Screen::Library(LibraryTab::Catalog)) => {
                self.library_lacks()
                    && (self.library_pivot != super::LibraryPivot::Library
                        || self.library.grid.items.is_empty())
            }
            (None, Screen::Home) => self.home_rows().is_empty(),
            (None, _) => false,
        }
    }

    /// Whether something of the page on screen is missing, or `None` for one that is not the server's.
    pub(crate) fn page_lacks(&self) -> Option<bool> {
        let is_short = |list: &Listing| !list.is_whole;
        Some(match (self.pages.last(), self.screen) {
            (Some(Page::Item(key)), _) => {
                let view = self.item_views.get(key);
                view.is_none_or(|view| view.load != Load::Ready)
            }
            (Some(Page::Titles { list, .. } | Page::Playlist { list, .. }), _) => is_short(list),
            (Some(Page::Person { load, .. }), _) => *load != Load::Ready,
            (None, Screen::Library(LibraryTab::Catalog)) if self.is_guide() => self.live_unread,
            (None, Screen::Library(LibraryTab::Catalog)) => self.library_lacks(),
            (None, Screen::Home) => self.home_rows().is_empty(),
            (Some(Page::Watchlist), _) | (None, _) => return None,
        })
    }

    pub(super) fn list_arrived(
        &mut self,
        request: &std::sync::Weak<()>,
        page: crate::net::Result<Titles>,
    ) {
        let list = self.pages.iter_mut().find_map(|page| match page {
            Page::Titles { list, .. } | Page::Playlist { list, .. }
                if std::ptr::eq(Arc::as_ptr(&list.request), request.as_ptr()) =>
            {
                Some(list)
            }
            _ => None,
        });
        if let Some(list) = list {
            // The rows hide the list's own message.
            if let Err(error) = &page
                && list.load == Load::Loading
                && !list.items.is_empty()
                && !error.is_lost()
            {
                self.status = error.to_string();
            }
            list.extend(page);
        }
    }

    /// The open playlist's rename field.
    pub(crate) fn playlist_name(&mut self) -> Option<&mut rune::TextEdit> {
        match self.pages.last_mut() {
            Some(Page::Playlist { rename, .. }) => Some(rename),
            _ => None,
        }
    }

    pub(crate) fn rename_playlist(&mut self) {
        let Some(Page::Playlist {
            playlist, rename, ..
        }) = self.pages.last_mut()
        else {
            return;
        };
        let title = rename.text.trim().to_owned();
        if title.is_empty() || title == playlist.title {
            return;
        }
        let key = playlist.rating_key.clone();
        playlist.title.clone_from(&title);
        **rename = rune::TextEdit::default();
        self.library_command(LibraryCommand::RenamePlaylist(key, title));
    }

    /// Moves a playlist row into the gap above row `gap`, or below the last one.
    pub(crate) fn move_playlist_item(&mut self, index: usize, gap: usize) {
        let Some(Page::Playlist { playlist, list, .. }) = self.pages.last_mut() else {
            return;
        };
        let Some((id, after)) = playlist_move(&list.items, index, gap) else {
            return;
        };
        let key = playlist.rating_key.clone();
        let moved = list.items.remove(index);
        let place = if gap > index { gap - 1 } else { gap };
        list.items.insert(place, moved);
        self.library_command(LibraryCommand::MovePlaylistItem(key, id, after));
    }

    /// Moves a row one place up or down.
    pub(crate) fn step_playlist_item(&mut self, index: usize, up: bool) {
        let gap = if up {
            index.checked_sub(1)
        } else {
            Some(index + 2)
        };
        if let Some(gap) = gap {
            self.move_playlist_item(index, gap);
        }
    }

    /// Shows where a dragged row would land.
    pub(crate) fn show_landing(&mut self, gap: Option<usize>) {
        if let Some(Page::Playlist { landing, .. }) = self.pages.last_mut() {
            *landing = gap;
        }
    }

    /// Lets go of a dragged row. The list may have been read again since it was picked up.
    pub(crate) fn land_playlist_item(&mut self, id: &str, gap: usize) {
        self.show_landing(None);
        let Some(Page::Playlist { list, .. }) = self.pages.last() else {
            return;
        };
        let mut ids = list.items.iter().map(|i| i.playlist_item_id.as_deref());
        if let Some(index) = ids.position(|known| known == Some(id)) {
            self.move_playlist_item(index, gap);
        }
    }

    pub(crate) fn remove_playlist_item(&mut self, index: usize) {
        let Some(Page::Playlist { playlist, list, .. }) = self.pages.last_mut() else {
            return;
        };
        let id = list.items.get(index).map(|i| i.playlist_item_id.clone());
        let Some(id) = id.flatten() else {
            return;
        };
        let key = playlist.rating_key.clone();
        list.items.remove(index);
        list.total = list.total.saturating_sub(1);
        self.library_command(LibraryCommand::RemovePlaylistItem(key, id));
    }

    pub(crate) fn open_watchlist(&mut self) {
        self.pages.clear();
        self.screen = Screen::Home;
        self.show_page(Page::Watchlist);
        if self.watchlist_failure.is_some() {
            self.retry_watchlist();
        }
    }

    /// Reads the Watchlist again that could not be read.
    pub(crate) fn retry_watchlist(&mut self) {
        self.watchlist_failure = None;
        self.watchlist_unread = true;
        self.load_watchlist();
    }

    pub(crate) fn open_watchlist_item(&mut self, index: usize) {
        let Some(item) = self.watchlist.get(index) else {
            return;
        };
        match self.watchlist_metadata(item) {
            Some(found) => self.open_metadata(&found),
            None => self.panel = Panel::Watchlist(item.clone()),
        }
    }

    /// The Watchlist, with this server's own copy of every title that it has.
    pub fn watchlist_items(&self) -> Vec<Metadata> {
        let own = |item| self.watchlist_metadata(item);
        let items = self.watchlist.iter();
        items
            .map(|item| own(item).unwrap_or_else(|| item.into()))
            .collect()
    }

    /// The copy of a Watchlist title on this server, if it has one.
    pub(crate) fn watchlist_metadata(&self, item: &WatchlistItem) -> Option<Metadata> {
        self.watchlist_titles.get(&item.rating_key).cloned()
    }

    /// Opens the page of somebody in a cast.
    pub(crate) fn open_cast(&mut self, name: String, thumb: Option<String>, number: u64) {
        let request = Arc::new(());
        self.send_online(Command::Person(Arc::downgrade(&request), number));
        self.show_page(Page::Person {
            name,
            thumb,
            number,
            found: Appearances::default(),
            load: Load::Loading,
            request,
        });
    }

    pub(crate) fn retry_person(&mut self) {
        if let Some(Page::Person { load, .. }) = self.pages.last_mut() {
            *load = Load::Loading;
        }
        self.reload_person();
    }

    fn reload_person(&mut self) {
        let Some(Page::Person {
            number, request, ..
        }) = self.pages.last_mut()
        else {
            return;
        };
        *request = Arc::new(());
        let command = Command::Person(Arc::downgrade(request), *number);
        self.send_online(command);
    }

    fn person_arrived(
        &mut self,
        asked: &std::sync::Weak<()>,
        answer: crate::net::Result<Appearances>,
    ) {
        for page in &mut self.pages {
            if let Page::Person {
                request,
                found,
                load,
                ..
            } = page
                && std::ptr::eq(Arc::as_ptr(request), asked.as_ptr())
            {
                if let Some(theirs) = load.settle(answer) {
                    *found = theirs;
                }
                return;
            }
        }
    }

    /// Opens something on whichever server has it, connecting to that server first.
    pub(super) fn open_on(&mut self, machine: &str, open: Opening) {
        if self.machine_id.as_deref() == Some(machine) {
            self.open_now(open);
        } else {
            self.panel = Panel::Closed;
            self.send(Command::OpenElsewhere(machine.to_owned(), open));
        }
    }

    pub(super) fn open_now(&mut self, open: Opening) {
        match open {
            Opening::Library(key) => match self.shelves.iter().position(|s| s.shelf_id == key) {
                Some(shelf) => self.open_library(Some(shelf)),
                None => {
                    self.status = format!(
                        "That library is no longer on {}. Showing Home instead.",
                        self.server_name.as_deref().unwrap_or("this server")
                    )
                }
            },
            Opening::Item(item) => self.open_metadata(&item),
            Opening::Person(person) => match person.number {
                Some(number) => self.open_cast(person.name, person.thumb, number),
                None => self.open_titles(person.name, ListSource::Path(person.key)),
            },
        }
    }

    /// The library an item is in: the one it names, or the one that lists it.
    pub(crate) fn item_library(&self, item: &Metadata) -> Option<usize> {
        if let Some(id) = &item.library_section_id
            && let Some(index) = self.shelves.iter().position(|s| s.shelf_id == *id)
        {
            return Some(index);
        }
        let series = item.grandparent_rating_key.as_deref();
        let keys = [
            Some(&*item.rating_key),
            series,
            item.parent_rating_key.as_deref(),
        ];
        let listed = keys.into_iter().flatten().find_map(|key| {
            self.show_position(key).map(|(tab, _)| tab).or_else(|| {
                self.shelves.iter().position(|shelf| {
                    shelf.shelf_id != "recent" && shelf.items.iter().any(|i| i.key() == key)
                })
            })
        });
        listed.or_else(|| {
            // With several libraries of its kind, only the server can say which one it is in.
            let kind = item.kind().media();
            let mut libraries = (0..self.shelves.len())
                .filter(|&i| self.shelves[i].kind == kind && self.section(i).is_some());
            libraries.next().filter(|_| libraries.next().is_none())
        })
    }

    pub(crate) fn series_title(&self, key: &str) -> Option<&str> {
        let (tab, index) = self.show_position(key)?;
        Some(&self.shelf_shows(tab)[index].title)
    }

    /// Opens the series or season an episode belongs to.
    pub(crate) fn open_parent(&mut self, key: &str, kind: Kind, title: &str) {
        let known = self
            .show_position(key)
            .map(|(tab, index)| Metadata::from(&self.shelf_shows(tab)[index]));
        let item = known.unwrap_or_else(|| Metadata::named(kind, key, title));
        self.open_metadata(&item);
    }

    /// What plays from a menu or the page itself, once it is known.
    pub(crate) fn play_target(&self, key: &str) -> Option<&MediaItem> {
        self.item_views.get(key)?.page.target.as_deref()
    }

    /// A link that opens a title in Plex for anyone with access to this server.
    pub(crate) fn share_link(&self, key: &str) -> Option<String> {
        Some(crate::net::share_link(self.machine_id.as_deref()?, key))
    }

    pub(crate) fn play_metadata(&mut self, item: &Metadata) {
        if item.kind() == Kind::Photo {
            return self.open_photo(item);
        }
        let machine = self.machine_id.clone().unwrap_or_default();
        let playable = item
            .clone()
            .playable(&machine)
            .or_else(|| self.play_target(&item.rating_key).cloned())
            .or_else(|| {
                let mut started = self.recent()?.items.iter();
                started.find(|i| i.key() == item.rating_key).cloned()
            });
        match playable {
            Some(item) => self.play(item),
            None => self.open_metadata(item),
        }
    }

    fn play_channel(&mut self, key: &str) {
        let channel = self
            .shelves
            .iter()
            .flat_map(|s| &s.items)
            .find(|item| item.media_kind() == MediaKind::LiveTv && item.key() == key)
            .cloned();
        if let Some(channel) = channel {
            self.play(channel);
        }
    }

    pub(crate) fn tune(&mut self, channel: &str) {
        if self.tuning.is_some() {
            return;
        }
        // A room keeps playing its own title and refuses at once.
        self.tuning = self.room.room_id.is_empty().then(|| channel.to_owned());
        self.play_channel(channel);
    }

    /// Whether a title could join what is playing: the same kind of media, playing on its own.
    pub(crate) fn can_queue(&self, item: &Metadata) -> bool {
        let playing = self.player.as_ref().map(|(_, tel)| tel.media_kind);
        let group = |kind| matches!(kind, MediaKind::Movie | MediaKind::Tv);
        self.room.room_id.is_empty()
            && !self.is_offline()
            && self.play_target(&item.rating_key).is_some_and(|target| {
                playing.is_some_and(|kind| {
                    let kinds = (kind, target.media_kind());
                    group(kinds.0) && group(kinds.1)
                        || kinds == (MediaKind::Music, MediaKind::Music)
                })
            })
    }

    pub(crate) fn queue(&mut self, key: &str, end: QueueEnd) {
        self.panel = Panel::Closed;
        if let Some(target) = self.play_target(key).cloned() {
            self.send(Command::Queue(Box::new(target), end));
        }
    }

    /// Opens a title's menu, reading the title so its actions know what they act on.
    pub(crate) fn open_item_menu(&mut self, anchor: String, item: Metadata) {
        self.load_item(&item);
        self.panel = Panel::Menu(Menu::Item {
            anchor,
            item: Box::new(item),
        });
    }

    pub(super) fn is_on_live_tv(&self) -> bool {
        self.pages.is_empty()
            && self.screen == Screen::Library(LibraryTab::Catalog)
            && self.active_kind == MediaKind::LiveTv
    }

    /// Reads the guide again when it opens, and every few minutes while it stays open.
    pub(super) fn refresh_guide(&mut self) {
        const MAX_AGE: std::time::Duration = std::time::Duration::from_secs(300);
        // A channel left on outlasts the listings it was opened with.
        if (self.is_on_live_tv() || self.is_playing_live())
            && self
                .guide_read
                .as_ref()
                .is_none_or(|(_, at)| at.elapsed() >= MAX_AGE)
        {
            self.read_guide();
        }
    }

    pub(super) fn read_guide(&mut self) {
        let request = Arc::new(());
        self.send_online(Command::Guide(Arc::downgrade(&request)));
        self.guide_read = Some((request, std::time::Instant::now()));
    }

    /// Whether the guide is on its way.
    pub(crate) fn is_reading_guide(&self) -> bool {
        self.is_online()
            && self
                .guide_read
                .as_ref()
                .is_some_and(|(request, _)| Arc::weak_count(request) > 0)
    }

    pub(crate) fn reload_guide(&mut self) {
        self.guide_read = None;
        self.refresh_guide();
    }

    pub(super) fn guide_arrived(&mut self, live: crate::net::Result<crate::catalog::LiveTv>) {
        match live {
            Ok(live) => {
                self.live_unread = false;
                let now = crate::net::now_ms();
                let hour = now - now % 3_600_000;
                let known = std::mem::take(&mut self.guide);
                self.guide = refreshed(known, live.guide, hour, now);
                if let Some(shelf) = self
                    .shelves
                    .iter_mut()
                    .find(|s| s.kind == MediaKind::LiveTv)
                {
                    // Channels in a library section are listed once, ahead of the tuner's own.
                    for channel in live.channels {
                        if !shelf.items.iter().any(|known| known.key() == channel.key()) {
                            shelf.items.push(channel);
                        }
                    }
                }
                let guide = self.guide.clone();
                self.send_online(Command::Tuners(live.parts, live.tuners, guide));
            }
            Err(error) if error.is_lost() => self.live_unread = self.guide.is_empty(),
            Err(error) => self.status = error.to_string(),
        }
    }

    pub(super) fn page_update(&mut self, update: Update) {
        match update {
            Update::Item(request, key, page) if request.upgrade().is_some() => {
                self.item_arrived(&key, page);
                self.together_arrived(&key);
                self.play_what_came();
            }
            Update::Songs(request, songs) if request.upgrade().is_some() => {
                // Let go first: they are here, so nothing is on its way.
                drop(request);
                self.songs_arrived(songs)
            }
            Update::List(request, page) if request.upgrade().is_some() => {
                self.list_arrived(&request, page);
                self.play_what_came();
            }
            Update::Person(request, found) if request.upgrade().is_some() => {
                self.person_arrived(&request, found)
            }
            Update::Guide(request, live) if request.upgrade().is_some() => self.guide_arrived(live),
            _ => {}
        }
    }
}

/// The playlist item to move, and the one it should follow, to land in the gap above row `gap`.
fn playlist_move(items: &[Metadata], index: usize, gap: usize) -> Option<(String, Option<String>)> {
    let id = |i: usize| items.get(i)?.playlist_item_id.clone();
    let moved = id(index)?;
    // The gaps on its two sides are where it is.
    if gap == index || gap == index + 1 {
        return None;
    }
    match gap.checked_sub(1) {
        Some(above) => Some((moved, Some(id(above)?))),
        None => Some((moved, None)),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_playlist_row_follows_the_one_above_its_gap() {
        let items: Vec<Metadata> = ["a", "b", "c"]
            .into_iter()
            .map(|id| {
                let mut item = Metadata::named(Kind::Movie, id, id);
                item.playlist_item_id = Some(id.into());
                item
            })
            .collect();
        let to = |index, gap| playlist_move(&items, index, gap);
        let pair = |id: &str, after: Option<&str>| Some((id.to_owned(), after.map(Into::into)));
        assert_eq!(to(1, 0), pair("b", None));
        assert_eq!(to(2, 1), pair("c", Some("a")));
        assert_eq!(to(0, 2), pair("a", Some("b")));
        assert_eq!(to(0, 3), pair("a", Some("c")));
        for stays in [(0, 0), (0, 1), (2, 2), (2, 3), (2, 4)] {
            assert_eq!(to(stays.0, stays.1), None);
        }
    }

    #[test]
    fn a_listing_keeps_its_titles_when_a_later_page_fails() {
        let title = || Metadata::named(Kind::Movie, "1", "One");
        let mut list = Listing::default();
        assert!(!list.is_empty());
        list.extend(Ok(Titles {
            start: 0,
            items: vec![title()],
            sent: 1,
            total: 200,
        }));
        assert_eq!((list.items.len(), list.total), (1, 200));
        list.extend(Err(crate::net::Error::Media));
        assert_eq!(list.items.len(), 1);
        assert!(matches!(list.load, Load::Failed(_)));
        assert!(Listing::ready(vec![]).is_empty());
    }
}
