//! What the viewer keeps about titles: progress, watched marks, the Watchlist and playlists.
use super::{DesktopState, MAX_INPUT, Page, Panel};
use crate::{
    catalog::PlaylistType,
    live::{Command, LibraryCommand, Look},
    metadata::Metadata,
};
use mpx_protocol::MediaItem;
use rune::TextEdit;
use std::sync::Arc;

fn set_view_offset(item: &mut MediaItem, offset: u64) {
    match item {
        MediaItem::Movie(movie) => movie.view_offset_ms = offset,
        MediaItem::Tv(episode) => episode.view_offset_ms = offset,
        MediaItem::Music(track) => track.view_offset_ms = offset,
        _ => {}
    }
}

impl DesktopState {
    pub(super) fn set_offset(&mut self, key: &str, offset: u64) {
        for item in self
            .shelves
            .iter_mut()
            .flat_map(|s| &mut s.items)
            .filter(|i| i.key() == key)
        {
            set_view_offset(item, offset);
        }
        self.each_copy(key, |item| item.view_offset = Some(offset));
        let targets = self.item_views.values_mut();
        for target in targets.filter_map(|view| view.page.target.as_deref_mut()) {
            if target.key() == key {
                set_view_offset(target, offset);
            }
        }
    }

    /// Applies a scrobble or unscrobble to every loaded copy of a title: its tiles, its own page,
    /// and, for TV, the episode counts that decide the series' own state.
    pub(super) fn apply_watched(&mut self, key: &str, watched: bool) {
        self.set_offset(key, 0);
        self.each_copy(key, |item| item.set_watched(watched));
        // Marking a season or show covers everything open inside it.
        let inside: Vec<String> = self
            .item_views
            .get(key)
            .into_iter()
            .flat_map(|view| &view.page.children)
            .map(|child| child.rating_key.clone())
            .collect();
        for child in inside {
            self.each_copy(&child, |item| item.set_watched(watched));
        }
        let changed = if watched {
            self.watched.insert(key.to_owned())
        } else {
            self.watched.remove(key)
        };
        if changed && let Some(series) = self.series_of(key) {
            self.each_copy(&series, |show| {
                let viewed = show.viewed_leaf_count.unwrap_or_default();
                show.viewed_leaf_count = Some(if watched {
                    (viewed + 1).min(show.leaf_count.unwrap_or(u64::MAX))
                } else {
                    viewed.saturating_sub(1)
                });
            });
        }
        self.reload_open_item();
    }

    /// Rating key of the series an episode on screen belongs to.
    fn series_of(&self, key: &str) -> Option<String> {
        let listed = self.shelves.iter().flat_map(|s| &s.items);
        let listed = listed
            .filter(|item| item.key() == key)
            .find_map(|item| match item {
                MediaItem::Tv(ep) => Some(ep.series_rating_key.clone()),
                _ => None,
            });
        listed.filter(|series| !series.is_empty()).or_else(|| {
            self.item_views
                .get(key)?
                .page
                .item
                .grandparent_rating_key
                .clone()
        })
    }

    pub(crate) fn library_command(&mut self, command: LibraryCommand) {
        self.send(Command::Library(self.catalog_id, command));
    }

    pub(super) fn load_watchlist(&mut self) {
        self.watchlist_request = Arc::new(());
        let look = if self.watchlist.is_empty() {
            Look::First
        } else {
            Look::Again
        };
        let request = Arc::downgrade(&self.watchlist_request);
        self.send_online(Command::Watchlist(request, look));
    }

    /// The Watchlist id of a movie or show. An episode or season is listed as its series.
    pub(crate) fn discover_key(&self, item: &Metadata) -> Option<String> {
        use crate::metadata::Kind;
        let id = |item: &Metadata| {
            let guid = match item.kind() {
                Kind::Movie | Kind::Show => &item.guid,
                Kind::Season => &item.parent_guid,
                Kind::Episode => &item.grandparent_guid,
                _ => &None,
            };
            crate::catalog::discover_id(guid.as_deref()?).map(str::to_owned)
        };
        // A Continue Watching tile leaves the id out. The full title, read as its menu opens, has it.
        id(item).or_else(|| id(&self.item_view(&item.rating_key)?.page.item))
    }

    pub(crate) fn is_on_watchlist(&self, discover_key: &str) -> bool {
        self.watchlist.iter().any(|e| e.rating_key == discover_key)
    }

    pub(crate) fn set_watchlist(&mut self, discover_key: String, add: bool) {
        self.panel = Panel::Closed;
        self.library_command(LibraryCommand::SetWatchlist(discover_key, add));
    }

    /// Opens the Add to Playlist dialog at once and lists the playlists when the server answers.
    pub(crate) fn add_to_playlist(&mut self, item: &Metadata) {
        let Some(kind) = PlaylistType::for_kind(item.kind().media()) else {
            return;
        };
        self.status.clear();
        let key = item.rating_key.clone();
        self.library_command(LibraryCommand::ChoosePlaylist(key.clone(), kind));
        if self.status.is_empty() {
            self.panel = Panel::AddToPlaylist {
                key,
                title: item.title.clone(),
                kind,
                name: TextEdit::default(),
                lists: None,
            };
        }
    }

    pub(crate) fn create_playlist(&mut self) {
        if let Panel::AddToPlaylist {
            key, kind, name, ..
        } = &self.panel
        {
            let title: String = name.text.trim().chars().take(MAX_INPUT).collect();
            if !title.is_empty() {
                let command = LibraryCommand::CreatePlaylist(key.clone(), *kind, title);
                self.panel = Panel::Closed;
                self.library_command(command);
            }
        }
    }

    pub(crate) fn delete_playlist(&mut self, key: String) {
        self.panel = Panel::Closed;
        if matches!(self.pages.last(), Some(Page::Playlist { .. })) {
            self.pages.pop();
        }
        self.library_command(LibraryCommand::DeletePlaylist(key));
    }

    /// Whether a title is in Continue Watching, or has a resume point that puts it there.
    pub(crate) fn in_continue_watching(&self, item: &Metadata) -> bool {
        item.resume_ms() > 0
            || self
                .recent()
                .is_some_and(|s| s.items.iter().any(|i| i.key() == item.rating_key))
    }
}

#[cfg(test)]
mod tests;
