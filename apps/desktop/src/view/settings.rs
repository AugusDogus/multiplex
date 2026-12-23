//! Appearance settings: color scheme and themes. The previews are adapted from T3 Code, MIT. See
//! assets/NOTICE.
use mpx_tokens::{Palette, Rgba8, TypeRole};
use rune::{El, col, el, icon, row, text};

use super::{
    PILL, a,
    browse::scroller,
    c,
    controls::{Tone, button, icon_button},
    font,
    icons::*,
    shade,
};
use crate::{
    state::{AddTheme, DesktopState, Panel},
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
    let w = width.min(WIDTH);
    let label = |line: &'static str| {
        text(line)
            .role("heading")
            .font(font(TypeRole::Caption, 100.0))
            .color(c(p().text_secondary))
    };
    let title = text("Appearance")
        .role("heading")
        .font(font(TypeRole::Title, 200.0))
        .color(c(p().text_primary));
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
    scroller(
        el().w_full().center().child(
            col()
                .key("settings-appearance-page")
                .role("region")
                .label("Appearance")
                .w(w)
                .pt(space::LG)
                .gap(space::XL)
                .child(title)
                .child(
                    col().w_full().gap(GAP).child(label("Color scheme")).child(
                        row()
                            .key("color-scheme")
                            .role("radiogroup")
                            .label("Color scheme")
                            .gap(GAP)
                            .children(Scheme::ALL.map(|scheme| scheme_card(s, scheme, scheme_w))),
                    ),
                )
                .child(
                    col()
                        .w_full()
                        .gap(GAP)
                        .child(
                            row()
                                .w_full()
                                .items_center()
                                .justify_between()
                                .child(label("Themes"))
                                .child(
                                    button(
                                        "add-theme",
                                        "Add theme",
                                        Some(&ICON_PLUS),
                                        Tone::Secondary,
                                        |s| {
                                            s.panel =
                                                Panel::AddTheme(Box::<AddTheme>::default())
                                        },
                                    )
                                    .h(space::XL + space::XS),
                                ),
                        )
                        .child(
                            row()
                                .key("theme-cards")
                                .w_full()
                                .flex_wrap()
                                .gap(space::SM)
                                .children(cards.into_iter().map(|card| card.w(card_w))),
                        )
                        .child(
                            text("Choose a light and dark palette independently. System follows your device.")
                                .font(font(TypeRole::Overline, 0.0))
                                .color(c(p().text_secondary)),
                        ),
                ),
        ),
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

/// A miniature of the app in a theme: sidebar, page, floating panel and field.
fn wireframe(skin: Skin, w: f32) -> El {
    let page = skin.page;
    let h = FRAME_H;
    let line = a(page.text_secondary, veil::TRACK);
    let block = |x: f32, y: f32, bw: f32, bh: f32, fill: rune::Color| {
        el().absolute(x * w, y * h)
            .size(bw * w, bh * h)
            .radius((bh * h / 2.0).min(space::SM))
            .fill(fill)
    };
    let island_row = |i: usize, dot: Rgba8| {
        row()
            .items_center()
            .gap(space::XS)
            .child(
                el().size(space::XS, space::XS)
                    .radius(PILL)
                    .fill(a(dot, veil::GLASS)),
            )
            .child(el().w(w * 0.09).h(space::XS).radius(space::XS).fill(line))
            .key(format!("row-{i}"))
    };
    el().size(w, h)
        .inert()
        .fill(c(page.canvas))
        .child(
            el().absolute(0.0, 0.0)
                .size(w * 0.22, h)
                .fill(c(skin.sidebar.surface1)),
        )
        .child(el().absolute(w * 0.22, 0.0).size(space::LINE, h).fill(line))
        .child(block(0.03, 0.08, 0.16, 0.08, c(page.surface1)).border(space::LINE, line))
        .child(block(0.03, 0.22, 0.16, 0.07, c(page.surface2)))
        .child(block(0.03, 0.32, 0.16, 0.07, a(page.surface4, 0.7)))
        .child(block(0.03, 0.42, 0.16, 0.07, a(page.surface4, 0.5)))
        .child(block(0.48, 0.11, 0.24, 0.09, c(page.surface4)))
        .child(block(0.27, 0.28, 0.34, 0.05, line))
        .child(block(0.27, 0.38, 0.26, 0.05, line))
        .child(
            block(0.26, 0.77, 0.68, 0.15, c(page.surface1))
                .border(space::LINE, line)
                .items_center()
                .justify_between()
                .px(space::SM)
                .child(
                    el().w(w * 0.21)
                        .h(space::XS + space::LINE)
                        .radius(space::XS)
                        .fill(line),
                )
                .child(
                    el().size(space::MD, space::MD)
                        .radius(PILL)
                        .fill(c(page.accent)),
                ),
        )
        .child(
            col()
                .absolute(w * 0.75, h * 0.08)
                .size(w * 0.2, h * 0.46)
                .radius(space::SM + space::XS / 2.0)
                .fill(c(page.surface1))
                .border(space::LINE, line)
                .justify_around()
                .px(space::SM)
                .children(
                    [page.sync_active, page.accent, page.warning]
                        .into_iter()
                        .enumerate()
                        .map(|(i, dot)| island_row(i, dot)),
                ),
        )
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
