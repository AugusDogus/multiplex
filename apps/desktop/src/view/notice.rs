//! Over the page that is open: the server does not answer, why, and what can be done.
use mpx_tokens::TypeRole;
use rune::{El, col, icon, row, text};

use super::{
    a,
    browse::INSET,
    c,
    controls::{Tone, button, enabled},
    font,
    icons::{ICON_ALERT, ICON_MONITOR, ICON_REFRESH},
    note, spinner,
};
use crate::{
    reach::{Next, Unreached},
    state::DesktopState,
    tokens::{self, palette as p, space, veil},
};

/// Narrower pages have the buttons below the words.
const BESIDE_W: f32 = space::XL * 36.0;

pub(super) fn card(s: &DesktopState, width: f32) -> Option<El> {
    let gone = s.notice()?;
    let why = match s.page_lacks() {
        Some(true) => format!(
            "{} What is missing here comes as soon as it answers.",
            gone.why()
        ),
        Some(false) => format!("{} You are seeing what was here last time.", gone.why()),
        None => gone.why().to_owned(),
    };
    let trying = gone.next == Next::Trying;
    let status = row()
        .key("gone-status")
        .role("status")
        .label(gone.status())
        .h(space::LG + space::XS)
        .items_center()
        .gap(space::SM)
        .children(trying.then(|| spinner(space::LG).color(c(p().text_secondary))))
        .child(note(gone.status()));
    let words = col()
        .min_w(0.0)
        .gap(space::XS / 2.0)
        .child(
            text(gone.title())
                .key("gone-title")
                .role("alert")
                .font(font(TypeRole::Body, 100.0))
                .color(c(p().text_primary)),
        )
        .child(note(why).key("gone-why"))
        .child(status);
    let offer = gone.failure.as_ref().and_then(Unreached::other);
    let ways = row()
        .shrink_by(0.0)
        .flex_wrap()
        .items_center()
        .gap(space::SM)
        .child(enabled(
            button(
                "gone-again",
                "Try Again",
                Some(&ICON_REFRESH),
                Tone::Primary,
                DesktopState::try_again,
            ),
            !trying,
        ))
        .children(offer.map(|server| {
            let id = server.machine_id.clone();
            button(
                "gone-other",
                format!("Open {}", server.name),
                Some(&ICON_MONITOR),
                Tone::Secondary,
                move |s| s.open_other_server(id.clone()),
            )
        }))
        .child(button(
            "gone-servers",
            "Choose Server",
            Some(&ICON_MONITOR),
            Tone::Secondary,
            DesktopState::choose_server,
        ));
    let beside = width >= BESIDE_W;
    let body = if beside {
        row()
            .items_center()
            .gap(space::LG)
            .child(words.grow(1.0).flex_basis(0.0))
            .child(ways)
    } else {
        col().gap(space::MD).child(words).child(ways)
    };
    Some(
        row().w_full().px(INSET).pt(space::LG).child(
            row()
                .key("server-gone")
                .role("region")
                .label(gone.title())
                .w_full()
                .items_start()
                .gap(space::MD)
                .px(space::LG)
                .py(space::MD)
                .radius(tokens::tile_radius())
                .fill(a(p().warning, veil::FAINT))
                .border(space::LINE, a(p().warning, veil::TRACK))
                .child(icon(&ICON_ALERT, space::LG).color(c(p().warning)))
                .child(body.grow(1.0).min_w(0.0)),
        ),
    )
}
