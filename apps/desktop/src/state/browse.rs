//! Home rows and the library being browsed: its views, grid query and filter values.
use std::{
    collections::HashMap,
    sync::Arc,
    time::{Duration, Instant},
};

use mpx_core_rs::{LibraryFilter, LibraryMeta, LibraryQuery, LibrarySort, LibraryType};
use mpx_protocol::{MediaItem, MediaKind};
use rune::Tx;

use super::spot::PAGE;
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
    /// Index in the server's own Home hubs.
    Hub(usize),
    /// A demo shelf, which stands in for the server's hubs.
    Shelf(usize),
}

/// What a menu of the library's toolbar changes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Choice {
    Type,
    Filter,
    Sort,
}

/// The grid that was asked for while another one shows.
struct NextGrid {
    list: Listing,
    choice: Choice,
    /// When its first titles came. Their pictures have a moment to come too.
    came: Option<Instant>,
}

/// Tiles whose pictures the last grid waits for, and for how long at most.
const FIRST_PICTURES: usize = 14;
const PICTURE_GRACE: Duration = Duration::from_millis(600);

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
    next: Option<NextGrid>,
    /// Values of each filter asked for, by the filter's path.
    values: HashMap<String, Option<Vec<FilterValue>>>,
    /// Why a view's list could not be read. The list itself stays `None`.
    failures: HashMap<LibraryPivot, String>,
}

impl LibraryView {
    /// The menu whose choice is on its way, while the last grid still shows.
    pub fn waits_for(&self) -> Option<Choice> {
        self.next.as_ref().map(|next| next.choice)
    }

    /// The request whose titles are on their way.
    #[cfg(test)]
    pub(super) fn grid_request(&self) -> std::sync::Weak<()> {
        let next = self.next.as_ref().map(|next| &next.list);
        Arc::downgrade(&next.unwrap_or(&self.grid).request)
    }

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
    /// Home, top to bottom as on Web: rooms to join, Continue Watching, then the server's own hubs.
    /// Empty rows are left out. What arrived while Home shows is where it moves nothing.
    pub fn home_rows(&self) -> Vec<HomeRow> {
        let mut rows = self.home_rows_due();
        let place = |row: &HomeRow| {
            let id = self.home_row_id(*row);
            self.home_order.iter().position(|known| *known == id)
        };
        rows.sort_by_key(|row| place(row).unwrap_or(usize::MAX));
        rows
    }

    /// What a row is called for as long as Home is on screen.
    fn home_row_id(&self, row: HomeRow) -> String {
        match row {
            HomeRow::WatchTogether => "rooms".into(),
            HomeRow::ContinueWatching => "recent".into(),
            HomeRow::Hub(index) => self.hubs[index].id(),
            HomeRow::Shelf(index) => self.shelves[index].shelf_id.clone(),
        }
    }

    /// Whether the viewer looks at Home, or comes back to it from the page or player over it.
    fn is_home_seen(&self) -> bool {
        self.screen == Screen::Home && self.sign_in.is_none()
    }

    /// How many rows of Home begin above the bottom of the window.
    fn home_rows_seen(&self) -> usize {
        let bottom = self.home_scroll.get() + self.window_height.get();
        (bottom / crate::view::HOME_ROW_H).ceil() as usize
    }

    /// Takes in the server's rows of Home. One that it has no more stays as it was for as long as the
    /// viewer sees it, so that nothing under it moves.
    pub(super) fn take_hubs(&mut self, hubs: Vec<Hub>) {
        let before = std::mem::replace(&mut self.hubs, hubs);
        self.hubs_gone.clear();
        if !self.is_home_seen() {
            return;
        }
        let seen = &self.home_order[..self.home_rows_seen().min(self.home_order.len())];
        for hub in before {
            let id = hub.id();
            if seen.contains(&id) && !self.hubs.iter().any(|known| known.id() == id) {
                self.hubs_gone.push(id);
                self.hubs.push(hub);
            }
        }
    }

    /// Lets go of the rows that only stood for who was looking at them.
    pub(super) fn drop_gone_hubs(&mut self) {
        let gone = std::mem::take(&mut self.hubs_gone);
        self.hubs.retain(|hub| !gone.contains(&hub.id()));
    }

    /// Notes how the rows of Home stand. While the viewer looks at it, a row that is new goes under
    /// those they see, and has its own place the next time.
    pub(super) fn settle_home(&mut self) {
        if !self.is_home_seen() {
            self.home_order.clear();
        }
        let due = self.home_rows_due().into_iter();
        let due: Vec<_> = due.map(|row| self.home_row_id(row)).collect();
        if self.home_order.is_empty() {
            self.home_order = due;
            return;
        }
        let mut order = std::mem::take(&mut self.home_order);
        order.truncate(self.home_rows_seen());
        order.retain(|id| due.contains(id));
        order.extend(
            due.into_iter()
                .filter(|id| !order.contains(id))
                .collect::<Vec<_>>(),
        );
        self.home_order = order;
    }

    fn home_rows_due(&self) -> Vec<HomeRow> {
        let mut rows = vec![];
        // Rooms end by themselves. Their row stays for as long as the viewer may be looking at it.
        let had_rooms = self.home_order.iter().any(|id| id == "rooms");
        if !self.rooms().is_empty() || (had_rooms && self.is_live()) {
            rows.push(HomeRow::WatchTogether);
        }
        if self.recent().is_some_and(|shelf| !shelf.items.is_empty()) {
            rows.push(HomeRow::ContinueWatching);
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
        self.put_library_aside();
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
        if let Some(before) = self.libraries_before.remove(&source.directory_id) {
            self.library = LibraryView {
                index: Some(index),
                ..before
            };
            return self.reload_library();
        }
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

    /// Keeps the open library as it is read, for when the viewer comes back to it. What was chosen in
    /// its menus is not kept.
    pub(super) fn put_library_aside(&mut self) {
        let view = std::mem::replace(&mut self.library, LibraryView::empty());
        let is_plain = view.next.is_none()
            && view.grid.load == Load::Ready
            && view.query.is_some()
            && view.query == view.meta.default_query();
        let source = view.index.and_then(|index| self.section(index));
        if let Some(key) = source.map(|source| source.directory_id.clone())
            && is_plain
        {
            let view = LibraryView {
                request: Arc::default(),
                ..view
            };
            self.libraries_before.insert(key, view);
        }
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
        self.library.next = None;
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
        let grid = match &mut self.library.next {
            Some(next) => &mut next.list,
            None => &mut self.library.grid,
        };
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
            LibraryPivot::Library => !view.grid.is_whole || view.next.is_some(),
            LibraryPivot::Collections => view.collections.is_none(),
            LibraryPivot::Playlists => view.playlists.is_none(),
            LibraryPivot::Categories => view.categories.is_none(),
        }
    }

    /// Applies a change to the grid's query, then reads the grid it asks for. The one on screen stays
    /// until that is here.
    fn requery(&mut self, choice: Choice, change: impl FnOnce(&mut LibraryQuery)) {
        self.panel = Panel::Closed;
        let Some(query) = &mut self.library.query else {
            return;
        };
        change(query);
        if self.library.grid.load != Load::Ready {
            return self.load_grid();
        }
        self.library.next = Some(NextGrid {
            list: Listing::default(),
            choice,
            came: None,
        });
        // The one on screen is not wanted to its end any more.
        self.library.grid.request = Arc::new(());
        self.request_grid();
    }

    /// Shows the grid that was asked for, once its first titles and their pictures are here. Returns
    /// whether it did.
    pub(super) fn settle_grid(&mut self, now: Instant) -> bool {
        let Some(next) = &mut self.library.next else {
            return false;
        };
        if next.list.items.is_empty() && !next.list.is_settled() {
            return false;
        }
        let came = *next.came.get_or_insert(now);
        let first = next.list.items.iter().take(FIRST_PICTURES);
        // All of them are asked for.
        let missing = first.filter(|item| !self.art.is_settled(item)).count();
        if missing > 0 && now.saturating_duration_since(came) < PICTURE_GRACE {
            return false;
        }
        if let Some(next) = self.library.next.take() {
            self.library.grid = next.list;
            self.is_grid_new = true;
        }
        true
    }

    /// Has a grid that is new start at its top, and looks again at one whose pictures are waited for.
    pub(crate) fn follow_grid(&mut self, tx: &mut Tx) {
        if std::mem::take(&mut self.is_grid_new) {
            self.forget_library_spot();
            // A title may have been opened from the last one meanwhile.
            if self.pages.is_empty() {
                tx.scroll_to_instant(PAGE, 0.0, 0.0);
            }
        }
        let next = self.library.next.as_ref();
        if let Some(came) = next.and_then(|next| next.came) {
            tx.wake_after(PICTURE_GRACE.saturating_sub(came.elapsed()));
        }
    }

    pub(crate) fn choose_type(&mut self, number: u32) {
        // Sorts and filters differ per type, so a new type starts from its own defaults.
        let query = LibraryQuery::new(number, self.library.meta.grid(number));
        self.requery(Choice::Type, |current| *current = query);
    }

    pub(crate) fn choose_sort(&mut self, sort: &LibrarySort) {
        self.requery(Choice::Sort, |query| query.choose_sort(sort));
    }

    pub(crate) fn toggle_filter(&mut self, filter: &str, value: &str) {
        self.requery(Choice::Filter, |query| query.toggle_filter(filter, value));
    }

    pub(crate) fn clear_filters(&mut self) {
        self.requery(Choice::Filter, LibraryQuery::clear_filters);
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
        if let Some(query) = &mut self.library.query {
            query.filter_by_category(category.filters());
            self.load_grid();
        }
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
                let next = self.library.next.as_mut().map(|next| &mut next.list);
                let next = next.filter(|next| Arc::as_ptr(&next.request) == request.as_ptr());
                next.unwrap_or(&mut self.library.grid).extend(page);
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
                        Ok(hubs) => self.take_hubs(hubs),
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
            .chain(
                self.library
                    .next
                    .iter_mut()
                    .flat_map(|next| &mut next.list.items),
            )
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
