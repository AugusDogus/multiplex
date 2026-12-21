//! Transient UI shared by the library and the in-window player.
use mpx_tokens::TypeRole;
use rune::{El, col, el, row, text};

use crate::{
    state::DesktopState,
    tokens::{self, space, veil},
    view::{P, a, c, font},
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
        ("←  →", "Seek 15 seconds"),
        ("F", "Toggle fullscreen"),
        ("M", "Mute or unmute"),
        ("Y", "Toggle ready in a room"),
        ("/   ⌘K   Ctrl+K", "Search library"),
        ("?", "Keyboard shortcuts"),
        ("Esc", "Dismiss or go back"),
    ];
    el().pin(Some(0.), Some(0.), Some(0.), Some(0.))
        .center()
        .fill(a(P.canvas, veil::GLASS))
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
                .fill(c(P.surface1))
                .border(space::LINE, a(P.text_primary, veil::RAISED))
                .child(
                    text("Keyboard shortcuts")
                        .font(font(TypeRole::Title, 300.))
                        .color(c(P.text_primary)),
                )
                .children(bindings.map(|(keys, label)| {
                    row()
                        .items_center()
                        .justify_between()
                        .gap(space::GUTTER)
                        .child(
                            text(label)
                                .font(font(TypeRole::Caption, 100.))
                                .color(c(P.text_secondary)),
                        )
                        .child(
                            el().px(space::SM)
                                .py(space::XS)
                                .radius(tokens::tile_radius())
                                .fill(c(P.surface3))
                                .child(
                                    text(keys)
                                        .font(font(TypeRole::Caption, 200.))
                                        .color(c(P.text_primary)),
                                ),
                        )
                })),
        )
}
