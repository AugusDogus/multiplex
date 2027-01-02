//! How far every page is scrolled, so that Back leads to exactly where the viewer was.
use super::{DesktopState, LibraryPivot, LibraryTab, Page, Screen};
use rune::Tx;
use std::collections::HashMap;

/// The views that scroll a page.
pub(crate) const HOME: &str = "multiplex-shelves";
pub(crate) const PAGE: &str = "page-scroll";

/// How far down a grid its posters are asked for, in windows from the top of the one on screen.
const SCREENS_AHEAD: f32 = 4.0;

/// How far one page is scrolled down, and the rows on it to the side.
#[derive(Default)]
struct Spot {
    down: f32,
    rows: HashMap<String, f32>,
}

#[derive(Default)]
pub(super) struct Spots {
    /// By the name of the place.
    known: HashMap<String, Spot>,
    /// The row of a grid, and how long that was, when posters were last asked for ahead.
    fetched: (usize, usize),
    /// The place that was on screen last.
    last: String,
    /// Whether the next place is one that was left for another.
    returns: bool,
}

impl DesktopState {
    /// What the page on screen is called, apart from every other that can lie under or over it.
    fn place_name(&self) -> String {
        let (depth, screen) = (self.pages.len(), self.screen);
        let name = match self.pages.last() {
            Some(Page::Item(key)) => format!("item/{key}"),
            Some(Page::Titles { title, .. }) => format!("titles/{title}"),
            Some(Page::Playlist { playlist, .. }) => format!("playlist/{}", playlist.rating_key),
            Some(Page::Person { name, .. }) => format!("person/{name}"),
            Some(Page::Watchlist) => "watchlist".into(),
            None if screen == Screen::Library(LibraryTab::Catalog) => return self.library_name(),
            None => format!("{screen:?}"),
        };
        format!("{depth}/{name}")
    }

    fn library_name(&self) -> String {
        format!("0/library/{}/{:?}", self.selection.0, self.library_pivot)
    }

    /// Has the grid of the open library start at its top, also when it is come back to.
    pub(super) fn forget_library_spot(&mut self) {
        let name = self.library_name();
        self.spots.known.remove(&name);
    }

    /// Notes how far the page on screen is scrolled.
    pub(crate) fn page_scrolled(&mut self, down: f32) {
        let place = self.place_name();
        self.spots.known.entry(place).or_default().down = down;
        self.fetch_ahead(down);
    }

    /// Asks for the posters of a grid that the viewer comes to next, so that they are there by then.
    fn fetch_ahead(&mut self, down: f32) {
        let items = match (self.pages.last(), self.screen) {
            (Some(Page::Titles { list, .. }), _) => &list.items,
            (None, Screen::Library(LibraryTab::Catalog))
                if self.library_pivot == LibraryPivot::Library =>
            {
                &self.library.grid.items
            }
            _ => return,
        };
        let (pitch, across) = (self.grid_pitch.get(), self.grid_columns.get());
        if pitch <= 0.0 {
            return;
        }
        let row = (down / pitch).floor().max(0.0) as usize;
        let at = (row, items.len());
        if std::mem::replace(&mut self.spots.fetched, at) == at {
            return;
        }
        let rows = (self.window_height.get() * SCREENS_AHEAD / pitch).ceil() as usize;
        for item in items.iter().skip(row * across).take(rows * across) {
            // To look whether it is here asks for it.
            self.art.is_settled(item);
        }
    }

    /// Notes how far a row on it is.
    pub(super) fn row_scrolled(&mut self, row: &str, side: f32) {
        let place = self.place_name();
        let spot = self.spots.known.entry(place).or_default();
        spot.rows.insert(row.to_owned(), side);
    }

    /// Has the page that shows next stand where the viewer left it.
    pub(super) fn returns(&mut self) {
        self.spots.returns = true;
    }

    /// Has a page that just opened start at its top, or where the viewer left it.
    pub(crate) fn follow_place(&mut self, tx: &mut Tx) {
        let place = self.place_name();
        let returns = std::mem::take(&mut self.spots.returns);
        if place == self.spots.last {
            return;
        }
        if !returns {
            self.spots.known.remove(&place);
        }
        if let Some(spot) = self.spots.known.get(&place) {
            for (row, side) in spot.rows.iter().filter(|(_, side)| **side > 0.0) {
                tx.scroll_to_instant(row.clone(), *side, 0.0);
            }
        }
        let down = self.spots.known.get(&place).map_or(0.0, |spot| spot.down);
        let view = if place == format!("0/{:?}", Screen::Home) {
            HOME
        } else {
            PAGE
        };
        tx.scroll_to_instant(view, 0.0, down);
        self.spots.last = place;
        self.spots.fetched = (usize::MAX, 0);
    }
}
