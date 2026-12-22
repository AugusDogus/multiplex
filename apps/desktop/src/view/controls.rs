//! Buttons, menu rows and artwork boxes shared by every screen.
use mpx_tokens::{Rgba8, TypeRole};
use rune::{El, Icon, Pixels, SurfaceFit, el, icon, row, text};

use super::{ICON_CHECK, PILL, PRESS_SCALE, a, c, font, shade, spinner};
use crate::{
    state::DesktopState,
    tokens::{self, focus_outline_width, palette as p, space, veil},
};

/// Height of every button in a page's action row.
pub(super) const BUTTON_H: f32 = space::XL + space::LG;
/// Height of toolbar and sheet buttons.
pub(super) const PILL_H: f32 = space::XL + space::SM;

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Tone {
    /// The one action the page is for.
    Primary,
    Secondary,
    Quiet,
}

/// Page-level button. Every tone has the same height and padding, so a row of them lines up.
pub(super) fn button(
    key: impl Into<String>,
    label: impl Into<String>,
    glyph: Option<&'static Icon>,
    tone: Tone,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    let ink = match tone {
        Tone::Primary => p().on_accent,
        Tone::Secondary => p().text_primary,
        Tone::Quiet => p().text_secondary,
    };
    let base = row()
        .key(key.into())
        .role("button")
        .label(label.clone())
        .focusable(true)
        .on_press(press)
        .h(BUTTON_H)
        .items_center()
        .justify_center()
        .gap(space::SM)
        .px(space::LG + space::XS)
        .radius(PILL)
        .press_scale(PRESS_SCALE);
    match tone {
        Tone::Primary => base
            .fill(c(p().text_primary))
            .hover_fill(a(p().text_primary, veil::SCRIM)),
        Tone::Secondary => base
            .fill(c(p().surface2))
            .border(space::LINE, a(p().text_primary, veil::SOFT))
            .hover(c(p().surface3)),
        Tone::Quiet => base.hover(c(p().surface2)),
    }
    .children(glyph.map(|glyph| icon(glyph, space::LG + space::XS / 2.0).color(c(ink))))
    .child(
        text(label)
            .font(font(TypeRole::Caption, 200.0))
            .color(c(ink))
            .truncate(),
    )
}

/// Keyboard ring around the button that Enter presses.
pub(super) fn ringed(button: El, focused: bool) -> El {
    if focused {
        button.outline(focus_outline_width(), space::XS / 2.0, c(p().accent))
    } else {
        button
    }
}

/// Toolbar and sheet button.
pub(super) fn action(
    key: impl Into<String>,
    label: impl Into<String>,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    row()
        .key(key.into())
        .role("button")
        .label(label.clone())
        .focusable(true)
        .on_press(press)
        .h(PILL_H)
        .items_center()
        .justify_center()
        .px(space::LG)
        .radius(PILL)
        .fill(a(p().surface1, veil::SCRIM))
        .border(space::LINE, a(p().text_primary, veil::RAISED))
        .hover(c(p().surface3))
        .child(
            text(label)
                .font(font(TypeRole::Caption, 200.))
                .color(c(p().text_primary))
                .truncate(),
        )
}

/// Round icon-only button.
pub(super) fn icon_button(
    key: impl Into<String>,
    label: impl Into<String>,
    glyph: &'static Icon,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    el().key(key.into())
        .role("button")
        .label(label.clone())
        .help(label)
        .focusable(true)
        .on_press(press)
        .size(PILL_H, PILL_H)
        .radius(PILL)
        .center()
        .hover(c(p().surface3))
        .press_scale(PRESS_SCALE)
        .child(icon(glyph, space::LG).color(c(p().text_secondary)))
}

/// Disables a button and dims it, unless `on`.
pub(super) fn enabled(button: El, on: bool) -> El {
    if on {
        button
    } else {
        button.disabled(true).opacity(veil::TRACK * 2.0)
    }
}

/// Covers a button's label with a spinner while its action runs, so the button keeps its size.
pub(super) fn busy(button: El) -> El {
    button.disabled(true).child(
        el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
            .radius(PILL)
            .center()
            .fill(c(p().surface2))
            .child(spinner(space::LG).color(c(p().text_primary))),
    )
}

/// What a menu row shows before its label. The column keeps its width, so labels line up.
#[derive(Clone, Copy)]
pub(super) enum Lead {
    /// One of several choices, checked when it is the current one.
    Choice(bool),
    Icon(&'static Icon),
}

/// Borderless row in a menu or sheet.
pub(super) fn menu_row(
    key: impl Into<String>,
    lead: Lead,
    label: impl Into<String>,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    let selected = matches!(lead, Lead::Choice(true));
    let glyph = match lead {
        Lead::Choice(true) => Some((&ICON_CHECK, p().text_primary)),
        Lead::Choice(false) => None,
        Lead::Icon(glyph) => Some((glyph, p().text_secondary)),
    };
    let row = row()
        .key(key.into())
        .role("button")
        .label(label.clone())
        .focusable(true)
        .on_press(press)
        .w_full()
        .min_h(BUTTON_H)
        .items_center()
        .gap(space::MD)
        .px(space::MD)
        .py(space::SM)
        .radius(tokens::tile_radius())
        .hover(c(p().surface2))
        .child(
            el().size(space::LG, space::LG)
                .children(glyph.map(|(glyph, ink)| icon(glyph, space::LG).color(c(ink)))),
        )
        .child(
            text(label)
                .grow(1.0)
                .min_w(0.0)
                .font(font(
                    TypeRole::Caption,
                    if selected { 200.0 } else { 100.0 },
                ))
                .color(c(p().text_primary))
                .truncate(),
        );
    match lead {
        Lead::Choice(checked) => row.checked(checked).fill(if checked {
            c(p().surface3)
        } else {
            a(p().surface3, 0.0)
        }),
        Lead::Icon(_) => row,
    }
}

/// Artwork for a tile, or an icon when the server has none for it.
pub(super) enum Art {
    Image(Pixels),
    Missing(&'static Icon),
}

/// Rounded artwork box with a hairline edge. The hairline is its own layer, so callers can put
/// badges and progress under it.
pub(super) fn art_box(art: &Art, w: f32, h: f32) -> El {
    let base = el()
        .size(w, h)
        .radius(tokens::tile_radius())
        .clip_rounded(tokens::tile_radius());
    match art {
        Art::Image(pixels) => base.pixels_fit(pixels, SurfaceFit::Fill),
        Art::Missing(glyph) => base
            .fill(c(p().surface2))
            .center()
            .child(icon(glyph, w.min(h) * 0.3).color(c(p().text_tertiary))),
    }
}

pub(super) fn card_shadow(e: El) -> El {
    e.shadow(space::XS, space::MD, shade(veil::GLASS))
}

/// Playback progress in `track`, which carries its own width and fill.
pub(super) fn progress_bar(percent: u8, track: El, fill: Rgba8) -> El {
    track.h(space::XS).radius(PILL).child(
        el().w_frac(f32::from(percent) / 100.0)
            .h_full()
            .radius(PILL)
            .fill(c(fill)),
    )
}
