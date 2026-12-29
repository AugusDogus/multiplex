//! A photo in the whole window, with the ones around it.
use super::{DesktopState, Page, Panel};
use crate::metadata::{Kind, Metadata};
use rune::Key;

pub(crate) struct PhotoView {
    photos: Vec<Metadata>,
    index: usize,
}

impl PhotoView {
    /// `photo` among the photos it was listed with.
    fn new(photo: &Metadata, list: &[Metadata]) -> Self {
        let photos: Vec<_> = list
            .iter()
            .filter(|item| item.kind() == Kind::Photo)
            .cloned()
            .collect();
        match photos.iter().position(|p| p.rating_key == photo.rating_key) {
            Some(index) => Self { photos, index },
            None => Self {
                photos: vec![photo.clone()],
                index: 0,
            },
        }
    }

    pub(crate) fn shown(&self) -> Option<&Metadata> {
        self.photos.get(self.index)
    }

    /// `(2, 14)`: which photo of how many.
    pub(crate) fn place(&self) -> (usize, usize) {
        (self.index + 1, self.photos.len())
    }

    /// The photo one place back or on, if there is one.
    pub(crate) fn beside(&self, forward: bool) -> Option<&Metadata> {
        self.photos.get(self.step(forward)?)
    }

    fn step(&self, forward: bool) -> Option<usize> {
        if forward {
            Some(self.index + 1).filter(|i| *i < self.photos.len())
        } else {
            self.index.checked_sub(1)
        }
    }
}

impl DesktopState {
    /// Opens a photo over the page, to turn through the others on that page.
    pub(super) fn open_photo(&mut self, photo: &Metadata) {
        let list = match self.pages.last() {
            Some(Page::Item(key)) => self.item_views.get(key).map(|view| &view.page.children[..]),
            Some(Page::Titles { list, .. } | Page::Playlist { list, .. }) => Some(&list.items[..]),
            Some(Page::Watchlist | Page::Person { .. }) => None,
            None => Some(&self.library.grid.items[..]),
        };
        self.photo = Some(PhotoView::new(photo, list.unwrap_or_default()));
        self.panel = Panel::Closed;
    }

    pub(crate) fn turn_photo(&mut self, forward: bool) {
        if let Some(view) = &mut self.photo
            && let Some(index) = view.step(forward)
        {
            view.index = index;
        }
    }

    pub(crate) fn close_photo(&mut self) {
        self.photo = None;
    }

    /// Keys while a photo is open. Nothing behind it may react.
    pub(super) fn photo_key(&mut self, key: &Key) -> bool {
        match key {
            Key::Left | Key::Right => self.turn_photo(*key == Key::Right),
            Key::Escape => self.close_photo(),
            Key::Tab => return false,
            _ => {}
        }
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::state::tests::{TestResult, online};

    fn item(kind: Kind, key: &str) -> Metadata {
        Metadata::named(kind, key, key)
    }

    #[test]
    fn a_photo_opens_in_the_window_and_turns_to_the_others_on_its_page() -> TestResult {
        let (mut rt, _commands, _updates) = online()?;
        let [a, b] = ["a", "b"].map(|key| item(Kind::Photo, key));
        rt.state.library.grid.items = vec![a.clone(), item(Kind::Clip, "walk"), b];
        rt.update(|state, _| state.open_metadata(&a));
        rt.frame(0.);
        // Nothing plays: a photo is no video.
        assert!(rt.state.player.is_none() && rt.state.page().is_none());
        let shown = |state: &DesktopState| {
            let view = state.photo.as_ref()?;
            Some((view.shown()?.rating_key.clone(), view.place()))
        };
        assert_eq!(shown(&rt.state), Some(("a".into(), (1, 2))));
        rt.state.handle_key(&Key::Left);
        rt.state.handle_key(&Key::Right);
        rt.state.handle_key(&Key::Right);
        // A home video between them is passed over.
        assert_eq!(shown(&rt.state), Some(("b".into(), (2, 2))));
        rt.state.handle_key(&Key::Escape);
        assert!(rt.state.photo.is_none());
        Ok(())
    }
}
