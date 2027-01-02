//! Over the page that is open: the server does not answer, why, and what can be done.
use mpx_tokens::TypeRole;
use rune::{Align, El, col, icon, row, text};

use super::{
    MESSAGE_W, a,
    browse::INSET,
    c,
    controls::{Tone, button, enabled, floating},
    font,
    icons::{ICON_ALERT, ICON_MONITOR, ICON_REFRESH},
    note, spinner, subheading,
};
use crate::{
    reach::{Next, Reaching, Unreached},
    state::DesktopState,
    tokens::{self, palette as p, space, veil},
};

/// Narrower pages have the buttons below the words.
const BESIDE_W: f32 = space::XL * 36.0;

/// Whether the page has nothing to show but that the server does not answer.
pub(super) fn fills_page(s: &DesktopState) -> bool {
    s.notice().is_some() && s.page_is_bare()
}

/// How the tries go.
fn status(gone: &Reaching) -> El {
    let trying = gone.next == Next::Trying;
    row()
        .key("gone-status")
        .role("status")
        .label(gone.status())
        .h(space::LG + space::XS)
        .items_center()
        .gap(space::SM)
        .children(trying.then(|| spinner(space::LG).color(c(p().text_secondary))))
        .child(note(gone.status()))
}

/// What the viewer can do.
fn ways(gone: &Reaching) -> El {
    let offer = gone.failure.as_ref().and_then(Unreached::other);
    row()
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
            gone.next != Next::Trying,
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
        .children(gone.may_have_servers().then(|| {
            button(
                "gone-servers",
                "Choose Server",
                Some(&ICON_MONITOR),
                Tone::Secondary,
                DesktopState::choose_server,
            )
        }))
}

/// The same in the middle of a page that has nothing else.
pub(super) fn page(s: &DesktopState) -> Option<El> {
    let gone = s.notice()?;
    Some(
        col().w_full().h_full().center().px(INSET).child(
            col()
                .key("server-gone")
                .role("region")
                .label(gone.title())
                .max_w(MESSAGE_W)
                .items_center()
                .gap(space::SM)
                .child(
                    subheading(gone.title())
                        .key("gone-title")
                        .role("alert")
                        .wrap()
                        .align(Align::Center),
                )
                .child(note(gone.why()).key("gone-why").wrap().align(Align::Center))
                .child(status(gone))
                .child(ways(gone).justify_center().mt(space::SM)),
        ),
    )
}

pub(super) fn card(s: &DesktopState, width: f32) -> Option<El> {
    let gone = s.notice()?;
    let why = match s.page_lacks() {
        Some(true) => format!(
            "{} What is missing here comes as soon as it is back.",
            gone.why()
        ),
        Some(false) => format!("{} You are seeing what was here last time.", gone.why()),
        None => gone.why().to_owned(),
    };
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
        .child(status(gone));
    let beside = width >= BESIDE_W;
    let body = if beside {
        row()
            .items_center()
            .gap(space::LG)
            .child(words.grow(1.0).flex_basis(0.0))
            .child(ways(gone))
    } else {
        col().gap(space::MD).child(words).child(ways(gone))
    };
    Some(
        row()
            .pin(Some(INSET), None, Some(INSET), Some(space::LG))
            .child(
                floating(row(), tokens::tile_radius()).w_full().child(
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
            ),
    )
}
