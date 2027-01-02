//! The keyboard: focus, and moving it through rows, grids and the transport.
use super::{
    DesktopState, HomeRow, LibraryPivot, LibraryTab, Menu, Page, Panel, PlayerPane, SKIP_MS,
    Screen, SignIn, TransportControl, media_item_duration_ms, media_item_title,
};
use crate::{live::Command, metadata::Metadata, playback::PlaybackBackend};
use mpx_protocol::MediaItem;
use rune::{Key, TextEdit};

/// Discriminated focus target across Multiplex desktop regions.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FocusTarget {
    HeroCta,
    ShelfTile { shelf_idx: usize, tile_idx: usize },
    Transport(TransportControl),
}

/// The tiles arrow keys move through.
#[derive(Debug, PartialEq, Eq)]
enum TileRows {
    /// Length of each row, top to bottom.
    Rows(Vec<usize>),
    /// Length of a list that wraps.
    Grid(usize),
}

impl TileRows {
    /// The tile a key leads to, or `None` when there are no tiles. The first key lands on the
    /// first tile, and keys stop at the edges.
    pub(super) fn step(
        &self,
        current: Option<(usize, usize)>,
        key: &Key,
        columns: usize,
    ) -> Option<(usize, usize)> {
        let (row, index) = match (self, current) {
            (Self::Grid(0), _) => return None,
            (Self::Grid(len), Some((_, i))) if i < *len => (0, i),
            (Self::Rows(rows), Some((r, i))) if rows.get(r).is_some_and(|len| i < *len) => (r, i),
            (Self::Grid(_), _) => return Some((0, 0)),
            (Self::Rows(rows), _) => return rows.iter().position(|len| *len > 0).map(|r| (r, 0)),
        };
        Some(match self {
            Self::Grid(len) => {
                let next = match key {
                    Key::Left => index.saturating_sub(1),
                    Key::Right => index + 1,
                    Key::Up => index.checked_sub(columns).unwrap_or(index),
                    _ if index + columns < *len => index + columns,
                    // The last row can be shorter than the one above it.
                    _ if index / columns < (len - 1) / columns => len - 1,
                    _ => index,
                };
                (0, next.min(len - 1))
            }
            Self::Rows(rows) => {
                let filled = |r: &usize| rows[*r] > 0;
                let row = match key {
                    Key::Up => (0..row).rev().find(filled).unwrap_or(row),
                    Key::Down => (row + 1..rows.len()).find(filled).unwrap_or(row),
                    _ => row,
                };
                let index = match key {
                    Key::Left => index.saturating_sub(1),
                    Key::Right => index + 1,
                    _ => index,
                };
                (row, index.min(rows[row] - 1))
            }
        })
    }
}

impl DesktopState {
    fn live_key(&mut self, key: &Key) -> bool {
        if let Some(sign_in) = &self.sign_in
            && !self.is_arriving()
            && self.player.is_none()
            && matches!(self.panel, Panel::Closed)
        {
            match key {
                Key::Enter if matches!(sign_in, SignIn::Welcome | SignIn::Expired) => {
                    self.begin_sign_in()
                }
                Key::Enter if matches!(sign_in, SignIn::Reaching(_)) => self.try_again(),
                Key::Text(t) if t.eq_ignore_ascii_case("d") && !self.downloads.rows.is_empty() => {
                    self.panel = Panel::Downloads
                }
                _ => {}
            }
            return true;
        }
        if !matches!(self.panel, Panel::Closed) {
            return self.panel_key(key);
        }
        if self.screen == Screen::Rooms && !self.in_room() && self.player.is_none() {
            let last = self.rooms().len().saturating_sub(1);
            match key {
                Key::Up => {
                    self.invitation_cursor = self.invitation_cursor.saturating_sub(1);
                    return true;
                }
                Key::Down => {
                    self.invitation_cursor = (self.invitation_cursor + 1).min(last);
                    return true;
                }
                Key::Enter => {
                    self.join_invitation(self.invitation_cursor);
                    return true;
                }
                Key::Escape => {
                    self.open_home();
                    return true;
                }
                _ => {}
            }
        }
        if self.in_lobby()
            && self.screen == Screen::Rooms
            && (*key == Key::Enter || matches!(key, Key::Text(t) if t == " "))
        {
            self.start_room();
            return true;
        }
        if self.player_open() {
            match key {
                Key::Escape => {
                    self.close_player();
                    return true;
                }
                Key::Left | Key::Right => {
                    self.seek_relative_ms(if *key == Key::Left { -SKIP_MS } else { SKIP_MS });
                    return true;
                }
                Key::Enter => {
                    self.toggle_playback();
                    return true;
                }
                Key::Text(t) if t == " " => {
                    self.toggle_playback();
                    return true;
                }
                Key::Text(t) if matches!(t.as_str(), "1" | "2" | "3" | "4" | "5") => {
                    return true;
                }
                _ => {}
            }
        }
        match key {
            Key::Escape if !self.pages.is_empty() => self.close_page(),
            Key::Escape if matches!(self.screen, Screen::Settings | Screen::Rooms) => {
                self.open_home()
            }
            Key::Escape => {
                self.focus = FocusTarget::HeroCta;
                self.focus_visible = false;
            }
            Key::Text(t) => match t.to_ascii_lowercase().as_str() {
                "d" if !self.player_open() => self.open_downloads(),
                // Rooms need the server.
                "n" | "i" | "j" if self.is_arriving() => {}
                "n" if !self.in_room() => match self.room_target() {
                    Some(item @ (MediaItem::Movie(_) | MediaItem::Tv(_))) => {
                        self.create_room(item, vec![])
                    }
                    _ => self.status = "Choose a movie or episode first.".into(),
                },
                "i" if !self.in_room() => self.watch_together(self.room_target()),
                "i" if self.room.is_host() => self.invite_friends(),
                "j" if !self.in_room() => self.panel = Panel::JoinRoom(TextEdit::default()),
                "l" if self.in_room() => self.send(Command::Leave),
                "a" | "s" if self.player_open() && self.video_settings_available() => {
                    self.panel = Panel::Menu(Menu::Player(PlayerPane::Root))
                }
                "1" | "2" | "3" | "4" | "5" => {
                    if let Some(&tab) = self
                        .library_shelves()
                        .get(usize::from(t.as_bytes()[0] - b'1'))
                    {
                        self.open_library(Some(tab));
                    }
                }
                // Without a title's page, nothing on screen says what would play.
                " " if self.player.is_none() && self.open_item().is_some() => self.play_selected(),
                _ => return false,
            },
            Key::Enter if self.open_item().is_some() => self.play_selected(),
            Key::Enter => match self.focus {
                FocusTarget::ShelfTile {
                    shelf_idx,
                    tile_idx,
                } if self.focus_visible => self.activate_tile(shelf_idx, tile_idx),
                _ => return false,
            },
            Key::Up | Key::Down | Key::Left | Key::Right if self.open_item().is_none() => {
                self.move_tile(key)
            }
            _ => return false,
        }
        true
    }

    /// Keys while a menu or dialog is open. Nothing behind it may react.
    fn panel_key(&mut self, key: &Key) -> bool {
        match key {
            Key::Escape => self.dismiss_panel(),
            // Rune moves focus through the dialog itself.
            Key::Tab => return false,
            _ => {}
        }
        match (&mut self.panel, key) {
            (Panel::Search(palette), Key::Up | Key::Down) => palette.step(*key == Key::Down),
            (Panel::Search(_), Key::Enter) => self.choose_cursor(),
            _ => {}
        }
        true
    }

    /// How many tiles each row on screen has. A grid is one long row that wraps.
    fn tile_rows(&self) -> TileRows {
        match (self.pages.last(), self.screen) {
            (Some(Page::Titles { list, .. }), _) => TileRows::Grid(list.items.len()),
            (Some(Page::Watchlist), _) => TileRows::Grid(self.watchlist.len()),
            (Some(Page::Person { found, .. }), _) => {
                TileRows::Rows(found.rows().iter().map(|(_, items)| items.len()).collect())
            }
            (Some(_), _) => TileRows::Grid(0),
            (None, Screen::Home) => TileRows::Rows(
                self.home_rows()
                    .into_iter()
                    .map(|row| match row {
                        HomeRow::WatchTogether => self.rooms().len(),
                        row => self.row_items(row).len(),
                    })
                    .collect(),
            ),
            (None, Screen::Library(LibraryTab::Catalog))
                if self.library_pivot == LibraryPivot::Library =>
            {
                TileRows::Grid(self.library.grid.items.len())
            }
            _ => TileRows::Grid(0),
        }
    }

    fn move_tile(&mut self, key: &Key) {
        let current = match self.focus {
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => Some((shelf_idx, tile_idx)),
            _ => None,
        };
        let next = self
            .tile_rows()
            .step(current, key, self.grid_columns.get().max(1));
        if let Some((shelf_idx, tile_idx)) = next {
            self.focus = FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            };
        }
    }

    /// Opens a tile by its place on screen.
    pub(crate) fn activate_tile(&mut self, row: usize, index: usize) {
        let item = match (self.pages.last(), self.screen) {
            (Some(Page::Titles { list, .. }), _) => list.items.get(index).cloned(),
            (Some(Page::Watchlist), _) => return self.open_watchlist_item(index),
            (Some(Page::Person { found, .. }), _) => {
                let rows = found.rows();
                rows.get(row)
                    .and_then(|(_, items)| items.get(index))
                    .cloned()
            }
            (Some(_), _) => None,
            (None, Screen::Home) => match self.home_rows().get(row) {
                Some(HomeRow::WatchTogether) => return self.open_home_room(index),
                Some(HomeRow::Watchlist) => return self.open_watchlist_item(index),
                Some(&row) => self.row_items(row).get(index).cloned(),
                None => None,
            },
            (None, _) => self.library.grid.items.get(index).cloned(),
        };
        if let Some(item) = item {
            self.open_metadata(&item);
        }
    }

    /// Loads the selected media item into the playback surface and broadcasts a SyncPlay seek.
    pub fn select_tile(&mut self, shelf_idx: usize, tile_idx: usize) {
        if let Some(show) = self.shelf_shows(shelf_idx).get(tile_idx) {
            let show = Metadata::from(show);
            self.browse(shelf_idx, tile_idx);
            self.open_metadata(&show);
            return;
        }
        let Some(item) = self
            .shelves
            .get(shelf_idx)
            .and_then(|shelf| shelf.items.get(tile_idx))
            .cloned()
        else {
            return;
        };
        if self.is_live() {
            self.browse(shelf_idx, tile_idx);
            self.open_metadata(&(&item).into());
            return;
        }
        let duration = media_item_duration_ms(&item);
        let kind = item.media_kind();
        self.active_title = media_item_title(&item);
        self.active_kind = kind;
        self.show_transport_overlay = true;
        let _ = self.video.load(item.key(), kind, duration);
        let _ = self.room.local_seek(0);
    }

    /// Activates whichever UI target currently holds D-pad / keyboard focus.
    pub fn activate_focused(&mut self) {
        match self.focus {
            FocusTarget::HeroCta => {
                self.play_selected();
            }
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => {
                self.select_tile(shelf_idx, tile_idx);
            }
            FocusTarget::Transport(ctrl) => match ctrl {
                TransportControl::PlayPause => self.toggle_playback(),
                TransportControl::SeekBack => self.seek_relative_ms(-SKIP_MS),
                TransportControl::SeekForward => self.seek_relative_ms(SKIP_MS),
                TransportControl::ToggleMute => self.toggle_mute(),
                TransportControl::ToggleRoom => self.toggle_room_panel(),
            },
        }
    }

    /// Handles scripted and live keyboard / D-pad navigation. Returns `true` when consumed.
    pub fn handle_key(&mut self, key: &Key) -> bool {
        let help = matches!(key, Key::Text(t) if t == "?");
        if self.overlays.shortcuts {
            if help || *key == Key::Escape {
                self.overlays.shortcuts = false;
            }
            return true;
        }
        if self.photo.is_some() && !help {
            return self.photo_key(key);
        }
        if matches!(self.panel, Panel::Closed) {
            if help {
                self.overlays.shortcuts = true;
                return true;
            }
            let search = *key == Key::Command('k') || matches!(key, Key::Text(t) if t == "/");
            if search && !self.player_open() && self.can_search() {
                self.begin_search();
                return true;
            }
        }
        if matches!(key, Key::Up | Key::Down | Key::Left | Key::Right | Key::Tab) {
            self.focus_visible = true;
        }
        // Tab walks through the controls on screen one by one, which Rune does itself.
        if *key == Key::Tab && self.is_live() {
            return false;
        }
        self.reveal_controls();
        if self.is_live() && self.live_key(key) {
            self.key_events_handled += 1;
            return true;
        }
        let consumed = match key {
            Key::Down => {
                self.move_vertical(1);
                true
            }
            Key::Up => {
                self.move_vertical(-1);
                true
            }
            Key::Right => {
                self.move_horizontal(1);
                true
            }
            Key::Left => {
                self.move_horizontal(-1);
                true
            }
            Key::Tab => {
                self.cycle_region();
                true
            }
            Key::Enter => {
                self.activate_focused();
                true
            }
            Key::Text(txt) => match txt.as_str() {
                " " => {
                    self.toggle_playback();
                    true
                }
                "m" | "M" => {
                    self.toggle_mute();
                    true
                }
                "r" | "R" => {
                    self.toggle_room_panel();
                    true
                }
                "p" | "P" if !self.is_live() || self.player.is_some() => {
                    self.show_transport_overlay = !self.show_transport_overlay;
                    true
                }
                "1" | "2" | "3" | "4" | "5" => {
                    if let Ok(idx) = txt.parse::<usize>()
                        && idx >= 1
                        && idx <= self.shelves.len()
                    {
                        self.focus = FocusTarget::ShelfTile {
                            shelf_idx: idx - 1,
                            tile_idx: 0,
                        };
                        return true;
                    }
                    false
                }
                _ => false,
            },
            _ => false,
        };
        if consumed {
            self.key_events_handled = self.key_events_handled.saturating_add(1);
            if !self.is_live() {
                let _ = self.video.tick(16);
            }
        }
        consumed
    }

    fn move_vertical(&mut self, dir: i32) {
        match self.focus {
            FocusTarget::HeroCta => {
                if dir > 0 && !self.shelves.is_empty() {
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx: 0,
                        tile_idx: 0,
                    };
                }
            }
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => {
                if dir < 0 {
                    if shelf_idx == 0 {
                        self.focus = FocusTarget::HeroCta;
                    } else {
                        let next_shelf = shelf_idx - 1;
                        let max_tile = self.shelves[next_shelf].items.len().saturating_sub(1);
                        self.focus = FocusTarget::ShelfTile {
                            shelf_idx: next_shelf,
                            tile_idx: tile_idx.min(max_tile),
                        };
                    }
                } else if shelf_idx + 1 < self.shelves.len() {
                    let next_shelf = shelf_idx + 1;
                    let max_tile = self.shelves[next_shelf].items.len().saturating_sub(1);
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx: next_shelf,
                        tile_idx: tile_idx.min(max_tile),
                    };
                } else if self.show_transport_overlay {
                    self.focus = FocusTarget::Transport(TransportControl::PlayPause);
                }
            }
            FocusTarget::Transport(_) => {
                if dir < 0 && !self.shelves.is_empty() {
                    let last_shelf = self.shelves.len() - 1;
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx: last_shelf,
                        tile_idx: 0,
                    };
                }
            }
        }
    }

    fn move_horizontal(&mut self, dir: i32) {
        match self.focus {
            FocusTarget::HeroCta => {}
            FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            } => {
                let len = self
                    .shelves
                    .get(shelf_idx)
                    .map_or(0, |shelf| shelf.items.len());
                if len == 0 {
                    return;
                }
                if dir < 0 {
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx,
                        tile_idx: tile_idx.saturating_sub(1),
                    };
                } else if tile_idx + 1 < len {
                    self.focus = FocusTarget::ShelfTile {
                        shelf_idx,
                        tile_idx: tile_idx + 1,
                    };
                }
            }
            FocusTarget::Transport(ctrl) => {
                let idx = TransportControl::ALL
                    .iter()
                    .position(|c| *c == ctrl)
                    .unwrap_or(0);
                let next_idx = if dir < 0 {
                    idx.saturating_sub(1)
                } else {
                    (idx + 1).min(TransportControl::ALL.len() - 1)
                };
                self.focus = FocusTarget::Transport(TransportControl::ALL[next_idx]);
            }
        }
    }

    fn cycle_region(&mut self) {
        self.focus = match self.focus {
            FocusTarget::HeroCta => FocusTarget::ShelfTile {
                shelf_idx: 0,
                tile_idx: 0,
            },
            FocusTarget::ShelfTile { .. } => {
                if self.show_transport_overlay {
                    FocusTarget::Transport(TransportControl::PlayPause)
                } else {
                    FocusTarget::HeroCta
                }
            }
            FocusTarget::Transport(_) => FocusTarget::HeroCta,
        };
    }
}

#[cfg(test)]
mod tests;
