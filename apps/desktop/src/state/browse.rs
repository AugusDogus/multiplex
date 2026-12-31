//! Home rows and the library being browsed: its views, grid query and filter values.
use std::{collections::HashMap, sync::Arc};

use mpx_core_rs::{LibraryFilter, LibraryMeta, LibraryQuery, LibrarySort, LibraryType};
use mpx_protocol::{MediaItem, MediaKind};

use super::{DesktopState, LibraryPivot, LibraryTab, Listing, Load, Menu, Page, Panel, Screen};
use crate::{
    catalog::{Category, Collection, FilterValue, Hub, Playlist},
    live::{Command, Look, SectionContent, Update},
    metadata::Metadata,
};

/// One horizontal row of Home, top to bottom.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum HomeRow {
    WatchTogether,
    ContinueWatching,
    Watchlist,
    /// Index in the server's own Home hubs.
    Hub(usize),
    /// A demo shelf, which stands in for the server's hubs.
    Shelf(usize),
}

/// The library being browsed. `None` lists are still loading.
#[derive(Default)]
pub struct LibraryView {
    pub(super) index: Option<usize>,
    pub(super) request: Arc<()>,
    pub hubs: Option<Vec<Hub>>,
    pub collections: Option<Vec<Collection>>,
    pub playlists: Option<Vec<Playlist>>,
    pub categories: Option<Vec<Category>>,
    pub meta: LibraryMeta,
    /// `None` until the server says what the library holds.
    pub query: Option<LibraryQuery>,
    pub grid: Listing,
    /// Values of each filter asked for, by the filter's path.
    values: HashMap<String, Option<Vec<FilterValue>>>,
    /// Why a view's list could not be read. The list itself stays `None`.
    failures: HashMap<LibraryPivot, String>,
}

impl LibraryView {
    /// Why this view of the library has nothing to show, when that is not because it is empty.
    pub fn failure(&self, pivot: LibraryPivot) -> Option<&str> {
        match (&self.grid.load, pivot) {
            (Load::Failed(why), LibraryPivot::Library) if self.grid.items.is_empty() => Some(why),
            _ => self.failures.get(&pivot).map(String::as_str),
        }
    }

    /// Whether any view of the library could not be read.
    pub(super) fn has_failures(&self) -> bool {
        !self.failures.is_empty() || matches!(self.grid.load, Load::Failed(_))
    }

    /// A library the server keeps no extras for, such as Live TV from a tuner.
    pub(super) fn empty() -> Self {
        Self {
            hubs: Some(vec![]),
            collections: Some(vec![]),
            playlists: Some(vec![]),
            categories: Some(vec![]),
            grid: Listing::ready(vec![]),
            ..Default::default()
        }
    }

    /// The type of title the grid shows.
    pub fn active_type(&self) -> Option<&LibraryType> {
        self.meta.grid(self.query.as_ref()?.number())
    }

    /// A filter's values, or `None` while they load.
    pub fn values(&self, filter: &LibraryFilter) -> Option<&[FilterValue]> {
        self.values.get(&filter.key)?.as_deref()
    }

    pub fn active_sort(&self) -> Option<&LibrarySort> {
        let query = self.query.as_ref()?;
        self.active_type()?.sorts.iter().find(|s| query.sorts_by(s))
    }
}

/// Fills a view's list. One that was read before stays when it cannot be read again.
fn read<T>(
    slot: &mut Option<Vec<T>>,
    result: crate::net::Result<Vec<T>>,
) -> Option<crate::net::Error> {
    match result {
        Ok(list) => {
            *slot = Some(list);
            None
        }
        Err(error) => slot.is_none().then_some(error),
    }
}

/// Fills a list with what the server sent. A failure leaves it empty, not loading.
fn settle<T>(
    slot: &mut Option<Vec<T>>,
    result: crate::net::Result<Vec<T>>,
) -> Option<crate::net::Error> {
    let (list, error) = match result {
        Ok(list) => (list, None),
        Err(error) => (vec![], Some(error)),
    };
    *slot = Some(list);
    error
}

pub(super) fn hubs_unread(why: &str) -> String {
    format!("The rows of Home could not be read. {why} Open Home to try again.")
}

impl DesktopState {
    /// Home, top to bottom as on Web: rooms to join, Continue Watching, Watchlist, then the
    /// server's own hubs. Empty rows are left out.
    pub fn home_rows(&self) -> Vec<HomeRow> {
        let mut rows = vec![];
        if !self.rooms().is_empty() {
            rows.push(HomeRow::WatchTogether);
        }
        if self.recent().is_some_and(|shelf| !shelf.items.is_empty()) {
            rows.push(HomeRow::ContinueWatching);
        }
        if !self.watchlist.is_empty() {
            rows.push(HomeRow::Watchlist);
        }
        rows.extend((0..self.hubs.len()).map(HomeRow::Hub));
        if !self.is_live() {
            let demo = (0..self.shelves.len()).filter(|&i| !self.shelves[i].items.is_empty());
            rows.extend(demo.map(HomeRow::Shelf));
        }
        rows
    }

    pub(crate) fn recent(&self) -> Option<&mpx_protocol::LibraryShelf> {
        self.shelves.iter().find(|s| s.shelf_id == "recent")
    }

    /// Titles in one Home row. Rooms are not titles, so theirs is empty.
    pub fn row_items(&self, row: HomeRow) -> Vec<Metadata> {
        let titles = |items: &[MediaItem]| items.iter().map(Metadata::from).collect();
        match row {
            HomeRow::WatchTogether => vec![],
            HomeRow::ContinueWatching => self.recent().map_or(vec![], |s| titles(&s.items)),
            HomeRow::Watchlist => self
                .watchlist
                .iter()
                .map(|entry| {
                    self.watchlist_metadata(entry)
                        .unwrap_or_else(|| entry.into())
                })
                .collect(),
            HomeRow::Hub(index) => self.hubs[index].items.clone(),
            HomeRow::Shelf(index) => titles(&self.shelves[index].items),
        }
    }

    pub(super) fn load_hubs(&mut self) {
        self.hubs_request = Arc::new(());
        let look = if self.hubs.is_empty() {
            Look::First
        } else {
            Look::Again
        };
        let request = Arc::downgrade(&self.hubs_request);
        self.send_online(Command::HomeHubs(request, look));
    }

    /// Reads the open library again, starting from what the server calls its default.
    pub(super) fn load_library(&mut self) {
        self.library = LibraryView::empty();
        if self.screen != Screen::Library(LibraryTab::Catalog) {
            return;
        }
        let index = self.selection.0;
        if !self.is_online() {
            self.library.index = Some(index);
            self.library.grid = Listing::ready(self.shelf_titles(index));
            return;
        }
        let Some(source) = self.section(index).cloned() else {
            return;
        };
        self.library = LibraryView {
            index: Some(index),
            ..Default::default()
        };
        self.send_online(Command::Section(
            source,
            self.shelves[index].kind,
            Arc::downgrade(&self.library.request),
            Look::First,
        ));
        self.load_grid();
    }

    /// Reads the hubs, collections and playlists again, leaving the grid as the viewer set it.
    pub(super) fn reload_section(&mut self) {
        let Some(index) = self.library.index else {
            return;
        };
        if let Some(source) = self.section(index).cloned() {
            self.send_online(Command::Section(
                source,
                self.shelves[index].kind,
                Arc::downgrade(&self.library.request),
                Look::Again,
            ));
        }
    }

    /// Asks again for what the open library could not show.
    pub(crate) fn retry_library(&mut self) {
        self.library.failures.clear();
        self.reload_section();
        if matches!(self.library.grid.load, Load::Failed(_)) {
            self.load_grid();
        }
    }

    /// Titles the catalog already holds for a library.
    fn shelf_titles(&self, index: usize) -> Vec<Metadata> {
        let shows = self.shelf_shows(index);
        if shows.is_empty() {
            self.shelves
                .get(index)
                .map_or(vec![], |s| s.items.iter().map(Metadata::from).collect())
        } else {
            shows.iter().map(Metadata::from).collect()
        }
    }

    fn load_grid(&mut self) {
        self.library.grid = Listing::default();
        self.request_grid();
    }

    fn request_grid(&mut self) {
        let Some(source) = self
            .library
            .index
            .and_then(|index| self.section(index))
            .cloned()
        else {
            return;
        };
        let grid = &mut self.library.grid;
        grid.request = Arc::new(());
        let (request, held) = (Arc::downgrade(&grid.request), grid.sent);
        let query = self.library.query.clone();
        self.send_online(Command::Grid(request, source, query, held));
    }

    /// Reads the open library again. What is listed stays until that is here.
    pub(super) fn reload_library(&mut self) {
        self.library.failures.clear();
        if self.library.grid.items.is_empty() {
            self.library.grid.load = Load::Loading;
        }
        self.reload_section();
        self.request_grid();
    }

    /// Whether the view of the library on screen has nothing to show yet, or no more.
    pub(super) fn library_lacks(&self) -> bool {
        let view = &self.library;
        match self.library_pivot {
            LibraryPivot::Recommended => view.hubs.is_none(),
            LibraryPivot::Library => !view.grid.is_whole,
            LibraryPivot::Collections => view.collections.is_none(),
            LibraryPivot::Playlists => view.playlists.is_none(),
            LibraryPivot::Categories => view.categories.is_none(),
        }
    }

    /// Applies a change to the grid's query, then reads the grid it asks for.
    fn requery(&mut self, change: impl FnOnce(&mut LibraryQuery)) {
        self.panel = Panel::Closed;
        if let Some(query) = &mut self.library.query {
            change(query);
            self.load_grid();
        }
    }

    pub(crate) fn choose_type(&mut self, number: u32) {
        // Sorts and filters differ per type, so a new type starts from its own defaults.
        let query = LibraryQuery::new(number, self.library.meta.grid(number));
        self.requery(|current| *current = query);
    }

    pub(crate) fn choose_sort(&mut self, sort: &LibrarySort) {
        self.requery(|query| query.choose_sort(sort));
    }

    pub(crate) fn toggle_filter(&mut self, filter: &str, value: &str) {
        self.requery(|query| query.toggle_filter(filter, value));
    }

    pub(crate) fn clear_filters(&mut self) {
        self.requery(LibraryQuery::clear_filters);
    }

    /// Opens the filter menu and starts reading every list in it, so a submenu is ready to open.
    pub(crate) fn open_filter_menu(&mut self) {
        self.panel = Panel::Menu(Menu::Filter(None));
        let keys: Vec<String> = self
            .library
            .active_type()
            .into_iter()
            .flat_map(LibraryType::lists)
            .map(|filter| filter.key.clone())
            .filter(|key| !self.library.values.contains_key(key))
            .collect();
        for key in keys {
            self.library.values.insert(key.clone(), None);
            let request = Arc::downgrade(&self.library.request);
            self.send_online(Command::FilterValues(request, key));
        }
    }

    /// Shows a category's titles in the library's own grid.
    pub(crate) fn open_category(&mut self, category: &Category) {
        self.library_pivot = LibraryPivot::Library;
        self.requery(|query| query.filter_by_category(category.filters()));
    }

    pub(super) fn library_update(&mut self, update: Update) {
        let error = match update {
            Update::Section(request, content) if request.upgrade().is_some() => {
                let view = &mut self.library;
                let (pivot, error) = match content {
                    SectionContent::Hubs(result) => {
                        (LibraryPivot::Recommended, read(&mut view.hubs, result))
                    }
                    SectionContent::Collections(result) => (
                        LibraryPivot::Collections,
                        read(&mut view.collections, result),
                    ),
                    SectionContent::Playlists(result) => {
                        (LibraryPivot::Playlists, read(&mut view.playlists, result))
                    }
                    SectionContent::Categories(result) => {
                        (LibraryPivot::Categories, read(&mut view.categories, result))
                    }
                };
                // The view says so itself, with a way to try again.
                match error {
                    Some(error) => view.failures.insert(pivot, error.to_string()),
                    None => view.failures.remove(&pivot),
                };
                None
            }
            Update::Meta(request, meta) if request.upgrade().is_some() => {
                self.library.query = meta.default_query();
                self.library.meta = meta;
                None
            }
            Update::Grid(request, page) if request.upgrade().is_some() => {
                self.library.grid.extend(page);
                None
            }
            Update::FilterValues(request, key, values) if request.upgrade().is_some() => {
                // The menu asks again when it is opened next.
                if values.as_ref().is_err_and(crate::net::Error::is_lost) {
                    self.library.values.remove(&key);
                    return;
                }
                settle(self.library.values.entry(key).or_default(), values)
            }
            Update::HomeHubs(request, hubs) => {
                if request.upgrade().is_some() {
                    match hubs {
                        Ok(hubs) => self.hubs = hubs,
                        // The rows that were read before stay.
                        Err(error) if self.hubs.is_empty() && !error.is_lost() => {
                            self.status = hubs_unread(&error.to_string());
                        }
                        Err(_) => {}
                    }
                }
                None
            }
            _ => None,
        };
        if let Some(error) = error {
            self.status = error.to_string();
        }
    }

    /// How many titles the open library's grid holds, or `None` while it is being read.
    pub fn library_count(&self) -> Option<usize> {
        let grid = &self.library.grid;
        (grid.load != Load::Loading).then_some(grid.total)
    }

    /// Records a mark or resume point on every copy of a title that is on screen.
    pub(super) fn each_copy(&mut self, key: &str, change: impl Fn(&mut Metadata)) {
        let pages = self
            .pages
            .iter_mut()
            .flat_map(|page| -> Vec<&mut Metadata> {
                match page {
                    Page::Titles { list, .. } | Page::Playlist { list, .. } => {
                        list.items.iter_mut().collect()
                    }
                    Page::Person { found, .. } => found
                        .movies
                        .iter_mut()
                        .chain(&mut found.shows)
                        .chain(&mut found.episodes)
                        .collect(),
                    Page::Item(_) | Page::Watchlist => vec![],
                }
            });
        let views = self.item_views.values_mut().flat_map(|view| {
            std::iter::once(&mut view.page.item).chain(view.page.children.iter_mut())
        });
        self.hubs
            .iter_mut()
            .chain(self.library.hubs.iter_mut().flatten())
            .flat_map(|hub| &mut hub.items)
            .chain(&mut self.library.grid.items)
            .chain(self.watchlist_titles.values_mut())
            .chain(pages)
            .chain(views)
            .filter(|item| item.rating_key == key)
            .for_each(change);
    }

    /// Index of the library on screen, for the sidebar's highlight.
    pub(crate) fn open_library_index(&self) -> Option<usize> {
        (self.screen == Screen::Library(LibraryTab::Catalog) && self.pages.is_empty())
            .then_some(self.selection.0)
    }

    pub(crate) fn is_guide(&self) -> bool {
        self.shelves
            .get(self.selection.0)
            .is_some_and(|shelf| shelf.kind == MediaKind::LiveTv)
    }
}
