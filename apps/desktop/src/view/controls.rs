//! Buttons, menus, dialogs, fields and artwork boxes shared by every screen.
use mpx_tokens::{Rgba8, TypeRole};
use rune::{
    Align, El, Icon, Pixels, Side, SurfaceFit, TextEdit, col, el, icon, row, text, text_input,
};

use super::icons::{ICON_CHECK, ICON_CLOSE};
use super::{PILL, PRESS_SCALE, a, c, font, shade, spinner, subheading};
use crate::{
    state::DesktopState,
    tokens::{self, focus_outline_width, palette as p, space, veil},
};

/// Height of the one action a page is for.
pub(super) const BUTTON_H: f32 = space::XL + space::MD;
/// Height of every other button.
pub(super) const CONTROL_H: f32 = space::XL + space::SM;
pub(super) const MENU_ROW_H: f32 = space::XL + space::XS;
/// Width of a dialog with a short form or list, as Web's `max-w-md`.
pub(super) const DIALOG_W: f32 = space::XL * 18.0 + space::LG;

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Tone {
    /// The one action the page is for.
    Primary,
    Secondary,
    Quiet,
}

/// Text button with an optional glyph before its label.
pub(super) fn button(
    key: impl Into<String>,
    label: impl Into<String>,
    glyph: Option<&'static Icon>,
    tone: Tone,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    let (ink, glyph_ink) = match tone {
        Tone::Primary => (p().on_accent, p().on_accent),
        Tone::Secondary => (p().text_primary, p().text_secondary),
        Tone::Quiet => (p().text_secondary, p().text_secondary),
    };
    let base = row()
        .key(key.into())
        .role("button")
        .label(label.clone())
        .focusable(true)
        .on_press(press)
        .h(CONTROL_H)
        .items_center()
        .justify_center()
        .gap(space::SM)
        .px(space::MD)
        .radius(tokens::tile_radius())
        .press_scale(PRESS_SCALE);
    toned(base, tone)
        .children(glyph.map(|glyph| icon(glyph, space::LG).color(c(glyph_ink))))
        .child(
            text(label)
                .font(font(TypeRole::Caption, 100.0))
                .color(c(ink))
                .truncate(),
        )
}

fn toned(base: El, tone: Tone) -> El {
    match tone {
        Tone::Primary => base
            .fill(c(p().accent))
            .hover_fill(a(p().accent, veil::SCRIM)),
        Tone::Secondary => base
            .fill(a(p().surface2, veil::GLASS))
            .border(space::LINE, a(p().text_primary, veil::RAISED))
            .hover_fill(c(p().surface3)),
        Tone::Quiet => base.hover(c(p().surface2)),
    }
}

/// Keyboard ring around the button that Enter presses.
pub(super) fn ringed(button: El, focused: bool) -> El {
    if focused {
        button.outline(focus_outline_width(), space::XS / 2.0, c(p().accent))
    } else {
        button
    }
}

/// Bordered square button with only a glyph.
pub(super) fn square_button(
    key: impl Into<String>,
    label: impl Into<String>,
    glyph: &'static Icon,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    toned(
        glyph_button(key, label, glyph, press).radius(tokens::tile_radius()),
        Tone::Secondary,
    )
}

/// Borderless button with only a glyph.
pub(super) fn icon_button(
    key: impl Into<String>,
    label: impl Into<String>,
    glyph: &'static Icon,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    glyph_button(key, label, glyph, press)
        .radius(tokens::tile_radius())
        .hover(c(p().surface3))
}

fn glyph_button(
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
        .size(CONTROL_H, CONTROL_H)
        .center()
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
    button.disabled(true).child(spun())
}

/// The spinner over the label of a button.
pub(super) fn spun() -> El {
    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .radius(tokens::tile_radius())
        .center()
        .fill(c(p().surface2))
        .child(spinner(space::LG).color(c(p().text_primary)))
}

/// Row in a menu. The caller adds what it does.
pub(super) fn menu_item(
    key: impl Into<String>,
    glyph: Option<&'static Icon>,
    label: impl Into<String>,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    menu_row(key, label.clone(), press)
        .children(glyph.map(|glyph| icon(glyph, space::LG).color(c(p().text_secondary))))
        .child(menu_label(label))
}

pub(super) fn menu_row(
    key: impl Into<String>,
    label: impl Into<String>,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    row()
        .key(key.into())
        .role("menuitem")
        .label(label.into())
        .focusable(true)
        .on_press(press)
        .w_full()
        .min_h(MENU_ROW_H)
        .items_center()
        .gap(space::SM)
        .px(space::SM)
        .radius(space::SM - space::XS / 2.0)
        .hover(a(p().text_primary, veil::SOFT))
}

/// Menu row that takes something away, in the color of a warning.
pub(super) fn menu_removal(
    key: impl Into<String>,
    glyph: &'static Icon,
    label: &str,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let ink = c(p().live);
    menu_row(key, label, press)
        .child(icon(glyph, space::LG).color(ink))
        .child(menu_label(label).color(ink))
}

pub(super) fn menu_label(label: impl Into<String>) -> El {
    text(label.into())
        .grow(1.0)
        .min_w(0.0)
        .font(font(TypeRole::Caption, 0.0))
        .color(c(p().text_primary))
        .truncate()
}

/// Menu row that is one of several choices. The check column keeps labels lined up.
pub(super) fn menu_choice(
    key: impl Into<String>,
    checked: bool,
    label: impl Into<String>,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    row()
        .key(key.into())
        .role("menuitemradio")
        .label(label.clone())
        .checked(checked)
        .focusable(true)
        .on_press(press)
        .w_full()
        .min_h(MENU_ROW_H)
        .items_center()
        .gap(space::XS)
        .px(space::SM)
        .radius(space::SM - space::XS / 2.0)
        .hover(a(p().text_primary, veil::SOFT))
        .child(
            el().size(space::LG, space::LG)
                .children(checked.then(|| icon(&ICON_CHECK, space::LG).color(c(p().text_primary)))),
        )
        .child(menu_label(label))
}

pub(super) fn separator() -> El {
    el().w_full()
        .h(space::LINE)
        .my(space::XS)
        .fill(a(p().text_primary, veil::FAINT))
}

/// Translucent card that floats over the page.
pub(super) fn floating(e: El, radius: f32) -> El {
    e.radius(radius)
        .fill(a(p().surface1, veil::SCRIM))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(p().text_primary, veil::RAISED))
        .shadow(space::SM, space::XL, shade(veil::GLASS))
}

/// Menu beside the control keyed `anchor`. Mount it at the root, so no scroll area clips it.
pub(super) fn menu(anchor: &str, side: Side, align: Align, label: &str, rows: Vec<El>) -> El {
    sized_menu(anchor, side, align, label, None, None, rows)
}

/// [`menu`] of a fixed width, and maybe height, for one whose rows change while it is open. `back` leads out of a list
/// inside it, and stays while the list scrolls.
pub(super) fn sized_menu(
    anchor: &str,
    side: Side,
    align: Align,
    label: &str,
    size: Option<(f32, Option<f32>)>,
    back: Option<El>,
    rows: Vec<El>,
) -> El {
    let list = col()
        .key("menu-rows")
        .max_h(space::XL * 22.0)
        .min_h(0.0)
        .shrink()
        .scroll(rune::ScrollSpec::default())
        .padding(space::XS);
    let (list, height) = match size {
        Some((width, Some(height))) => (list.w(width).grow(1.0), Some(height)),
        Some((width, None)) => (list.w(width), None),
        None => (list.min_w(space::XL * 5.0), None),
    };
    let card = match height {
        Some(height) => col().h(height),
        None => col(),
    };
    // A scroll area gives up its width to what holds it, so a row around it asks for all of it.
    row()
        .key("menu")
        .role("menu")
        .label(label.to_owned())
        .modal(true, DesktopState::dismiss_panel)
        // A list longer than the room beside its button scrolls instead of leaving the window.
        .anchored_fit(anchor, side, align, space::XS)
        .child(floating(
            card.min_h(0.0)
                .children(back.map(|back| {
                    let back = col().w_full().px(space::XS).pt(space::XS).child(back);
                    back.child(separator().mb(0.0))
                }))
                .child(list.children(rows)),
            tokens::tile_radius(),
        ))
}

/// Dims and blurs the page behind a dialog. Pressing it closes the dialog.
pub(super) fn dialog_backdrop() -> El {
    el().key("dialog-backdrop")
        .pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .fill(shade(veil::GLASS))
        .backdrop_blur(space::SM)
        .on_background_press(DesktopState::dismiss_panel)
}

pub(super) struct Dialog {
    pub label: String,
    pub title: String,
    pub description: Option<String>,
    pub width: f32,
    pub body: Vec<El>,
    /// Buttons on a raised strip under the body.
    pub footer: Vec<El>,
}

/// Centered dialog with a title, a scrolling body and an optional footer.
pub(super) fn dialog(d: Dialog) -> El {
    let pad = space::XL;
    let header = col()
        .w_full()
        .gap(space::XS)
        .px(pad)
        .pt(pad)
        .pb(space::LG)
        .child(subheading(d.title).pr(space::XL))
        .children(d.description.map(|line| {
            text(line)
                .wrap()
                .max_lines(3)
                .font(font(TypeRole::Caption, 0.0))
                .color(c(p().text_secondary))
        }));
    let body = col()
        .key("dialog-body")
        .w_full()
        .min_h(0.0)
        .shrink()
        .scroll(rune::ScrollSpec::default())
        .px(pad)
        .pb(pad)
        .gap(space::MD)
        .children(d.body);
    let mut card = floating(
        col()
            .key("dialog")
            .role("dialog")
            .label(d.label)
            .modal(true, DesktopState::dismiss_panel)
            .w(d.width)
            .max_h_frac(0.86)
            .clip_rounded(tokens::sheet_radius()),
        tokens::sheet_radius(),
    )
    .child(header)
    .child(body);
    if !d.footer.is_empty() {
        card = card.child(
            row()
                .w_full()
                .items_center()
                .justify_end()
                .gap(space::SM)
                .px(pad)
                .py(space::LG)
                .fill(a(p().surface3, veil::GLASS))
                .child(
                    el().pin(Some(0.0), Some(0.0), Some(0.0), None)
                        .h(space::LINE)
                        .fill(a(p().text_primary, veil::FAINT)),
                )
                .children(d.footer),
        );
    }
    let close = icon_button(
        "dialog-close",
        "Close",
        &ICON_CLOSE,
        DesktopState::dismiss_panel,
    )
    .pin(None, Some(space::MD), Some(space::MD), None);
    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .center()
        .child(card.child(close))
}

/// One-line text field. Callers bind it with `on_edit`.
pub(super) fn field(key: &'static str, label: &'static str, edit: &TextEdit, hint: &str) -> El {
    text_input(edit, font(TypeRole::Caption, 0.0))
        .key(key)
        .label(label)
        .single_line()
        .placeholder(hint, c(p().text_tertiary))
        .color(c(p().text_primary))
        .h(CONTROL_H)
        .align_y(Align::Center)
        .px(space::MD)
        .grow(1.0)
        .min_w(0.0)
        .radius(tokens::tile_radius())
        .fill(a(p().text_primary, veil::FAINT / 2.0))
        .border(space::LINE, a(p().text_primary, veil::RAISED))
        .focus_ring(space::LINE * 2.0, 0.0, a(p().accent, veil::GLASS))
        .focus_ring_always()
}

/// Small rounded label beside a title: filled for the item's type, outlined for where it is.
pub(super) fn badge(label: impl Into<String>, filled: bool) -> El {
    let badge = el()
        .px(space::XS)
        .radius(space::XS)
        .fill(a(p().surface3, if filled { 1.0 } else { 0.0 }))
        .child(
            text(label.into())
                .font(font(TypeRole::Overline, 100.0))
                .color(c(p().text_primary))
                .truncate(),
        );
    if filled {
        badge
    } else {
        badge.border(space::LINE, a(p().text_primary, veil::RAISED))
    }
}

/// On or off switch at the end of a row. The row itself is the control.
pub(super) fn switch(on: bool) -> El {
    let knob = space::LG;
    row()
        .w(knob * 2.0 + space::XS)
        .h(knob + space::XS)
        .items_center()
        .px(space::XS / 2.0)
        .radius(PILL)
        .fill(if on { c(p().accent) } else { c(p().surface4) })
        .child(
            el().size(knob, knob)
                .radius(PILL)
                .ml(if on { knob } else { 0.0 })
                .motion(tokens::lift_spring())
                .fill(c(if on {
                    p().on_accent
                } else {
                    p().text_secondary
                })),
        )
}

/// Artwork for a tile, or an icon when the server has none for it.
pub(super) enum Art {
    Image(Pixels),
    Missing(&'static Icon),
    /// Asked for, and not here yet.
    Loading,
}

/// Rounded artwork box. Callers put badges and progress inside it.
pub(super) fn art_box(art: &Art, w: f32, h: f32) -> El {
    let base = el()
        .size(w, h)
        .radius(tokens::tile_radius())
        .clip_rounded(tokens::tile_radius());
    match art {
        Art::Image(pixels) => base.pixels_fit(pixels, SurfaceFit::Fill),
        Art::Loading => base.fill(c(p().surface3)),
        Art::Missing(glyph) => base
            .fill(c(p().surface3))
            .center()
            .child(icon(glyph, w.min(h) * 0.3).color(c(p().text_tertiary))),
    }
}

pub(super) fn card_shadow(e: El) -> El {
    e.shadow(space::SM, space::LG, shade(veil::TRACK))
}

/// Playback progress in `track`, which carries its own width and fill.
pub(super) fn progress_bar(percent: u8, track: El, fill: Rgba8) -> El {
    track.h(space::XS).child(
        el().w_frac(f32::from(percent) / 100.0)
            .h_full()
            .fill(c(fill)),
    )
}
