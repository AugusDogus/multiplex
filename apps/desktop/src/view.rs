//! Multiplex dark-cinema Rune UI shell (`Hero`, `Shelf`/`Tile`, `Room`, and `Transport`).
//!
//! Zero raw visual tokens: every color, corner radius, spacing step, translucency, focus metric,
//! and motion spring is sourced from `mpx-tokens` via `crate::tokens`, and artwork hues come
//! from the per-title key colors in `crate::artwork`.

use std::f32::consts::{FRAC_PI_2, PI};

use mpx_protocol::{MediaItem, MediaKind, Participant};
use mpx_tokens::{Palette, Rgba8, TIER1, TypeRole, focus, primitive};
use rune::{Color, Cx, El, Icon, SurfaceFit, TextStyle, col, el, icon, row, text};

use crate::artwork::{ArtSlot, Artwork};
use crate::playback::{PlaybackBackend, TransportState, VideoSurface};
use crate::state::{
    DesktopState, FocusTarget, TransportControl, media_item_progress_pct, media_item_subtitle,
    media_item_title, media_kind_badge,
};
use crate::tokens::{self, space, veil};

const P: Palette = tokens::desktop_palette(false);
const VIEW_W: f32 = crate::DEFAULT_WINDOW_SIZE.0;
const VIEW_H: f32 = crate::DEFAULT_WINDOW_SIZE.1;
/// Full-bleed backdrop height from `primitive::HERO_HEIGHT_VH`.
const HERO_H: f32 = VIEW_H * primitive::HERO_HEIGHT_VH / 100.0;
const HEADER_H: f32 = space::XL + space::LG;
/// Tier 1 poster height rescaled to the desktop window, tightened like the type scale.
const POSTER_H: f32 =
    TIER1.poster_height as f32 * VIEW_H / TIER1.logical_height as f32 * SHELF_DENSITY;
const SHELF_DENSITY: f32 = 0.72;
/// Landscape shelves (stills, channels, albums, photos) share one row height.
const LANDSCAPE_H: f32 = POSTER_H * 5.0 / 8.0;
const AVATAR: f32 = VIEW_H * primitive::ROOM_AVATAR_VH / 100.0 * SHELF_DENSITY;
const DOCK_THUMB_H: f32 = space::XL + space::LG + space::XS;
const PILL: f32 = VIEW_H;

/// The Multiplex looped-square `⌘` mark (24x24 viewBox, stroked in the element's color).
static MULTIPLEX_LOGO: Icon = Icon {
    name: "multiplex-logo",
    view: 24.0,
    body: r#"<path d="M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};

fn c(token: Rgba8) -> Color {
    tokens::rgba(token)
}

fn a(token: Rgba8, opacity: f32) -> Color {
    tokens::rgba_with_opacity(token, opacity)
}

fn font(role: TypeRole, boost: f32) -> TextStyle {
    tokens::text_style(role, VIEW_H, boost)
}

fn format_mmss(ms: u64) -> String {
    let total_secs = ms / 1000;
    let hours = total_secs / 3600;
    let mins = (total_secs / 60) % 60;
    let secs = total_secs % 60;
    if hours > 0 {
        format!("{hours}:{mins:02}:{secs:02}")
    } else {
        format!("{mins}:{secs:02}")
    }
}

fn tab_label(kind: MediaKind) -> &'static str {
    match kind {
        MediaKind::Movie => "Movies",
        MediaKind::Tv => "TV Shows",
        MediaKind::LiveTv => "Live TV",
        MediaKind::Music => "Music",
        MediaKind::Photo => "Photos",
    }
}

fn seat_color(index: usize) -> Rgba8 {
    [P.host, P.sync_active, P.accent, P.warning, P.live][index % 5]
}

fn initials(name: &str) -> String {
    name.chars()
        .filter(|ch| ch.is_alphanumeric())
        .take(2)
        .collect::<String>()
        .to_uppercase()
}

fn author_color(s: &DesktopState, user_id: u64) -> Rgba8 {
    s.room
        .participants
        .iter()
        .position(|pt| pt.plex_user_id == user_id)
        .map_or(P.offline, seat_color)
}

/// Circular avatar badge with initials over a soft key-colored gradient.
fn avatar(name: &str, tint: Rgba8, size: f32) -> El {
    let style = TextStyle::new((size * 0.38).round(), 700.0);
    el().size(size, size)
        .radius(size / 2.0)
        .fill(c(tint))
        .linear_gradient(
            PI,
            [
                (0.0, a(P.text_primary, veil::RAISED)),
                (1.0, a(P.canvas, veil::SOFT)),
            ],
        )
        .center()
        .child(text(initials(name)).font(style).color(c(P.on_state)))
}

/// Translucent frosted glass surface over artwork.
fn glass(e: El, radius: f32) -> El {
    e.radius(radius)
        .fill(a(P.surface1, veil::GLASS))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(P.text_primary, veil::FAINT))
}

fn lift_focus(e: El, glow: Rgba8) -> El {
    e.scale(focus::SCALE)
        .outline(
            space::LINE * 2.0,
            space::LINE * 2.0,
            a(P.text_primary, veil::SCRIM),
        )
        .shadow(0.0, tokens::focus_glow_radius() * 2.0, a(glow, veil::GLASS))
        .shadow(space::LG, space::XL * 2.0, a(P.canvas, veil::SCRIM))
}

/// Root Multiplex desktop view driven by [`DesktopState`].
pub fn view(s: &DesktopState, _: &mut Cx<DesktopState>) -> El {
    let catalog_column = col()
        .key("multiplex-catalog")
        .grow(1.0)
        .min_w(0.0)
        .gap(space::MD + space::XS)
        .child(hero_section(s))
        .child(shelves_section(s));

    let mut body = row()
        .key("multiplex-body")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(space::XL)
        .child(catalog_column);
    if s.show_room_panel {
        body = body.child(room_panel(s));
    }

    let mut content = col()
        .key("multiplex-content")
        .w_full()
        .h_full()
        .px(space::GUTTER)
        .pt(space::MD)
        .pb(space::LG)
        .gap(space::MD)
        .child(header_bar(s))
        .child(body);

    if s.is_live() && s.has_active_prompt() {
        let prompt = s.prompt();
        content = content.child(
            text(prompt.clone())
                .key("live-status")
                .role("status")
                .label(prompt)
                .font(font(TypeRole::Caption, 100.0))
                .color(c(P.text_secondary))
                .truncate(),
        );
    }
    if s.show_transport_overlay {
        content = content.child(transport_overlay(s));
    }

    col()
        .key("multiplex-root")
        .role("main")
        .label("Multiplex Desktop")
        .w_full()
        .h_full()
        .fill(c(P.canvas))
        .child(hero_backdrop(s))
        .child(content)
}

fn hero_backdrop(s: &DesktopState) -> El {
    let Some(item) = s.featured_item() else {
        return el()
            .key("hero-backdrop")
            .absolute(0.0, 0.0)
            .w_full()
            .h(HERO_H);
    };
    let art = Artwork::for_item(item);
    let key = art.keys.key;
    let full = |e: El| e.pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0));
    el().key("hero-backdrop")
        .role("img")
        .label(format!("Featured artwork: {}", media_item_title(item)))
        .absolute(0.0, 0.0)
        .w_full()
        .h(HERO_H)
        .pixels_fit(&s.art.pixels(item, ArtSlot::Backdrop), SurfaceFit::Fill)
        // Left-to-right scrim keeps the title legible over bright skies.
        .child(full(el()).linear_gradient(
            FRAC_PI_2,
            [
                (0.0, a(P.canvas, veil::SCRIM)),
                (0.3, a(P.canvas, veil::GLASS)),
                (0.62, a(P.canvas, veil::FAINT)),
                (1.0, a(P.canvas, 0.0)),
            ],
        ))
        // Soft key-color wash pooled behind the copy.
        .child(full(el()).radial_gradient(
            [0.18, 0.72],
            [VIEW_W * 0.55, HERO_H * 0.75],
            [(0.0, a(key, veil::RAISED)), (1.0, a(key, 0.0))],
        ))
        // Top veil for the header and an eased fade into the canvas below.
        .child(full(el()).linear_gradient(
            PI,
            [
                (0.0, a(P.canvas, veil::GLASS)),
                (0.16, a(P.canvas, 0.0)),
                (0.5, a(P.canvas, veil::FAINT)),
                (0.74, a(P.canvas, veil::GLASS)),
                (0.9, a(P.canvas, veil::SCRIM)),
                (1.0, c(P.canvas)),
            ],
        ))
}

fn header_bar(s: &DesktopState) -> El {
    let brand = row()
        .key("multiplex-brand")
        .grow(1.0)
        .flex_basis(0.0)
        .items_center()
        .gap(space::SM + space::XS / 2.0)
        .child(
            icon(&MULTIPLEX_LOGO, space::XL)
                .key("multiplex-brand-mark")
                .role("img")
                .label("Multiplex logo")
                .color(c(P.text_primary)),
        )
        .child(
            text("Multiplex")
                .font(font(TypeRole::Body, 300.0))
                .color(c(P.text_primary)),
        );

    let kind_pills = row()
        .key("multiplex-kind-pills")
        .items_center()
        .gap(space::XS)
        .padding(space::XS)
        .radius(PILL)
        .fill(a(P.canvas, veil::TRACK))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(P.text_primary, veil::FAINT))
        .children(
            crate::catalog::TABS
                .into_iter()
                .enumerate()
                .map(|(index, (kind, _))| {
                    let active = s.active_kind == kind;
                    let label = tab_label(kind);
                    let mut pill = el()
                        .key(format!("kind-pill-{}", media_kind_badge(kind)))
                        .role("tab")
                        .label(label)
                        .on_press(move |state: &mut DesktopState| state.browse(index, 0))
                        .px(space::LG)
                        .py(space::XS + space::XS / 2.0)
                        .radius(PILL)
                        .child(
                            text(label)
                                .font(font(TypeRole::Caption, if active { 200.0 } else { 100.0 }))
                                .color(if active {
                                    c(P.text_primary)
                                } else {
                                    c(P.text_tertiary)
                                }),
                        );
                    if active {
                        pill = pill
                            .fill(a(P.text_primary, veil::RAISED))
                            .border(space::LINE, a(P.text_primary, veil::SOFT));
                    }
                    pill
                }),
        );

    let sync_snap = s.room.syncplay.snapshot();
    let in_room = !s.room.room_id.is_empty();
    let avatars =
        row()
            .items_center()
            .children(
                s.room
                    .participants
                    .iter()
                    .take(3)
                    .enumerate()
                    .map(|(idx, pt)| {
                        let mut badge = el()
                            .radius(PILL)
                            .border(space::LINE * 2.0, c(P.surface1))
                            .child(avatar(&pt.display_name, seat_color(idx), space::XL));
                        if idx > 0 {
                            badge = badge.ml(-space::XS);
                        }
                        badge
                    }),
            );
    let (headline, detail) = if in_room {
        (
            s.room.room_title.clone(),
            format!("In sync  ·  {} ms", s.room.last_drift_ms.abs()),
        )
    } else if let Some(server) = &s.server_name {
        (
            server.clone(),
            s.user_name.clone().unwrap_or_else(|| "Connected".into()),
        )
    } else {
        (String::from("Watch Together"), String::from("Press R"))
    };
    let presence = row()
        .key("header-sync-status")
        .role("button")
        .label(format!(
            "Watch Together: {headline}, sync #{}",
            sync_snap.command_id
        ))
        .on_press(|s: &mut DesktopState| s.show_room_panel = !s.show_room_panel)
        .items_center()
        .gap(space::SM + space::XS / 2.0)
        .pl(space::XS + space::XS / 2.0)
        .pr(space::LG)
        .py(space::XS + space::XS / 2.0)
        .radius(PILL)
        .fill(a(P.canvas, veil::TRACK))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(P.text_primary, veil::FAINT))
        .child(avatars)
        .child(
            col()
                .gap(space::LINE)
                .child(
                    text(headline)
                        .font(font(TypeRole::Overline, 200.0))
                        .color(c(P.text_primary)),
                )
                .child(
                    row()
                        .items_center()
                        .gap(space::XS + space::LINE)
                        .child(
                            el().size(space::XS + space::LINE * 2.0, space::XS + space::LINE * 2.0)
                                .radius(PILL)
                                .fill(c(if in_room || s.server_name.is_some() {
                                    P.sync_active
                                } else {
                                    P.offline
                                }))
                                .shadow(0.0, space::SM, a(P.sync_active, veil::GLASS)),
                        )
                        .child(text(detail).font(font(TypeRole::Overline, 0.0)).color(c(
                            if in_room {
                                P.sync_active
                            } else {
                                P.text_tertiary
                            },
                        ))),
                ),
        );

    row()
        .key("multiplex-header")
        .role("banner")
        .label("Multiplex Navigation Header")
        .w_full()
        .h(HEADER_H)
        .items_center()
        .child(brand)
        .child(kind_pills)
        .child(
            row()
                .grow(1.0)
                .flex_basis(0.0)
                .justify_end()
                .child(presence),
        )
}

fn hero_section(s: &DesktopState) -> El {
    let featured = s.featured_item();
    let cta_focused = s.focus == FocusTarget::HeroCta;

    let action = if !s.is_live() {
        "Play Featured"
    } else if s.active_kind == MediaKind::Photo {
        "Open photo"
    } else {
        "Play"
    };
    let mut cta = row()
        .key("hero-cta")
        .role("button")
        .label(action)
        .focusable(true)
        .items_center()
        .gap(space::SM)
        .px(space::XL)
        .py(space::SM + space::XS / 2.0)
        .radius(PILL)
        .fill(c(P.text_primary))
        .motion(tokens::lift_spring())
        .hover_scale(focus::HOVER_SCALE)
        .shadow(space::SM, space::XL, a(P.canvas, veil::GLASS))
        .on_press(|state: &mut DesktopState| state.play_selected())
        .child(
            text("\u{25B6}")
                .font(font(TypeRole::Overline, 0.0))
                .color(c(P.on_accent)),
        )
        .child(
            text(action)
                .font(font(TypeRole::Caption, 300.0))
                .color(c(P.on_accent)),
        );
    if cta_focused {
        cta = cta
            .scale(focus::SCALE)
            .outline(
                tokens::focus_outline_width(),
                space::XS / 2.0,
                c(focus::OUTLINE_COLOR),
            )
            .shadow(0.0, tokens::focus_glow_radius() * 2.0, c(focus::GLOW_COLOR));
    }

    let room_button = el()
        .key("hero-room")
        .role("button")
        .label("Toggle Watch Together Room")
        .on_press(|state: &mut DesktopState| state.show_room_panel = !state.show_room_panel)
        .px(space::XL)
        .py(space::SM + space::XS / 2.0)
        .radius(PILL)
        .fill(a(P.text_primary, veil::RAISED))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(P.text_primary, veil::SOFT))
        .child(
            text(if s.show_room_panel {
                "Hide Room"
            } else {
                "Watch Together"
            })
            .font(font(TypeRole::Caption, 200.0))
            .color(c(P.text_primary)),
        );

    let overline = if !s.is_live() {
        "FEATURED IN WATCH TOGETHER".to_owned()
    } else if s.details {
        "DETAILS    ·    ENTER TO PLAY    ·    ESC TO RETURN".to_owned()
    } else if let Some(server) = &s.server_name {
        format!("ON {}    ·    ENTER FOR DETAILS", server.to_uppercase())
    } else {
        "LIBRARY    ·    ENTER FOR DETAILS".to_owned()
    };
    let meta = s.active_subtitle.replace(" | ", "   ·   ");
    let synopsis = match featured {
        Some(MediaItem::Movie(m)) => m.summary.clone(),
        _ => None,
    };

    let mut copy = col()
        .gap(space::XS + space::XS / 2.0)
        .max_w(VIEW_W * primitive::HERO_LOGO_MAX_WIDTH_PCT / 100.0 * 1.4)
        .child(
            text(overline)
                .font(font(TypeRole::Overline, 300.0))
                .color(c(P.accent)),
        )
        .child(
            text(s.active_title.as_str())
                .truncate()
                .font(font(TypeRole::Display, 400.0))
                .color(c(P.text_primary))
                .text_shadow(0.0, space::XS / 2.0, space::LG, a(P.canvas, veil::GLASS)),
        )
        .child(
            text(meta)
                .truncate()
                .font(font(TypeRole::Caption, 100.0))
                .color(c(P.text_secondary)),
        );
    if let Some(summary) = synopsis
        && summary != s.active_subtitle
    {
        copy = copy.child(
            text(summary)
                .truncate()
                .font(font(TypeRole::Caption, 0.0))
                .color(c(P.text_tertiary)),
        );
    }

    col()
        .key("multiplex-hero")
        .role("region")
        .label("Featured Hero")
        .w_full()
        .gap(space::MD)
        .child(copy)
        .child(
            row()
                .items_center()
                .gap(space::MD)
                .child(cta)
                .child(room_button),
        )
}

fn shelves_section(s: &DesktopState) -> El {
    let visible: Vec<(usize, &mpx_protocol::LibraryShelf)> = if s.is_live() {
        let mut out = Vec::new();
        if let Some(active) = s.shelves.get(s.selection.0)
            && !active.items.is_empty()
        {
            out.push((s.selection.0, active));
        }
        for (i, shelf) in s.shelves.iter().enumerate() {
            if out.len() >= 2 {
                break;
            }
            if i != s.selection.0 && !shelf.items.is_empty() {
                out.push((i, shelf));
            }
        }
        out
    } else {
        s.shelves.iter().enumerate().collect()
    };

    col()
        .key("multiplex-shelves")
        .role("region")
        .label("Library Shelves")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(space::MD)
        .children(visible.into_iter().map(|(shelf_idx, shelf)| {
            let count = if s.show_room_panel {
                4
            } else if shelf.kind == MediaKind::Movie {
                9
            } else {
                6
            };
            let start = if s.is_live() && shelf_idx == s.selection.0 {
                s.selection.1.saturating_sub(count - 1)
            } else {
                0
            };
            let row_h = if shelf.kind == MediaKind::Movie {
                POSTER_H
            } else {
                LANDSCAPE_H
            };
            col()
                .key(format!("shelf-{}", shelf.shelf_id))
                .role("group")
                .label(shelf.title.clone())
                .w_full()
                .gap(space::SM)
                .child(
                    text(shelf.title.as_str())
                        .font(font(TypeRole::Caption, 400.0))
                        .color(c(P.text_primary)),
                )
                .child(
                    row()
                        .key(format!("shelf-row-{shelf_idx}"))
                        .w_full()
                        .items_start()
                        .gap(space::LG)
                        .children(
                            shelf
                                .items
                                .iter()
                                .enumerate()
                                .skip(start)
                                .take(count)
                                .map(|(tile_idx, item)| {
                                    tile_card(s, shelf_idx, tile_idx, item, row_h)
                                }),
                        ),
                )
        }))
}

fn tile_card(
    s: &DesktopState,
    shelf_idx: usize,
    tile_idx: usize,
    item: &MediaItem,
    row_h: f32,
) -> El {
    let kind = item.media_kind();
    let aspect = Artwork::tile_aspect(kind);
    let art_w = (row_h * aspect.w as f32 / aspect.h as f32).round();
    let focused = s.focus
        == FocusTarget::ShelfTile {
            shelf_idx,
            tile_idx,
        };
    let title = media_item_title(item);
    let progress = media_item_progress_pct(item);

    let mut poster = el()
        .key(format!("tile-art-{shelf_idx}-{tile_idx}"))
        .role("img")
        .label(format!("{title} artwork"))
        .size(art_w, row_h)
        .radius(tokens::tile_radius())
        .pixels_fit(&s.art.pixels(item, ArtSlot::Tile), SurfaceFit::Fill)
        .clip_rounded(tokens::tile_radius())
        .border(space::LINE, a(P.text_primary, veil::FAINT))
        .motion(tokens::lift_spring())
        .hover_scale(focus::HOVER_SCALE);

    if kind == MediaKind::LiveTv {
        poster = poster.child(
            row()
                .pin(Some(space::SM), Some(space::SM), None, None)
                .items_center()
                .gap(space::XS)
                .px(space::SM - space::XS / 2.0)
                .py(space::LINE * 2.0)
                .radius(space::XS)
                .fill(c(P.live))
                .child(
                    el().size(space::XS + space::LINE, space::XS + space::LINE)
                        .radius(PILL)
                        .fill(c(P.text_primary)),
                )
                .child(
                    text(media_kind_badge(kind))
                        .font(font(TypeRole::Overline, 400.0))
                        .color(c(P.text_primary)),
                ),
        );
    } else if progress > 0 {
        poster = poster.child(
            el().pin(Some(0.0), None, Some(0.0), Some(0.0))
                .h(space::XL + space::SM)
                .linear_gradient(
                    PI,
                    [(0.0, a(P.canvas, 0.0)), (1.0, a(P.canvas, veil::SCRIM))],
                )
                .child(
                    el().pin(Some(space::SM), None, Some(space::SM), Some(space::SM))
                        .h(space::XS - space::LINE)
                        .radius(PILL)
                        .fill(a(P.text_primary, veil::TRACK))
                        .child(
                            el().w_frac(f32::from(progress) / 100.0)
                                .h_full()
                                .radius(PILL)
                                .fill(c(P.accent))
                                .shadow(0.0, space::SM, c(P.accent_glow)),
                        ),
                ),
        );
    }

    poster = if focused {
        lift_focus(poster, focus::GLOW_COLOR)
    } else {
        poster.shadow(space::XS, space::MD, a(P.canvas, veil::GLASS))
    };

    col()
        .key(format!("tile-{shelf_idx}-{tile_idx}"))
        .role("button")
        .label(format!("{}: {title}", media_kind_badge(kind)))
        .focusable(true)
        .w(art_w)
        .gap(space::XS)
        .on_press(move |state: &mut DesktopState| {
            state.focus = FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            };
            state.select_tile(shelf_idx, tile_idx);
        })
        .child(poster)
        .child(
            text(title)
                .mt(if focused { space::SM } else { space::XS })
                .font(font(TypeRole::Caption, 200.0))
                .color(c(if focused {
                    P.text_primary
                } else {
                    P.text_secondary
                }))
                .truncate(),
        )
        .child(
            text(media_item_subtitle(item))
                .font(font(TypeRole::Overline, 0.0))
                .color(c(P.text_tertiary))
                .truncate(),
        )
}

fn status_pill(label: &'static str, tint: Rgba8) -> El {
    el().px(space::SM)
        .py(space::LINE * 2.0)
        .radius(PILL)
        .fill(a(tint, veil::RAISED))
        .child(
            text(label)
                .font(font(TypeRole::Overline, 300.0))
                .color(c(tint)),
        )
}

fn seat_row(s: &DesktopState, idx: usize, pt: &Participant) -> El {
    let focused = s.focus == FocusTarget::RoomSeat { seat_idx: idx };
    let (status, tint) = if !pt.is_present {
        ("AWAY", P.offline)
    } else if !pt.is_ready {
        ("WAITING", P.warning)
    } else if pt.is_host {
        ("HOST", P.host)
    } else {
        ("READY", P.sync_active)
    };

    let badge = el()
        .child(avatar(&pt.display_name, seat_color(idx), AVATAR.round()))
        .child(
            el().pin(None, None, Some(-space::LINE), Some(-space::LINE))
                .size(space::MD, space::MD)
                .radius(PILL)
                .fill(c(if pt.is_present {
                    P.sync_active
                } else {
                    P.offline
                }))
                .border(space::LINE * 2.0, c(P.surface1)),
        );

    let mut seat = row()
        .key(format!("room-seat-{idx}"))
        .role("listitem")
        .label(format!("Seat {}", pt.display_name))
        .focusable(true)
        .w_full()
        .px(space::SM + space::XS / 2.0)
        .py(space::SM)
        .gap(space::MD)
        .items_center()
        .radius(tokens::tile_radius() + space::XS)
        .fill(a(
            P.text_primary,
            if focused {
                veil::SOFT
            } else {
                veil::FAINT / 1.5
            },
        ))
        .motion(tokens::lift_spring())
        .on_press(move |state: &mut DesktopState| {
            state.focus = FocusTarget::RoomSeat { seat_idx: idx };
            state.react("HEART");
        })
        .child(badge)
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::LINE)
                .child(
                    text(pt.display_name.as_str())
                        .font(font(TypeRole::Caption, 200.0))
                        .color(c(P.text_primary)),
                )
                .child(
                    text(pt.device_id.as_str())
                        .truncate()
                        .font(font(TypeRole::Overline, 0.0))
                        .color(c(P.text_tertiary)),
                ),
        )
        .child(status_pill(status, tint));

    if focused {
        seat = seat
            .border(space::LINE, a(P.text_primary, veil::TRACK))
            .shadow(
                0.0,
                tokens::focus_glow_radius() * 2.0,
                a(seat_color(idx), veil::TRACK),
            );
    }
    seat
}

fn reaction_label(raw: &str) -> String {
    let mut chars = raw.chars();
    chars.next().map_or_else(String::new, |first| {
        first
            .to_uppercase()
            .chain(chars.flat_map(char::to_lowercase))
            .collect()
    })
}

fn room_panel(s: &DesktopState) -> El {
    let snap = s.room.syncplay.snapshot();
    let (lobby_status, lobby_tint) = if s.room.room_id.is_empty() {
        ("N  CREATE    J  JOIN", P.text_tertiary)
    } else if s.room.lobby.can_start_playback() {
        ("LOBBY READY", P.sync_active)
    } else {
        ("WAITING FOR SEATS", P.warning)
    };

    let header = col()
        .w_full()
        .gap(space::XS)
        .child(
            row()
                .w_full()
                .items_center()
                .justify_between()
                .child(
                    text("WATCH TOGETHER")
                        .font(font(TypeRole::Overline, 300.0))
                        .color(c(P.text_tertiary)),
                )
                .child(status_pill(lobby_status, lobby_tint)),
        )
        .child(
            text(s.room.room_title.as_str())
                .truncate()
                .font(font(TypeRole::Title, 300.0))
                .color(c(P.text_primary)),
        );

    let seats = col()
        .key("room-seats")
        .role("list")
        .label("Watch Together Seats")
        .w_full()
        .gap(space::XS + space::XS / 2.0)
        .children(
            s.room
                .participants
                .iter()
                .enumerate()
                .map(|(idx, pt)| seat_row(s, idx, pt)),
        );

    let messages = s.room.social.messages();
    let chat_feed = col()
        .key("room-chat")
        .role("log")
        .label("Room Chat")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(space::MD)
        .child(
            text("CHAT")
                .font(font(TypeRole::Overline, 300.0))
                .color(c(P.text_tertiary)),
        )
        .children(
            messages
                .iter()
                .skip(messages.len().saturating_sub(3))
                .map(|msg| {
                    let tint = author_color(s, msg.user_id);
                    row()
                        .key(format!("chat-{}", msg.id))
                        .w_full()
                        .items_start()
                        .gap(space::SM)
                        .child(avatar(&msg.author, tint, space::XL))
                        .child(
                            col()
                                .grow(1.0)
                                .min_w(0.0)
                                .gap(space::XS)
                                .child(
                                    text(msg.author.as_str())
                                        .font(font(TypeRole::Overline, 300.0))
                                        .color(c(tint)),
                                )
                                .child(
                                    col()
                                        .w_full()
                                        .px(space::MD)
                                        .py(space::SM)
                                        .corners([space::XS, space::LG, space::LG, space::LG])
                                        .fill(a(P.text_primary, veil::SOFT))
                                        .border(space::LINE, a(P.text_primary, veil::FAINT))
                                        .child(
                                            text(msg.body.as_str())
                                                .role("note")
                                                .label(msg.body.clone())
                                                .font(font(TypeRole::Caption, 0.0))
                                                .color(c(P.text_primary))
                                                .w_full()
                                                .wrap(),
                                        ),
                                ),
                        )
                }),
        );

    let reaction_bar = row()
        .key("room-reactions")
        .role("group")
        .label("Room Reactions")
        .w_full()
        .flex_wrap()
        .gap(space::SM)
        .children(s.room.social.reactions().iter().map(|rx| {
            let tint = author_color(s, rx.user_id);
            row()
                .key(format!("reaction-{}", rx.id))
                .items_center()
                .gap(space::XS + space::XS / 2.0)
                .pl(space::XS)
                .pr(space::MD)
                .py(space::XS)
                .radius(PILL)
                .fill(a(tint, veil::SOFT))
                .border(space::LINE, a(tint, veil::TRACK))
                .child(
                    el().size(space::SM, space::SM)
                        .ml(space::XS)
                        .radius(PILL)
                        .fill(c(tint))
                        .shadow(0.0, space::SM, a(tint, veil::GLASS)),
                )
                .child(
                    text(reaction_label(&rx.emoji))
                        .role("note")
                        .label(rx.emoji.clone())
                        .font(font(TypeRole::Overline, 200.0))
                        .color(c(P.text_primary)),
                )
        }));

    let footnote = text(if s.room.room_id.is_empty() {
        String::from("Not in a room")
    } else {
        format!(
            "{}  ·  sync #{}  ·  {} ms drift",
            s.room.room_id, snap.command_id, s.room.last_drift_ms
        )
    })
    .truncate()
    .font(font(TypeRole::Overline, 0.0))
    .color(c(P.text_tertiary));

    glass(
        col()
            .key("multiplex-room")
            .role("region")
            .label("Watch Together Room")
            .w(VIEW_W * primitive::CHAT_DRAWER_WIDTH_PCT / 100.0)
            .h_full()
            .padding(space::LG + space::XS)
            .gap(space::LG)
            .shadow(space::LG, space::XL * 2.0, a(P.canvas, veil::GLASS)),
        tokens::sheet_radius() + space::XS,
    )
    .child(header)
    .child(seats)
    .child(
        el().w_full()
            .h(space::LINE)
            .fill(a(P.text_primary, veil::FAINT)),
    )
    .child(chat_feed)
    .child(reaction_bar)
    .child(footnote)
}

fn transport_overlay(s: &DesktopState) -> El {
    let (playing, tel) = s
        .player
        .clone()
        .unwrap_or_else(|| (s.active_title.clone(), s.video.telemetry()));
    let featured = s.featured_item();
    let thumb_w = DOCK_THUMB_H * primitive::TILE_STILL.w as f32 / primitive::TILE_STILL.h as f32;

    let thumb = match (s.is_live(), featured) {
        (true, Some(item)) => el()
            .key("transport-artwork")
            .role("img")
            .label("Now Playing Artwork")
            .pixels_fit(&s.art.pixels(item, ArtSlot::Tile), SurfaceFit::Fill),
        (true, None) => el().key("transport-artwork").fill(c(P.surface3)),
        (false, _) => el()
            .key("video-surface")
            .role("img")
            .label("Active Video Surface")
            .native_surface(s.video.native_surface(), SurfaceFit::Fill),
    }
    .size(thumb_w, DOCK_THUMB_H)
    .radius(tokens::tile_radius())
    .clip_rounded(tokens::tile_radius())
    .border(space::LINE, a(P.text_primary, veil::FAINT))
    .shadow(space::XS, space::MD, a(P.canvas, veil::GLASS));

    let frac = if tel.duration_ms > 0 {
        (tel.position_ms.min(tel.duration_ms) as f32) / (tel.duration_ms as f32)
    } else {
        0.0
    };
    let knob = space::MD - space::XS / 2.0;
    let scrubber = row()
        .w_full()
        .items_center()
        .gap(space::MD)
        .child(
            text(format_mmss(tel.position_ms))
                .font(font(TypeRole::Overline, 100.0))
                .color(c(P.text_secondary)),
        )
        .child(
            row()
                .key("transport-scrubber")
                .grow(1.0)
                .h(space::XS - space::LINE)
                .radius(PILL)
                .fill(a(P.text_primary, veil::RAISED))
                .child(
                    row()
                        .w_frac(frac.max(0.01))
                        .h_full()
                        .radius(PILL)
                        .fill(c(P.accent))
                        .shadow(0.0, space::MD, c(P.accent_glow))
                        .items_center()
                        .justify_end()
                        .child(
                            el().size(knob, knob)
                                .mr(-knob / 2.0)
                                .radius(PILL)
                                .fill(c(P.text_primary))
                                .shadow(0.0, space::SM, c(P.accent_glow)),
                        ),
                ),
        )
        .child(
            text(format!(
                "-{}",
                format_mmss(tel.duration_ms.saturating_sub(tel.position_ms))
            ))
            .font(font(TypeRole::Overline, 100.0))
            .color(c(P.text_tertiary)),
        );

    let controls = row()
        .key("transport-controls")
        .items_center()
        .gap(space::XS + space::XS / 2.0)
        .children(TransportControl::ALL.into_iter().map(|ctrl| {
            let focused = s.focus == FocusTarget::Transport(ctrl);
            let primary = ctrl == TransportControl::PlayPause;
            let caption = match ctrl {
                TransportControl::PlayPause => {
                    if tel.state == TransportState::Paused {
                        "Play"
                    } else {
                        "Pause"
                    }
                }
                TransportControl::SeekBack => "-15s",
                TransportControl::SeekForward => "+15s",
                TransportControl::ToggleRoom => {
                    if s.show_room_panel {
                        "Hide Room"
                    } else {
                        "Room"
                    }
                }
            };

            let mut btn = el()
                .key(ctrl.key())
                .role("button")
                .label(ctrl.label())
                .focusable(true)
                .px(space::MD + space::XS)
                .py(space::XS + space::XS / 2.0)
                .radius(PILL)
                .fill(if primary {
                    c(P.text_primary)
                } else {
                    a(P.text_primary, veil::SOFT)
                })
                .motion(tokens::lift_spring())
                .hover_scale(focus::HOVER_SCALE)
                .on_press(move |state: &mut DesktopState| {
                    state.focus = FocusTarget::Transport(ctrl);
                    state.activate_focused();
                })
                .child(
                    text(caption)
                        .font(font(TypeRole::Overline, 300.0))
                        .color(c(if primary { P.on_accent } else { P.text_primary })),
                );

            if focused {
                btn = btn
                    .scale(focus::SCALE)
                    .outline(
                        tokens::focus_outline_width() - space::LINE,
                        space::XS / 2.0,
                        c(focus::OUTLINE_COLOR),
                    )
                    .shadow(0.0, tokens::focus_glow_radius() * 2.0, c(focus::GLOW_COLOR));
            }
            btn
        }));

    let detail = if s.player.is_some() {
        format!(
            "{}  ·  {:.2}x  ·  A audio  ·  S subtitles",
            s.server_name.as_deref().unwrap_or("mpv"),
            tel.playback_rate
        )
    } else if let Some(server) = &s.server_name {
        format!("On {server}")
    } else {
        String::from("4K HDR10  ·  Direct Play")
    };

    let info_col = col()
        .grow(1.0)
        .min_w(0.0)
        .gap(space::SM)
        .child(
            row()
                .w_full()
                .items_center()
                .gap(space::SM)
                .child(
                    text(playing)
                        .truncate()
                        .font(font(TypeRole::Caption, 300.0))
                        .color(c(P.text_primary)),
                )
                .child(
                    text(detail)
                        .truncate()
                        .font(font(TypeRole::Overline, 0.0))
                        .color(c(P.text_tertiary)),
                ),
        )
        .child(scrubber);

    glass(
        row()
            .key("multiplex-transport")
            .role("region")
            .label("Transport Player")
            .w_full()
            .padding(space::SM + space::XS / 2.0)
            .pr(space::LG)
            .gap(space::LG)
            .items_center()
            .shadow(space::LG, space::XL * 2.0, a(P.canvas, veil::SCRIM)),
        tokens::sheet_radius() + space::XS,
    )
    .child(thumb)
    .child(info_col)
    .child(controls)
}
