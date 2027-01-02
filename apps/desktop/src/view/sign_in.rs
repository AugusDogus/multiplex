//! Sign-in screen, shown in place of the whole shell until a library is installed.
use mpx_tokens::TypeRole;
use rune::{Align, El, Icon, Tx, col, el, icon, row, text};

use super::controls::{BUTTON_H, Tone, busy, button, enabled, spun};
use super::{
    a, c, font,
    icons::{
        ICON_ALERT, ICON_CHECK, ICON_COPY, ICON_DOWNLOAD, ICON_LOG_OUT, ICON_MONITOR, ICON_PLEX,
        ICON_REFRESH, ICON_USERS, MULTIPLEX_LOGO,
    },
    spinner, subheading,
};
use crate::{
    reach::{Next, Reaching, Unreached},
    state::{Browser, DesktopState, Panel, SignIn},
    tokens::{self, palette as p, space, veil},
};

const CARD_W: f32 = space::XL * 16.0;
const FOOT_H: f32 = space::XL * 2.0 + space::SM;
const NO_BROWSER: &str = "Your browser could not be opened. Copy the link and open it in any browser. Multiplex goes on by itself once you have signed in.";

pub(super) fn screen(s: &DesktopState, sign_in: &SignIn) -> El {
    let (title, detail) = match sign_in {
        SignIn::Reaching(reaching) => return reach(s, reaching),
        SignIn::Welcome | SignIn::Opening(_) | SignIn::InBrowser { .. } => (
            "Welcome to Multiplex",
            Some("Sign in with your Plex account to continue"),
        ),
        SignIn::Expired => (
            "This sign-in expired",
            Some("Nothing was saved. Try signing in again."),
        ),
    };
    let mut card = card("Sign in", heading(title, detail));
    if !s.status.is_empty() {
        card = card.child(alert(&s.status));
    }
    card = match sign_in {
        SignIn::Reaching(_) => card,
        SignIn::Welcome => card
            .child(start_button("Sign in with Plex", &ICON_PLEX))
            .child(foot(terms())),
        SignIn::Opening(_) => card
            .child(busy(start_button("Sign in with Plex", &ICON_PLEX)))
            .child(foot(terms())),
        SignIn::InBrowser { address, browser } => card
            .children((*browser == Browser::Refused).then(|| alert(NO_BROWSER)))
            .child(open_again(address))
            .child(foot(link_buttons(s, address))),
        SignIn::Expired => card
            .child(start_button("Try Again", &ICON_REFRESH))
            .child(foot(el())),
    };

    page(s, card)
}

/// What is under the button, which is as high in every step.
fn foot(body: El) -> El {
    col().w_full().h(FOOT_H).center().child(body)
}

fn start_button(label: &'static str, glyph: &'static Icon) -> El {
    button(
        "sign-in-start",
        label,
        Some(glyph),
        Tone::Primary,
        DesktopState::begin_sign_in,
    )
    .h(BUTTON_H)
    .w_full()
}

/// The logo over what the card is about.
fn heading(title: &str, detail: Option<&'static str>) -> El {
    col()
        .w_full()
        .items_center()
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
        // The name of a server can be long.
        .child(subheading(title).wrap().max_lines(3).align(Align::Center))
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
        .items_center()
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

/// Signed in, but the server does not answer: why, and what can be done.
/// Centered like the sign-in card, also the lines that wrap.
fn reach(s: &DesktopState, reaching: &Reaching) -> El {
    let line = |words: String, ink| {
        text(words)
            .wrap()
            .align(Align::Center)
            .font(font(TypeRole::Caption, 0.0))
            .color(c(ink))
    };
    let trying = reaching.next == Next::Trying;
    let offer = reaching.failure.as_ref().and_then(Unreached::other);
    let mut card = card("Server", heading(&reaching.title(), None));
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
                .children(reaching.may_have_servers().then(|| {
                    button(
                        "reach-servers",
                        "Choose Server",
                        Some(&ICON_MONITOR),
                        Tone::Secondary,
                        DesktopState::choose_server,
                    )
                    .w_full()
                }))
                .children(s.offers_profiles().then(|| {
                    button(
                        "reach-profiles",
                        "Switch Profile",
                        Some(&ICON_USERS),
                        Tone::Secondary,
                        DesktopState::choose_profile,
                    )
                    .w_full()
                }))
                .child(
                    button(
                        "reach-sign-out",
                        "Sign Out",
                        Some(&ICON_LOG_OUT),
                        Tone::Quiet,
                        |s| s.panel = Panel::SignOut,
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
        .gap(space::SM)
        .child(
            col()
                .items_center()
                .gap(space::LINE)
                .child(
                    row()
                        .gap(space::XS)
                        .child(small("By continuing, you agree to"))
                        .child(link(
                            "terms",
                            "Plex's Terms of Service",
                            "https://www.plex.tv/about/privacy-legal/plex-terms-of-service/",
                        )),
                )
                .child(
                    row().gap(space::XS).child(small("and")).child(
                        row()
                            .child(link(
                                "privacy",
                                "Plex's Privacy Policy",
                                "https://www.plex.tv/about/privacy-legal/",
                            ))
                            .child(small(".")),
                    ),
                ),
        )
        .child(small(
            "Multiplex is not affiliated with or endorsed by Plex.",
        ))
}

/// The button of the card while someone signs in on Plex's page, which it opens again.
fn open_again(address: &str) -> El {
    let again = address.to_owned();
    let button = button(
        "sign-in-open",
        "Sign in with Plex",
        Some(&ICON_PLEX),
        Tone::Primary,
        |_| {},
    )
    // It says what it waits for, and still does something.
    .label("Waiting for Plex sign-in. Press to open the page again.")
    .h(BUTTON_H)
    .w_full()
    .chain_on_press(move |s: &mut DesktopState, tx: &mut Tx| {
        s.open_sign_in_page(again.clone(), tx);
    });
    button.child(spun())
}

/// Copies the address of the page: not every system says when no browser opened.
fn link_buttons(s: &DesktopState, address: &str) -> El {
    let copied = s.shared_key.as_deref() == Some(address);
    let (link, shared) = (address.to_owned(), address.to_owned());
    row()
        .w_full()
        .gap(space::SM)
        .child(
            button(
                "sign-in-copy",
                if copied { "Copied" } else { "Copy Link" },
                Some(if copied { &ICON_CHECK } else { &ICON_COPY }),
                Tone::Secondary,
                move |s| s.shared_key = Some(shared.clone()),
            )
            .grow(1.0)
            .flex_basis(0.0)
            .chain_on_press(move |_: &mut DesktopState, tx: &mut Tx| tx.copy(link.clone())),
        )
        .child(
            button(
                "sign-in-cancel",
                "Cancel",
                None,
                Tone::Quiet,
                DesktopState::cancel_sign_in,
            )
            .grow(1.0)
            .flex_basis(0.0),
        )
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
