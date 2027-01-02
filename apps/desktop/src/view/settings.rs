//! The pages of Settings. Appearance has the color scheme and themes. The previews are adapted from T3 Code, MIT. See
//! assets/NOTICE.
use mpx_tokens::{Palette, TypeRole};
use rune::{El, Tx, col, el, icon, row, text};

use super::{
    PILL, a,
    browse::{face, scroller},
    c,
    controls::{Tone, button, icon_button, switch},
    font,
    icons::*,
    shade,
};
use crate::{
    live::Command,
    playback_defaults::PlaybackSetting,
    state::{AddTheme, DesktopState, Menu, Panel, SettingsPage},
    themes::{Appearance, Scheme, Skin, Theme, built_in, color},
    tokens::{palette as p, space, veil},
};

const WIDTH: f32 = space::XL * 34.0 + space::LG;
const GAP: f32 = space::MD;
const FRAME_H: f32 = space::XL * 6.0;
const SWATCH: f32 = space::XL * 2.0 + space::LG;
const ORB: f32 = space::XL * 2.0 + space::XS;
const THEMES_ACROSS: usize = 3;

pub(super) fn page(s: &DesktopState, width: f32) -> El {
    match s.settings_page {
        SettingsPage::Appearance => appearance(s, width.min(WIDTH)),
        SettingsPage::Playback => playback(s, width.min(WIDTH)),
        SettingsPage::Account => account(s, width.min(WIDTH)),
    }
}

/// What titles start with on this computer.
fn playback(s: &DesktopState, w: f32) -> El {
    let auto_play = s.prefs.auto_play;
    let settings = PlaybackSetting::ALL.map(|setting| {
        let choose = button(
            setting.key(),
            setting.value(&s.prefs.playback),
            None,
            Tone::Secondary,
            move |s| s.panel = Panel::Menu(Menu::Playback(setting)),
        )
        .label(format!(
            "{}: {}",
            setting.label(),
            setting.value(&s.prefs.playback)
        ))
        .h(space::XL + space::XS)
        .child(icon(&ICON_CHEVRON_DOWN, space::LG).color(c(p().text_secondary)));
        setting_row(setting.label(), setting.detail()).child(choose)
    });
    let auto = setting_row("Auto Play", Some("Play the next episode when one ends"))
        .key("playback-auto-play")
        .role("switch")
        .label("Auto Play")
        .checked(auto_play)
        .focusable(true)
        .on_press(move |s: &mut DesktopState| s.set_auto_play(!auto_play))
        .child(switch(auto_play));
    settings_page(
        w,
        SettingsPage::Playback,
        vec![
            rows(settings.into_iter().chain([auto])),
            footnote(
                "For this device only. What you pick in the player is used for that video instead.",
            ),
        ],
    )
}

fn setting_row(name: &'static str, detail: Option<&'static str>) -> El {
    let words = col()
        .grow(1.0)
        .min_w(0.0)
        .gap(space::XS / 2.0)
        .child(
            text(name)
                .font(font(TypeRole::Caption, 100.0))
                .color(c(p().text_primary)),
        )
        .children(detail.map(footnote));
    row()
        .w_full()
        .min_h(space::XL * 2.0 + space::SM)
        .items_center()
        .gap(space::LG)
        .px(space::LG)
        .py(space::SM)
        .child(words)
}

fn footnote(line: &'static str) -> El {
    text(line)
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_secondary))
}

/// A page of Settings: its title over `sections`, in a column of width `w`.
fn settings_page(w: f32, page: SettingsPage, sections: Vec<El>) -> El {
    let name = page.label();
    scroller(
        el().w_full().center().child(
            col()
                .key(format!("settings-{}-page", name.to_lowercase()))
                .role("region")
                .label(name)
                .w(w)
                .pt(space::LG)
                .gap(space::XL)
                .child(
                    text(name)
                        .role("heading")
                        .font(font(TypeRole::Title, 200.0))
                        .color(c(p().text_primary)),
                )
                .children(sections),
        ),
    )
}

/// Heads a group of settings.
fn label(line: &'static str) -> El {
    text(line)
        .role("heading")
        .font(font(TypeRole::Caption, 100.0))
        .color(c(p().text_secondary))
}

/// Settings under each other in one box, with a line between them.
fn rows(rows: impl IntoIterator<Item = El>) -> El {
    let line = || {
        el().w_full()
            .h(space::LINE)
            .fill(a(p().text_primary, veil::FAINT))
    };
    let rows = rows.into_iter().enumerate();
    col()
        .w_full()
        .radius(space::MD + space::LINE * 2.0)
        .fill(a(p().surface1, veil::GLASS))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .children(rows.flat_map(|(i, row)| (i > 0).then(line).into_iter().chain([row])))
}

/// Who watches, on which server, and what Plex itself keeps about the account.
fn account(s: &DesktopState, w: f32) -> El {
    let mut sections = vec![];
    if s.profiles.len() > 1 {
        sections.push(col().w_full().gap(GAP).child(label("Profile")).child(tiles(
            s.profiles.iter().map(|profile| profile_tile(s, profile)),
            w,
        )));
    }
    if s.servers.len() > 1 {
        let servers = s.servers.iter().enumerate();
        sections.push(col().w_full().gap(GAP).child(label("Server")).child(tiles(
            servers.map(|(i, server)| server_tile(s, i, &server.name)),
            w,
        )));
    }
    let account = s.account.as_ref();
    let value = |value: &str| {
        text(value.to_owned())
            .shrink()
            .min_w(0.0)
            .font(font(TypeRole::Caption, 0.0))
            .color(c(p().text_secondary))
            .truncate()
    };
    let link = |key: &'static str, name: &'static str, detail: Option<&str>, url: &'static str| {
        setting_row(name, None)
            .key(key)
            .role("link")
            .label(name)
            .focusable(true)
            .hover_group()
            .on_press(move |s: &mut DesktopState, tx: &mut Tx| {
                if let Err(error) = tx.open_url(url) {
                    s.status = format!("Could not open the browser. {error} Visit {url} yourself.");
                }
            })
            .children(detail.map(value))
            .child(
                icon(&ICON_EXTERNAL, space::LG)
                    .color(c(p().text_tertiary))
                    .group_color(c(p().text_primary)),
            )
    };
    let email = account.and_then(|account| account.email.as_deref());
    let email = email.map(|email| setting_row("E-mail", None).child(value(email)));
    let pass = match account.and_then(|account| account.pass()) {
        Some(pass) => link(
            "settings-plex-pass",
            "Plex Pass",
            // Plex does not always say which one it is.
            Some(pass).filter(|pass| *pass != "Plex Pass"),
            "https://clients.plex.tv/subscription",
        ),
        None => link(
            "settings-plex-pass",
            "Get Plex Pass",
            None,
            "https://www.plex.tv/plans/",
        ),
    };
    let links = [
        pass,
        link(
            "settings-plex-account",
            "Plex Account",
            None,
            "https://app.plex.tv/desktop/#!/settings/account",
        ),
        link(
            "settings-plex-billing",
            "Plex Billing",
            None,
            "https://clients.plex.tv/users/payments",
        ),
    ];
    sections.push(
        col()
            .w_full()
            .gap(GAP)
            .child(label("Plex"))
            .child(rows(email.into_iter().chain(links))),
    );
    settings_page(w, SettingsPage::Account, sections)
}

fn appearance(s: &DesktopState, w: f32) -> El {
    let mut cards = vec![card(
        s,
        "multiplex",
        "Multiplex",
        Appearance::ALL
            .map(|side| (side, None, Skin::standard(side)))
            .to_vec(),
        None,
    )];
    cards.extend(built_in().iter().map(|pair| {
        let sides = Appearance::ALL.map(|side| choice(pair.theme(side)));
        card(s, &pair.name, &pair.name, sides.to_vec(), None)
    }));
    let saved = s.prefs.themes.saved.iter();
    cards.extend(
        saved.map(|theme| card(s, &theme.id, &theme.name, vec![choice(theme)], Some(theme))),
    );

    let across = THEMES_ACROSS as f32;
    let card_w = ((w - space::SM * (across - 1.0)) / across).floor();
    let scheme_w = ((w - GAP * 2.0) / 3.0).floor();
    let scheme = col().w_full().gap(GAP).child(label("Color scheme")).child(
        row()
            .key("color-scheme")
            .role("radiogroup")
            .label("Color scheme")
            .gap(GAP)
            .children(Scheme::ALL.map(|scheme| scheme_card(s, scheme, scheme_w))),
    );
    let add = button(
        "add-theme",
        "Add theme",
        Some(&ICON_PLUS),
        Tone::Secondary,
        |s| s.panel = Panel::AddTheme(Box::<AddTheme>::default()),
    )
    .h(space::XL + space::XS);
    let themes = col()
        .w_full()
        .gap(GAP)
        .child(
            row()
                .w_full()
                .items_center()
                .justify_between()
                .child(label("Themes"))
                .child(add),
        )
        .child(
            row()
                .key("theme-cards")
                .w_full()
                .flex_wrap()
                .gap(space::SM)
                .children(cards.into_iter().map(|card| card.w(card_w))),
        )
        .child(footnote(
            "Choose a light and dark palette independently. System follows your device.",
        ));
    let mut sections = vec![scheme, themes];
    sections.push(
        col()
            .w_full()
            .gap(space::XS)
            .child(label("About"))
            .child(footnote(concat!(
                "Multiplex ",
                env!("CARGO_PKG_VERSION"),
                " for desktop"
            ))),
    );
    settings_page(w, SettingsPage::Appearance, sections)
}

/// Choices in two columns.
fn tiles(tiles: impl Iterator<Item = El>, w: f32) -> El {
    let each = ((w - space::SM) / 2.0).floor();
    row()
        .w_full()
        .flex_wrap()
        .gap(space::SM)
        .children(tiles.map(|tile| tile.w(each)))
}

/// One of several, with a check on the one in use.
fn tile(key: String, name: &str, active: bool, lead: El, detail: Option<&str>) -> El {
    row()
        .key(key)
        .role("radio")
        .label(name.to_owned())
        .checked(active)
        .focusable(true)
        .items_center()
        .gap(space::MD)
        .px(space::MD)
        .py(space::SM + space::XS / 2.0)
        .radius(space::MD)
        .fill(a(p().surface1, veil::GLASS))
        .border(
            space::LINE,
            a(
                p().text_primary,
                if active { veil::GLASS } else { veil::SOFT },
            ),
        )
        .hover_fill(c(p().surface2))
        .child(lead)
        .child(
            text(name.to_owned())
                .grow(1.0)
                .min_w(0.0)
                .font(font(TypeRole::Caption, if active { 100.0 } else { 0.0 }))
                .color(c(p().text_primary))
                .truncate(),
        )
        .children(detail.map(|detail| {
            text(detail.to_owned())
                .font(font(TypeRole::Overline, 0.0))
                .color(c(p().text_secondary))
        }))
        .children(active.then(|| icon(&ICON_CHECK, space::LG).color(c(p().text_primary))))
}

pub(super) fn profile_tile(s: &DesktopState, profile: &crate::net::Profile) -> El {
    let active = s.current_profile() == Some(profile.uuid.as_str());
    let chosen = profile.clone();
    let face = face(s, &profile.title, profile.thumb.as_deref(), space::XL);
    tile(
        format!("settings-profile-{}", profile.uuid),
        &profile.title,
        active,
        face,
        profile.protected.then_some("PIN"),
    )
    .on_press(move |s: &mut DesktopState| {
        if active {
            s.panel = Panel::Closed;
        } else {
            s.switch_profile(chosen.clone())
        }
    })
}

fn server_tile(s: &DesktopState, index: usize, name: &str) -> El {
    let active = s.active_server == Some(index);
    let lead = icon(&ICON_MONITOR, space::LG).color(c(p().text_secondary));
    tile(format!("settings-server-{index}"), name, active, lead, None).on_press(
        move |s: &mut DesktopState| {
            if !active {
                s.send(Command::Switch(index))
            }
        },
    )
}

type Choice = (Appearance, Option<String>, Skin);

fn choice(theme: &Theme) -> Choice {
    (theme.appearance, Some(theme.id.clone()), theme.skin())
}

fn scheme_card(s: &DesktopState, scheme: Scheme, w: f32) -> El {
    let on = s.prefs.scheme == scheme;
    let pad = space::SM;
    let frame_w = w - (pad + space::LINE) * 2.0;
    let skin = |side| s.prefs.themes.skin(side);
    let frame = el()
        .size(frame_w, FRAME_H)
        .radius(space::SM + space::XS / 2.0)
        .clip_rounded(space::SM + space::XS / 2.0);
    let frame = match scheme {
        Scheme::Light => frame.child(wireframe(skin(Appearance::Light), frame_w)),
        Scheme::Dark => frame.child(wireframe(skin(Appearance::Dark), frame_w)),
        // Half of each, so System shows both sides it can follow.
        Scheme::System => {
            let half = frame_w / 2.0;
            let side = |x: f32, skin| {
                el().absolute(x, 0.0)
                    .size(half - space::LINE, FRAME_H)
                    .clip_rounded(0.0)
                    .child(wireframe(skin, frame_w).absolute(-x, 0.0))
            };
            frame
                .child(side(0.0, skin(Appearance::Light)))
                .child(side(half + space::LINE, skin(Appearance::Dark)))
        }
    };
    let label = match scheme {
        Scheme::System => "Follow the system appearance",
        Scheme::Light => "Use light mode",
        Scheme::Dark => "Use dark mode",
    };
    col()
        .key(format!("scheme-{}", scheme.label().to_lowercase()))
        .role("radio")
        .label(label)
        .checked(on)
        .focusable(true)
        .on_press(move |s: &mut DesktopState| s.set_scheme(scheme))
        .w(w)
        .items_center()
        .gap(space::SM)
        .padding(pad)
        .radius(space::MD + space::LINE * 2.0)
        .fill(a(p().surface1, veil::GLASS))
        .hover_fill(c(p().surface2))
        .border(
            space::LINE,
            if on {
                c(p().text_tertiary)
            } else {
                a(p().text_primary, veil::SOFT)
            },
        )
        .child(frame)
        .child(
            text(scheme.label())
                .font(font(TypeRole::Overline, 100.0))
                .color(c(if on {
                    p().text_primary
                } else {
                    p().text_secondary
                })),
        )
}

/// How strongly each poster of a shelf takes the theme's accent, so a row looks like films.
const POSTER_TINTS: [f32; 5] = [0.30, 0.62, 0.18, 0.44, 0.26];
/// The poster in focus: one the System card's split shows half of on either side.
const FOCUSED: usize = 1;

/// A miniature of Home in a theme: the sidebar, then shelves of posters with one title in focus.
/// The same picture as on the web.
fn wireframe(skin: Skin, w: f32) -> El {
    let (page, side) = (skin.page, skin.sidebar);
    let h = FRAME_H;
    let line = a(page.text_primary, veil::TRACK / 2.0);
    let bar = |x: f32, y: f32, bw: f32, fill: rune::Color| {
        el().absolute(x, y)
            .size(bw, space::XS)
            .radius(space::XS / 2.0)
            .fill(fill)
    };
    let side_w = (w * 0.22).round();
    let inset = w * 0.03;
    let row_h = space::LG;
    let links = [0.75, 0.6, 0.85]
        .into_iter()
        .enumerate()
        .map(|(i, length)| {
            let open = i == 0;
            let ink = a(side.text_primary, if open { 0.8 } else { 0.35 });
            let mark = space::XS + space::LINE;
            el().absolute(inset, inset + (row_h + space::XS) * i as f32)
                .size(side_w - inset * 2.0, row_h)
                .radius(space::XS + space::LINE)
                .fill(if open {
                    c(side.surface2)
                } else {
                    a(side.surface2, 0.0)
                })
                .child(
                    el().absolute(space::XS, (row_h - mark) / 2.0)
                        .size(mark, mark)
                        .radius(space::LINE * 2.0)
                        .fill(ink),
                )
                .child(bar(
                    space::MD + space::LINE * 2.0,
                    (row_h - space::XS) / 2.0,
                    (side_w - inset * 2.0 - space::LG - space::XS) * length,
                    ink,
                ))
        });
    let account = space::SM;
    let account_y = h - inset - account;
    let left = w * 0.27;
    let poster_w = (w * 0.139).round();
    let step = poster_w + w * 0.029;
    let shelf = |top: f32, from: usize, focus: bool| {
        let y = h * top;
        let posters_y = y + space::XS + space::SM;
        let poster_h = (poster_w * 1.5).round();
        (0..POSTER_TINTS.len())
            .flat_map(move |i| {
                let tint = POSTER_TINTS[(i + from) % POSTER_TINTS.len()];
                let shade = |amount| c(color::blend(page.surface1, page.accent, amount));
                let x = left + step * i as f32;
                let on = focus && i == FOCUSED;
                let radius = space::XS + space::LINE;
                let ring = on.then(|| {
                    let out = space::LINE * 3.0;
                    el().absolute(x - out, posters_y - out)
                        .size(poster_w + out * 2.0, poster_h + out * 2.0)
                        .radius(radius + out)
                        .border(space::LINE * 2.0, c(page.accent))
                });
                let poster = el()
                    .absolute(x, posters_y)
                    .size(poster_w, poster_h)
                    .radius(radius)
                    .linear_gradient(
                        std::f32::consts::PI,
                        [(0.0, shade(tint)), (1.0, shade(tint / 3.0))],
                    )
                    .border(space::LINE, line);
                let caption = bar(
                    x,
                    posters_y + poster_h + space::XS + space::LINE * 2.0,
                    poster_w * if on { 0.9 } else { 0.65 },
                    if on { c(page.text_primary) } else { line },
                );
                ring.into_iter().chain([poster, caption])
            })
            .chain([bar(left, y, w * 0.24, a(page.text_primary, 0.55))])
            .collect::<Vec<_>>()
    };
    el().size(w, h)
        .inert()
        .fill(c(page.canvas))
        .child(
            el().absolute(0.0, 0.0)
                .size(side_w, h)
                .fill(c(side.surface1)),
        )
        .child(el().absolute(side_w, 0.0).size(space::LINE, h).fill(line))
        .children(links)
        .child(
            el().absolute(inset + space::XS, account_y)
                .size(account, account)
                .radius(PILL)
                .fill(c(page.accent)),
        )
        .child(bar(
            inset + space::LG,
            account_y + (account - space::XS) / 2.0,
            side_w * 0.35,
            line,
        ))
        .children(shelf(0.09, 0, true))
        .children(shelf(0.72, 2, false))
}

fn card(s: &DesktopState, id: &str, name: &str, sides: Vec<Choice>, saved: Option<&Theme>) -> El {
    let remove = saved.map(|theme| {
        let theme = theme.clone();
        icon_button(
            format!("theme-remove-{}", theme.id),
            format!("Remove {}", theme.name),
            &ICON_TRASH,
            move |s| s.panel = Panel::RemoveTheme(theme.clone()),
        )
    });
    col()
        .key(format!("theme-{id}"))
        .role("group")
        .label(name.to_owned())
        .radius(space::MD + space::LINE * 2.0)
        .fill(a(p().surface1, veil::GLASS))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(
            row()
                .w_full()
                .h(space::XL * 4.0 + space::SM)
                .items_center()
                .justify_center()
                .gap(space::MD)
                .children(
                    sides
                        .into_iter()
                        .map(|(side, id, skin)| swatch(s, name, side, id, skin)),
                ),
        )
        .child(
            row()
                .w_full()
                .h(space::XL + space::SM)
                .items_center()
                .gap(space::SM)
                .px(space::MD)
                .pb(space::SM)
                .child(
                    text(name.to_owned())
                        .grow(1.0)
                        .min_w(0.0)
                        .font(font(TypeRole::Caption, 100.0))
                        .color(c(p().text_primary))
                        .truncate(),
                )
                .children(remove),
        )
}

/// One side of a theme, chosen for light or dark mode on its own.
fn swatch(s: &DesktopState, name: &str, side: Appearance, id: Option<String>, skin: Skin) -> El {
    let on = s.prefs.themes.chosen(side) == id.as_deref();
    let key = id.clone().unwrap_or_else(|| side.name().to_owned());
    let mut swatch = el()
        .key(format!("swatch-{key}"))
        .role("radio")
        .label(format!("Use {name} for {} mode", side.name()))
        .help(format!("Use for {} mode", side.name()))
        .checked(on)
        .focusable(true)
        .on_press(move |s: &mut DesktopState| s.choose_theme(side, id.clone()))
        .size(SWATCH, SWATCH)
        .radius(PILL)
        .center()
        .child(orb(side, &skin.page));
    if on {
        let badge = space::LG + space::XS;
        swatch = swatch
            .border(space::LINE * 2.0, c(p().text_tertiary))
            .child(
                el().pin(None, None, Some(0.0), Some(0.0))
                    .size(badge, badge)
                    .radius(PILL)
                    .center()
                    .fill(c(p().canvas))
                    .border(space::LINE, a(p().text_primary, veil::SOFT))
                    .child(
                        icon(
                            match side {
                                Appearance::Light => &ICON_SUN,
                                Appearance::Dark => &ICON_MOON,
                            },
                            space::MD,
                        )
                        .color(c(p().text_primary)),
                    ),
            );
    }
    swatch
}

/// A ball lit by a theme's accent. The canvas stays dominant, so light and dark never read alike.
fn orb(side: Appearance, page: &Palette) -> El {
    let standard = Skin::standard(side).page;
    let (accent_at, action_at, middle) = match side {
        Appearance::Light => ([0.72, 0.22], [0.18, 0.82], 0.72),
        Appearance::Dark => ([0.28, 0.78], [0.82, 0.18], 0.62),
    };
    let fill = || {
        el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
            .radius(PILL)
    };
    el().size(ORB, ORB)
        .radius(PILL)
        .clip_rounded(ORB / 2.0)
        .fill(c(color::blend(standard.canvas, page.canvas, 0.8)))
        .shadow(space::LINE, space::XS, shade(veil::TRACK))
        .child(fill().radial_gradient(
            action_at,
            ORB * 0.55,
            [(0.0, a(page.accent, 0.45)), (1.0, a(page.accent, 0.0))],
        ))
        .child(fill().radial_gradient(
            accent_at,
            ORB * 0.7,
            [
                (0.0, c(page.accent)),
                (0.48, a(page.accent, middle)),
                (1.0, a(page.accent, 0.0)),
            ],
        ))
        .child(fill().border(space::LINE, a(page.text_primary, veil::SOFT)))
}
