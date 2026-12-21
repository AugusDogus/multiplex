//! Transient UI shared by the library and the in-window player.
use mpx_tokens::TypeRole;
use rune::{El, Tx, col, el, row, text};

use crate::{
    state::DesktopState,
    tokens::{self, space, veil},
    view::{P, a, c, font},
};

/// How long the "Invite link copied" toast stays up, matching Web's `copiedMs`.
const INVITE_TOAST_SECS: f64 = 2.0;

#[derive(Default)]
pub(crate) struct Overlays {
    pub shortcuts: bool,
    invite_until: Option<f64>,
}

impl Overlays {
    pub fn copy_invite(state: &mut DesktopState, tx: &mut Tx) {
        let link = format!("https://multiplex.gg/r/{}", state.room.room_id);
        if let Err(error) = crate::net::room_url_id(&link) {
            state.status = error.to_string();
            return;
        }
        tx.copy(link);
        let deadline = tx.clock() + INVITE_TOAST_SECS;
        state.overlays.invite_until = Some(deadline);
        tx.wake_at(deadline);
    }

    pub fn poll(&mut self, now: f64) -> bool {
        self.invite_until.take_if(|until| now >= *until).is_some()
    }

    pub fn draw(&self, mut root: El) -> El {
        if self.shortcuts {
            root = root.child(shortcuts());
        }
        if self.invite_until.is_some() {
            const LABEL: &str = "Invite link copied";
            root = root.child(
                row()
                    .pin(Some(0.), None, Some(0.), Some(space::GUTTER))
                    .justify_center()
                    .child(
                        el().role("status")
                            .label(LABEL)
                            .px(space::LG)
                            .py(space::MD)
                            .radius(tokens::sheet_radius())
                            .fill(c(P.surface2))
                            .border(space::LINE, a(P.text_primary, veil::TRACK))
                            .shadow(space::SM, space::LG, a(P.canvas, veil::GLASS))
                            .child(
                                text(LABEL)
                                    .font(font(TypeRole::Caption, 200.))
                                    .color(c(P.text_primary)),
                            ),
                    ),
            );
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
