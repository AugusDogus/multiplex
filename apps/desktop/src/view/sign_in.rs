//! Sign-in screen, shown in place of the whole shell until a library is installed.
use mpx_tokens::TypeRole;
use rune::{El, Tx, col, el, icon, row, text};

use super::controls::{BUTTON_H, Tone, button, enabled};
use super::{
    a, c, font,
    icons::{
        ICON_ACCOUNT, ICON_ALERT, ICON_DOWNLOAD, ICON_LOG_OUT, ICON_MONITOR, ICON_REFRESH,
        MULTIPLEX_LOGO,
    },
    skeleton, spinner, subheading,
};
use crate::{
    live::Command,
    reach::{Next, Reaching, Unreached},
    state::{DesktopState, Panel, SignIn},
    tokens::{self, palette as p, space, veil},
};

const LINK_URL: &str = "https://plex.tv/link";
const CARD_W: f32 = space::XL * 16.0;
/// Characters in a plex.tv/link code.
const CODE_LEN: usize = 4;
const CELL_W: f32 = space::XL * 2.5;
const CELL_H: f32 = space::XL * 3.0;

pub(super) fn screen(s: &DesktopState, sign_in: &SignIn) -> El {
    let (title, detail) = match sign_in {
        SignIn::Reaching(reaching) => return reach(s, reaching),
        SignIn::RequestingPin | SignIn::Pin(_) => {
            ("Sign in with Plex", Some("Go to plex.tv/link and enter"))
        }
        SignIn::PinExpired => (
            "This code expired",
            Some("Get a new one to finish signing in."),
        ),
        SignIn::Idle => (
            "Welcome to Multiplex",
            Some("Sign in with your Plex account to continue"),
        ),
    };
    let mut card = card("Sign in", heading(title, detail).items_center()).items_center();
    if !s.status.is_empty() {
        card = card.child(alert(&s.status));
    }
    card = match sign_in {
        SignIn::Reaching(_) => card,
        SignIn::RequestingPin => card
            .child(code_skeleton())
            .child(copy_button(None))
            .child(cancel_row("Requesting a Plex PIN")),
        SignIn::Pin(code) => card
            .child(code_cells(code))
            .child(copy_button(Some(code.clone())))
            .child(cancel_row("Waiting for Plex to confirm the code")),
        SignIn::PinExpired => card.child(
            button(
                "retry-pin",
                "Get a new code",
                None,
                Tone::Primary,
                DesktopState::begin_sign_in,
            )
            .w_full(),
        ),
        SignIn::Idle => card
            .child(
                button(
                    "sign-in-start",
                    "Continue with Plex",
                    Some(&ICON_ACCOUNT),
                    Tone::Primary,
                    DesktopState::begin_sign_in,
                )
                .h(BUTTON_H)
                .w_full(),
            )
            .child(terms()),
    };

    page(s, card)
}

/// The logo over what the card is about.
fn heading(title: &str, detail: Option<&'static str>) -> El {
    col()
        .gap(space::SM)
        .child(
            el().size(space::XL * 2.0, space::XL * 2.0)
                .mb(space::SM)
                .radius(space::MD)
                .center()
                .fill(a(p().text_primary, veil::SOFT))
                .child(
                    icon(&MULTIPLEX_LOGO, space::XL)
                        .role("img")
                        .label("Multiplex logo")
                        .color(c(p().text_primary)),
                ),
        )
        .child(subheading(title))
        .children(detail.map(|detail| {
            text(detail)
                .font(font(TypeRole::Caption, 0.0))
                .color(c(p().text_secondary))
        }))
}

fn card(label: &'static str, heading: El) -> El {
    col()
        .key("sign-in")
        .role("region")
        .label(label)
        .w(CARD_W)
        .gap(space::XL)
        .padding(space::XL + space::SM)
        .radius(tokens::sheet_radius() + space::XS)
        .fill(c(p().surface1))
        .border(space::LINE, a(p().text_primary, veil::FAINT))
        .child(heading)
}

/// The whole window, with the downloads at hand: they need no server.
fn page(s: &DesktopState, card: El) -> El {
    let mut page = col()
        .key("multiplex-root")
        .role("main")
        .label("Multiplex Desktop")
        .w_full()
        .h_full()
        .items_center()
        .justify_center()
        .gap(space::LG)
        .fill(c(p().canvas))
        .child(card);
    if !s.downloads.rows.is_empty() {
        page = page.child(button(
            "downloads",
            "Downloads",
            Some(&ICON_DOWNLOAD),
            Tone::Quiet,
            |s| s.panel = Panel::Downloads,
        ));
    }
    page
}

/// Signed in, but the server has not answered: what it waits for, then why and what can be done.
/// Its lines wrap, so everything on it starts at the left.
fn reach(s: &DesktopState, reaching: &Reaching) -> El {
    let line = |words: String, ink| {
        text(words)
            .wrap()
            .font(font(TypeRole::Caption, 0.0))
            .color(c(ink))
    };
    if !reaching.has_card() {
        let card = card(
            "Connecting",
            heading(&reaching.connecting(), None).items_start(),
        )
        .items_start()
        .child(line(reaching.signed_in(), p().text_secondary))
        .child(spinner(space::XL).color(c(p().text_secondary)));
        return page(s, card);
    }
    let trying = reaching.next == Next::Trying;
    let offer = reaching.failure.as_ref().and_then(Unreached::other);
    let mut card = card("Server", heading(&reaching.title(), None).items_start()).items_start();
    if !s.status.is_empty() {
        card = card.child(alert(&s.status));
    }
    let mut status = row()
        .key("reach-status")
        .role("status")
        .label(reaching.status())
        .items_center()
        .gap(space::SM);
    if trying {
        status = status.child(spinner(space::LG).color(c(p().text_secondary)));
    }
    card = card
        .child(line(reaching.reason(), p().text_primary).key("reach-why"))
        .children(offer.map(|server| line(format!("{} answers.", server.name), p().text_primary)))
        .child(status.child(line(reaching.status(), p().text_secondary)))
        .child(
            col()
                .w_full()
                .gap(space::SM)
                .child(enabled(
                    button(
                        "reach-again",
                        "Try Again",
                        Some(&ICON_REFRESH),
                        Tone::Primary,
                        DesktopState::try_again,
                    )
                    .w_full(),
                    !trying,
                ))
                .children(offer.map(|server| {
                    let id = server.machine_id.clone();
                    button(
                        "reach-other",
                        format!("Open {}", server.name),
                        Some(&ICON_MONITOR),
                        Tone::Secondary,
                        move |s| s.open_other_server(id.clone()),
                    )
                    .w_full()
                }))
                .child(
                    button(
                        "reach-servers",
                        "Choose Server",
                        Some(&ICON_MONITOR),
                        Tone::Secondary,
                        DesktopState::choose_server,
                    )
                    .w_full(),
                )
                .child(
                    button(
                        "reach-sign-out",
                        "Sign Out",
                        Some(&ICON_LOG_OUT),
                        Tone::Quiet,
                        |s| s.send(Command::SignOut),
                    )
                    .w_full(),
                ),
        );
    page(s, card)
}

fn terms() -> El {
    let small = |line: &'static str| {
        text(line)
            .font(font(TypeRole::Overline, 0.0))
            .color(c(p().text_secondary))
    };
    let link = |key: &'static str, label: &'static str, url: &'static str| {
        col()
            .key(key)
            .role("link")
            .label(label)
            .focusable(true)
            .child(small(label))
            .child(el().w_full().h(space::LINE).fill(c(p().text_secondary)))
            .on_press(move |s: &mut DesktopState, tx: &mut Tx| {
                if let Err(error) = tx.open_url(url) {
                    s.status = format!("Could not open the browser. {error} Visit {url} yourself.");
                }
            })
    };
    col()
        .items_center()
        .gap(space::LINE)
        .child(small("By continuing, you agree to the"))
        .child(
            row()
                .gap(space::XS)
                .child(link(
                    "terms",
                    "Terms of Service",
                    "https://www.plex.tv/about/privacy-legal/plex-terms-of-service/",
                ))
                .child(small("and"))
                .child(link(
                    "privacy",
                    "Privacy Policy",
                    "https://www.plex.tv/about/privacy-legal/",
                )),
        )
}

fn waiting(what: &'static str) -> El {
    el().role("status")
        .label(what)
        .child(spinner(space::XL).color(c(p().text_secondary)))
}

fn code_cells(code: &str) -> El {
    row()
        .key("sign-in-code")
        .role("status")
        .label(format!("Your code is {code}"))
        .gap(space::SM)
        .children(code.chars().map(|digit| {
            el().size(CELL_W, CELL_H)
                .radius(tokens::tile_radius())
                .center()
                .fill(c(p().surface2))
                .border(space::LINE, a(p().text_primary, veil::SOFT))
                .child(
                    text(digit.to_string())
                        .font(font(TypeRole::Display, 300.0).mono())
                        .color(c(p().text_primary)),
                )
        }))
}

fn code_skeleton() -> El {
    row().key("sign-in-code-loading").gap(space::SM).children(
        (0..CODE_LEN).map(|_| skeleton(el().size(CELL_W, CELL_H).radius(tokens::tile_radius()))),
    )
}

/// Copies the code and opens the page to enter it on. Disabled until there is a code.
fn copy_button(code: Option<String>) -> El {
    let copy = button(
        "sign-in-copy",
        "Copy code & open plex.tv/link",
        None,
        Tone::Primary,
        |_| {},
    )
    .w_full();
    match code {
        Some(code) => copy.chain_on_press(move |s: &mut DesktopState, tx: &mut Tx| {
            tx.copy(code.clone());
            if let Err(error) = tx.open_url(LINK_URL) {
                s.status = format!(
                    "Could not open the browser. {error} The code is copied: enter it at plex.tv/link."
                );
            }
        }),
        None => enabled(copy, false),
    }
}

fn cancel_row(what: &'static str) -> El {
    row()
        .w_full()
        .items_center()
        .gap(space::MD)
        .child(waiting(what))
        .child(el().grow(1.0))
        .child(button(
            "sign-in-cancel",
            "Cancel",
            None,
            Tone::Quiet,
            DesktopState::cancel_sign_in,
        ))
}

fn alert(message: &str) -> El {
    row()
        .key("sign-in-error")
        .role("alert")
        .label(message.to_owned())
        .w_full()
        .items_start()
        .gap(space::MD)
        .padding(space::MD)
        .radius(tokens::tile_radius())
        .fill(a(p().warning, veil::SOFT))
        .border(space::LINE, a(p().warning, veil::TRACK))
        .child(icon(&ICON_ALERT, space::LG).color(c(p().warning)))
        .child(
            text(message.to_owned())
                .grow(1.0)
                .min_w(0.0)
                .wrap()
                .font(font(TypeRole::Overline, 100.0))
                .color(c(p().text_primary)),
        )
}
