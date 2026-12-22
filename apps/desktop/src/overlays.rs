//! Transient UI shared by the library and the in-window player.
use mpx_tokens::TypeRole;
use rune::{El, col, el, row, text};

use crate::{
    state::DesktopState,
    tokens::palette as p,
    tokens::{self, space, veil},
    view::{a, c, font},
};

#[derive(Default)]
pub(crate) struct Overlays {
    pub shortcuts: bool,
}

impl Overlays {
    pub fn draw(&self, mut root: El) -> El {
        if self.shortcuts {
            root = root.child(shortcuts());
        }
        root
    }
}

fn shortcuts() -> El {
    let bindings = [
        ("Space", "Play or pause"),
        ("←  →", "Seek 10 seconds"),
        ("F", "Toggle fullscreen"),
        ("M", "Mute or unmute"),
        ("/   ⌘K   Ctrl+K", "Search library"),
        ("?", "Keyboard shortcuts"),
        ("Esc", "Dismiss or go back"),
    ];
    el().pin(Some(0.), Some(0.), Some(0.), Some(0.))
        .center()
        .fill(a(p().canvas, veil::GLASS))
        .on_press(|s: &mut DesktopState| s.overlays.shortcuts = false)
        .child(
            col()
                .key("keyboard-shortcuts")
                .role("dialog")
                .modal(true, |s: &mut DesktopState| s.overlays.shortcuts = false)
                .label("Keyboard shortcuts")
                .padding(space::XL)
                .gap(space::MD)
                .radius(tokens::sheet_radius())
                .fill(c(p().surface1))
                .border(space::LINE, a(p().text_primary, veil::RAISED))
                .child(
                    text("Keyboard shortcuts")
                        .font(font(TypeRole::Title, 300.))
                        .color(c(p().text_primary)),
                )
                .children(bindings.map(|(keys, label)| {
                    row()
                        .items_center()
                        .justify_between()
                        .gap(space::GUTTER)
                        .child(
                            text(label)
                                .font(font(TypeRole::Caption, 100.))
                                .color(c(p().text_secondary)),
                        )
                        .child(
                            el().px(space::SM)
                                .py(space::XS)
                                .radius(tokens::tile_radius())
                                .fill(c(p().surface3))
                                .child(
                                    text(keys)
                                        .font(font(TypeRole::Caption, 200.))
                                        .color(c(p().text_primary)),
                                ),
                        )
                })),
        )
}
