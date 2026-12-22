//! Multiplex Rune UI: the shell around each page, the Watch Together room, player and sheets.
//! Web v1 is the design reference.
//!
//! Zero raw visual tokens: every color, corner radius, spacing step, translucency, focus metric,
//! and motion spring is sourced from `mpx-tokens` via `crate::tokens`, and artwork hues come
//! from the per-title key colors in `crate::artwork`.

use std::f32::consts::PI;
use std::sync::Arc;

use mpx_protocol::{MediaItem, MediaKind, Participant};
use mpx_tokens::{Palette, Rgba8, TypeRole, focus, primitive};
use rune::{Color, Cx, El, Icon, LoopSpec, Phase, SurfaceFit, TextStyle, col, el, icon, row, text};

mod browse;
mod controls;
mod detail;
mod sign_in;

use self::browse::{item_art, room_drawer};
use self::controls::{
    Art, Lead, Tone, action, art_box, busy, button, enabled, icon_button, menu_row,
};
use crate::artwork::ArtSlot;
use crate::playback::{PlaybackBackend, PlaybackTelemetry, SeekTarget, VideoSurface};
use crate::state::{
    DesktopState, FocusTarget, LibraryTab, SKIP_MS, Screen, SidebarPage, TransportControl,
    WatchState, media_item_progress_pct, media_item_subtitle, media_item_title, media_kind_badge,
};
use crate::tokens::{self, palette as p, space, veil};
use crate::{
    in_window::Setting,
    live::{Command, LibraryCommand},
    net::PinnedSource,
    servers::{Libraries, Server, ServerLibrary, SidebarPin},
    state::Panel,
};

/// Palette for anything drawn over artwork or video, which stays dark in light mode.
const ART: Palette = tokens::desktop_palette(false);
const VIEW_W: f32 = crate::DEFAULT_WINDOW_SIZE.0;
const VIEW_H: f32 = crate::DEFAULT_WINDOW_SIZE.1;
const HEADER_H: f32 = space::XL + space::LG;
/// Watch Together drawer width: seven tenths of the token hero copy measure (28% of the window).
const ROOM_DRAWER_W: f32 = VIEW_W * primitive::HERO_LOGO_MAX_WIDTH_PCT / 100.0 * 0.7;
const AVATAR: f32 = VIEW_H * primitive::ROOM_AVATAR_VH / 100.0 * 0.68;
const DOCK_THUMB_H: f32 = space::XL + space::LG + space::XS;
const PILL: f32 = VIEW_H;
/// Press feedback: buttons sink by as much as they lift on hover.
const PRESS_SCALE: f32 = 2.0 - focus::HOVER_SCALE;
/// One spinner turn, in whole sheet transitions.
const SPIN_SECS: f64 = mpx_tokens::motion::SHEET_MS as f64 * 2.0 / 1000.0;
/// Faces shown on a room poster before the rest collapse into a count.
const ROOM_FACES: usize = 3;

/// The Multiplex looped-square `⌘` mark (24x24 viewBox, stroked in the element's color).
static MULTIPLEX_LOGO: Icon = Icon {
    name: "multiplex-logo",
    view: 24.0,
    body: r#"<path d="M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};

/// Solid play glyph, shared with Web. Its centroid (not its bounding box) sits on the viewBox
/// center, so it reads as centered inside round buttons without a nudge.
static ICON_PLAY: Icon = Icon {
    name: "play",
    view: 24.0,
    body: r#"<path d="M7.75 6.35Q7.75 4.75 9.14 5.54L19.11 11.21Q20.5 12 19.11 12.79L9.14 18.46Q7.75 19.25 7.75 17.65Z" fill="currentColor"/>"#,
};
static ICON_PAUSE: Icon = Icon {
    name: "pause",
    view: 24.0,
    body: r#"<rect x="6.5" y="4.75" width="4" height="14.5" rx="1.25" fill="currentColor"/><rect x="13.5" y="4.75" width="4" height="14.5" rx="1.25" fill="currentColor"/>"#,
};
/// Circular arrow around a stroked "10", shared with Web. Matches [`SKIP_MS`].
static ICON_SKIP_BACK: Icon = Icon {
    name: "skip-back-10",
    view: 24.0,
    body: r#"<path d="M11.5 5h.5a8 8 0 1 1-8 8M13.75 2.5 11.25 5l2.5 2.5" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><path d="m8.75 11.4 1.5-.9v5" fill="none" stroke="currentColor" stroke-width="1.25" stroke-linecap="round" stroke-linejoin="round"/><rect x="12.5" y="10.5" width="3" height="5" rx="1.5" fill="none" stroke="currentColor" stroke-width="1.25"/>"#,
};
static ICON_SKIP_FORWARD: Icon = Icon {
    name: "skip-forward-10",
    view: 24.0,
    body: r#"<path d="M12.5 5H12a8 8 0 1 0 8 8M10.25 2.5 12.75 5l-2.5 2.5" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><path d="m8.75 11.4 1.5-.9v5" fill="none" stroke="currentColor" stroke-width="1.25" stroke-linecap="round" stroke-linejoin="round"/><rect x="12.5" y="10.5" width="3" height="5" rx="1.5" fill="none" stroke="currentColor" stroke-width="1.25"/>"#,
};
static ICON_CHEVRON_LEFT: Icon = Icon {
    name: "chevron-left",
    view: 24.0,
    body: r#"<path d="m15 18-6-6 6-6" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_CHEVRON_RIGHT: Icon = Icon {
    name: "chevron-right",
    view: 24.0,
    body: r#"<path d="m9 18 6-6-6-6" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_CHECK: Icon = Icon {
    name: "check",
    view: 24.0,
    body: r#"<path d="M20 6 9 17l-5-5" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_CLOSE: Icon = Icon {
    name: "x",
    view: 24.0,
    body: r#"<path d="M18 6 6 18M6 6l12 12" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_DOWNLOAD: Icon = Icon {
    name: "download",
    view: 24.0,
    body: r#"<path d="M21 15v4a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2v-4M7 10l5 5 5-5M12 15V3" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_LAYERS: Icon = Icon {
    name: "layers",
    view: 24.0,
    body: r#"<path d="m12.83 2.18a2 2 0 0 0-1.66 0L2.6 6.08a1 1 0 0 0 0 1.83l8.58 3.91a2 2 0 0 0 1.66 0l8.58-3.9a1 1 0 0 0 0-1.83ZM22 12.65l-9.17 4.16a2 2 0 0 1-1.66 0L2 12.65M22 17.65l-9.17 4.16a2 2 0 0 1-1.66 0L2 17.65" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_LIST: Icon = Icon {
    name: "list-plus",
    view: 24.0,
    body: r#"<path d="M11 12H3M16 6H3M16 18H3M18 9v6M21 12h-6" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_BOOKMARK: Icon = Icon {
    name: "bookmark",
    view: 24.0,
    body: r#"<path d="m19 21-7-4-7 4V5a2 2 0 0 1 2-2h10a2 2 0 0 1 2 2Z" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_BOOKMARK_CHECK: Icon = Icon {
    name: "bookmark-check",
    view: 24.0,
    body: r#"<path d="m19 21-7-4-7 4V5a2 2 0 0 1 2-2h10a2 2 0 0 1 2 2ZM9 10l2 2 4-4" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_EYE_OFF: Icon = Icon {
    name: "eye-off",
    view: 24.0,
    body: r#"<path d="M9.88 9.88a3 3 0 1 0 4.24 4.24M10.73 5.08A10.43 10.43 0 0 1 12 5c7 0 10 7 10 7a13.16 13.16 0 0 1-1.67 2.68M6.61 6.61A13.53 13.53 0 0 0 2 12s3 7 10 7a9.74 9.74 0 0 0 5.39-1.61M2 2l20 20" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_TRASH: Icon = Icon {
    name: "trash",
    view: 24.0,
    body: r#"<path d="M3 6h18M19 6v14a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V6M8 6V4a2 2 0 0 1 2-2h4a2 2 0 0 1 2 2v2M10 11v6M14 11v6" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_SUN: Icon = Icon {
    name: "sun",
    view: 24.0,
    body: r#"<path d="M16 12a4 4 0 1 1-8 0 4 4 0 0 1 8 0ZM12 2v2M12 20v2M4.93 4.93l1.41 1.41M17.66 17.66l1.41 1.41M2 12h2M20 12h2M6.34 17.66l-1.41 1.41M19.07 4.93l-1.41 1.41" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_MOON: Icon = Icon {
    name: "moon",
    view: 24.0,
    body: r#"<path d="M12 3a6 6 0 0 0 9 9 9 9 0 1 1-9-9Z" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_LOG_OUT: Icon = Icon {
    name: "log-out",
    view: 24.0,
    body: r#"<path d="M9 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h4M16 17l5-5-5-5M21 12H9" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_VOLUME: Icon = Icon {
    name: "volume-2",
    view: 24.0,
    body: r#"<path d="M11 5 6 9H2v6h4l5 4V5ZM15.54 8.46a5 5 0 0 1 0 7.08M19.07 4.93a10 10 0 0 1 0 14.14" fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round" stroke-linecap="round"/>"#,
};
static ICON_VOLUME_MUTE: Icon = Icon {
    name: "volume-x",
    view: 24.0,
    body: r#"<path d="M11 5 6 9H2v6h4l5 4V5ZM16 9l6 6m0-6-6 6" fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round" stroke-linecap="round"/>"#,
};
static ICON_CHEVRON_DOWN: Icon = Icon {
    name: "chevron-down",
    view: 24.0,
    body: r#"<path d="m6 9 6 6 6-6" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_SEARCH: Icon = Icon {
    name: "search",
    view: 24.0,
    body: r#"<path d="m21 21-4.34-4.34M19 11a8 8 0 1 1-16 0 8 8 0 0 1 16 0Z" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_USERS: Icon = Icon {
    name: "users",
    view: 24.0,
    body: r#"<path d="M16 21v-2a4 4 0 0 0-4-4H6a4 4 0 0 0-4 4v2M13 7a4 4 0 1 1-8 0 4 4 0 0 1 8 0ZM22 21v-2a4 4 0 0 0-3-3.87M16 3.13a4 4 0 0 1 0 7.75" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};

const SIDEBAR_W: f32 = space::XL * 9.5;

static ICON_PANEL_LEFT: Icon = Icon {
    name: "panel-left",
    view: 24.0,
    body: r#"<rect width="18" height="18" x="3" y="3" rx="2" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><path d="M9 3v18" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_HOME: Icon = Icon {
    name: "home",
    view: 24.0,
    body: r#"<path d="M15 21v-8a1 1 0 0 0-1-1h-4a1 1 0 0 0-1 1v8" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><path d="M3 10a2 2 0 0 1 .709-1.528l7-5.999a2 2 0 0 1 2.582 0l7 5.999A2 2 0 0 1 21 10v9a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_FILM: Icon = Icon {
    name: "film",
    view: 24.0,
    body: r#"<rect width="18" height="18" x="3" y="3" rx="2" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><path d="M7 3v18M17 3v18M3 12h18M3 7.5h4M3 16.5h4M17 7.5h4M17 16.5h4" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_TV: Icon = Icon {
    name: "tv",
    view: 24.0,
    body: r#"<rect width="20" height="15" x="2" y="7" rx="2" ry="2" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><polyline points="17 2 12 7 7 2" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_MUSIC: Icon = Icon {
    name: "music",
    view: 24.0,
    body: r#"<path d="M9 18V5l12-2v13" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><circle cx="6" cy="18" r="3" fill="none" stroke="currentColor" stroke-width="2"/><circle cx="18" cy="16" r="3" fill="none" stroke="currentColor" stroke-width="2"/>"#,
};
static ICON_RADIO: Icon = Icon {
    name: "radio",
    view: 24.0,
    body: r#"<circle cx="12" cy="12" r="2" fill="none" stroke="currentColor" stroke-width="2"/><path d="M16.24 7.76a6 6 0 0 1 0 8.49m-8.48-.01a6 6 0 0 1 0-8.49m11.31-2.82a10 10 0 0 1 0 14.14m-14.14 0a10 10 0 0 1 0-14.14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_IMAGE: Icon = Icon {
    name: "image",
    view: 24.0,
    body: r#"<rect width="18" height="18" x="3" y="3" rx="2" ry="2" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><circle cx="9" cy="9" r="2" fill="none" stroke="currentColor" stroke-width="2"/><path d="m21 15-3.086-3.086a2 2 0 0 0-2.828 0L6 21" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_MORE_HORIZONTAL: Icon = Icon {
    name: "more-horizontal",
    view: 24.0,
    body: r#"<circle cx="12" cy="12" r="1" fill="currentColor" stroke="currentColor" stroke-width="2"/><circle cx="19" cy="12" r="1" fill="currentColor" stroke="currentColor" stroke-width="2"/><circle cx="5" cy="12" r="1" fill="currentColor" stroke="currentColor" stroke-width="2"/>"#,
};
static ICON_ARROW_LEFT: Icon = Icon {
    name: "arrow-left",
    view: 24.0,
    body: r#"<path d="m12 19-7-7 7-7M19 12H5" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
/// Not pinned: outline.
static ICON_PIN: Icon = Icon {
    name: "pin",
    view: 24.0,
    body: r#"<path d="M12 17v5M9 10.76a2 2 0 0 1-1.11 1.79l-1.78.9A2 2 0 0 0 5 15.24V16a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1v-.76a2 2 0 0 0-1.11-1.79l-1.78-.9A2 2 0 0 1 15 10.76V7a1 1 0 0 1 1-1 2 2 0 0 0 0-4H8a2 2 0 0 0 0 4 1 1 0 0 1 1 1z" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
/// Pinned: the same pin, solid. State is carried by the fill, never by a strike-through.
static ICON_PIN_SOLID: Icon = Icon {
    name: "pin-solid",
    view: 24.0,
    body: r#"<path d="M12 17v5" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"/><path d="M9 10.76a2 2 0 0 1-1.11 1.79l-1.78.9A2 2 0 0 0 5 15.24V16a1 1 0 0 0 1 1h12a1 1 0 0 0 1-1v-.76a2 2 0 0 0-1.11-1.79l-1.78-.9A2 2 0 0 1 15 10.76V7a1 1 0 0 1 1-1 2 2 0 0 0 0-4H8a2 2 0 0 0 0 4 1 1 0 0 1 1 1z" fill="currentColor" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_SPINNER: Icon = Icon {
    name: "spinner",
    view: 24.0,
    body: r#"<path d="M21 12a9 9 0 1 1-6.219-8.56" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"/>"#,
};
static ICON_REFRESH: Icon = Icon {
    name: "refresh-cw",
    view: 24.0,
    body: r#"<path d="M3 12a9 9 0 0 1 9-9 9.75 9.75 0 0 1 6.74 2.74L21 8M21 3v5h-5M21 12a9 9 0 0 1-9 9 9.75 9.75 0 0 1-6.74-2.74L3 16M8 16H3v5" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_ALERT: Icon = Icon {
    name: "triangle-alert",
    view: 24.0,
    body: r#"<path d="m21.73 18-8-14a2 2 0 0 0-3.48 0l-8 14A2 2 0 0 0 4 21h16a2 2 0 0 0 1.73-3ZM12 9v4M12 17h.01" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};

fn kind_icon(kind: MediaKind) -> &'static Icon {
    match kind {
        MediaKind::Movie => &ICON_FILM,
        MediaKind::Tv => &ICON_TV,
        MediaKind::Music => &ICON_MUSIC,
        MediaKind::LiveTv => &ICON_RADIO,
        MediaKind::Photo => &ICON_IMAGE,
    }
}

pub(crate) fn c(token: Rgba8) -> Color {
    tokens::rgba(token)
}

pub(crate) fn a(token: Rgba8, opacity: f32) -> Color {
    tokens::rgba_with_opacity(token, opacity)
}

pub(crate) fn font(role: TypeRole, boost: f32) -> TextStyle {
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

fn seat_color(index: usize) -> Rgba8 {
    [p().host, p().sync_active, p().accent, p().warning, p().live][index % 5]
}

/// First letters of the first and last word: `Viewer 1` is `V1`, and `Maya` is `M`.
fn initials(name: &str) -> String {
    let mut letters = name
        .split_whitespace()
        .filter_map(|word| word.chars().find(|ch| ch.is_alphanumeric()));
    let first = letters.next();
    first
        .into_iter()
        .chain(letters.next_back())
        .flat_map(char::to_uppercase)
        .collect()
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
                (0.0, a(p().text_primary, veil::RAISED)),
                (1.0, a(p().canvas, veil::SOFT)),
            ],
        )
        .center()
        .child(text(initials(name)).font(style).color(c(p().on_state)))
}

/// Indeterminate activity ring. The owning control names what is in progress.
fn spinner(size: f32) -> El {
    icon(&ICON_SPINNER, size).looping(LoopSpec::rotation(SPIN_SECS).essential(true))
}

/// Shadow or scrim color. Light surfaces need far less of it to separate.
fn shade(opacity: f32) -> Color {
    let light = p().canvas != ART.canvas;
    a(ART.canvas, if light { opacity / 3.0 } else { opacity })
}

/// Pulses a placeholder while the content it is shaped like loads.
fn skeleton(shape: El) -> El {
    shape
        .fill(c(p().surface3))
        .looping(LoopSpec::opacity(SPIN_SECS * 3.0, 0.0, veil::TRACK, 1.0))
}

/// Frosted glass, dense enough to carry text over bright video.
fn glass(e: El, radius: f32) -> El {
    e.radius(radius)
        .fill(a(p().surface1, veil::SCRIM))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(p().text_primary, veil::FAINT))
}

/// Keyboard focus ring drawn inside a card frame. It never changes the card's layout box, so
/// every card in a row keeps the same size, gap, and caption baseline.
fn focus_ring(radius: f32) -> El {
    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .radius(radius)
        .border(tokens::focus_outline_width(), c(p().text_primary))
}

/// Hairline over a tile's artwork, so white-edged posters keep a crisp edge on the canvas.
fn tile_edge() -> El {
    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .radius(tokens::tile_radius())
        .border(space::LINE, a(p().text_primary, veil::RAISED))
}

/// Root Multiplex desktop view driven by [`DesktopState`].
pub fn view(s: &DesktopState, cx: &mut Cx<DesktopState>) -> El {
    tokens::with_palette(tokens::desktop_palette(s.light_mode), || shell(s, cx))
}

fn shell(s: &DesktopState, cx: &mut Cx<DesktopState>) -> El {
    if let Some((title, tel)) = &s.player
        && s.player_open()
        && !matches!(
            tel.interop,
            crate::playback::ZeroCopyInteropHandle::ExternalWindow
        )
    {
        // Video plays in the dark whatever the app's theme, as on Web.
        return tokens::with_palette(ART, || player_view(s, title, tel, cx.is_full_screen()));
    }
    if let Some(sign_in) = &s.sign_in {
        return s.overlays.draw(panel(s, sign_in::screen(s, sign_in)));
    }
    let sidebar_w = if s.sidebar_collapsed { 0.0 } else { SIDEBAR_W };
    let drawer_w = ROOM_DRAWER_W;
    let drawer = room_drawer(s);
    let inset_w = (cx.window_size().0 - sidebar_w - space::MD).max(320.0);
    let width =
        (inset_w - space::XL * 2.0 - if drawer { drawer_w + space::XL } else { 0.0 }).max(240.0);

    let catalog = |page: El| {
        col()
            .key("multiplex-catalog")
            .grow(1.0)
            .min_w(0.0)
            .child(page)
    };
    let main = match s.screen {
        _ if shows_details(s) => catalog(detail::page(s, width)),
        Screen::Home => catalog(browse::home(s, width)),
        Screen::Library(tab) => catalog(browse::library(s, tab, width)),
        Screen::Rooms => row()
            .key("multiplex-rooms")
            .grow(1.0)
            .min_w(0.0)
            .h_full()
            .justify_center()
            .child(room_panel(s, drawer_w * 2.0)),
    };

    let mut body = row()
        .key("multiplex-body")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .px(space::XL)
        .pt(space::LG)
        .gap(space::XL)
        .child(main);
    if drawer {
        body = body.child(room_panel(s, drawer_w));
    }

    let prompt = s.is_live() && s.has_active_prompt();
    let transport = s.show_transport_overlay && (s.player.is_some() || !s.room.room_id.is_empty());

    let mut inset = col()
        .key("multiplex-content")
        .grow(1.0)
        .min_w(0.0)
        .h_full()
        .radius(space::LG)
        .fill(c(p().canvas))
        .border(space::LINE, a(p().text_primary, veil::FAINT))
        .clip_rounded(space::LG)
        .pb(if prompt || transport { space::MD } else { 0.0 })
        .child(header_bar(s))
        .child(
            el().w_full()
                .h(space::LINE)
                .fill(a(p().text_primary, veil::FAINT)),
        )
        .child(body);

    if prompt {
        let prompt = s.prompt();
        inset = inset.child(
            row()
                .key("live-status-row")
                .px(space::XL)
                .pt(space::XS)
                .child(
                    text(prompt.clone())
                        .key("live-status")
                        .role("status")
                        .label(prompt)
                        .font(font(TypeRole::Caption, 100.0))
                        .color(c(p().text_secondary))
                        .truncate(),
                ),
        );
    }
    if transport {
        inset = inset.child(
            row()
                .px(space::XL)
                .pt(space::SM)
                .child(transport_overlay(s, Dock::Shell)),
        );
    }

    let mut root = row()
        .key("multiplex-root")
        .role("main")
        .label("Multiplex Desktop")
        .w_full()
        .h_full()
        .fill(c(p().surface1));
    if !s.sidebar_collapsed {
        root = root.child(app_sidebar(s, SIDEBAR_W));
    }
    let root = root.child(
        el().key("multiplex-inset-wrap")
            .grow(1.0)
            .min_w(0.0)
            .h_full()
            .padding(space::SM)
            .pl(if s.sidebar_collapsed { space::SM } else { 0.0 })
            .child(inset),
    );
    s.overlays.draw(panel(s, root))
}

/// Whether a title's own page covers the one it was opened from.
fn shows_details(s: &DesktopState) -> bool {
    s.details
        && matches!(
            s.screen,
            Screen::Home | Screen::Library(LibraryTab::Catalog)
        )
}

fn sidebar_item(
    key: impl Into<String>,
    label: &str,
    ic: &'static Icon,
    active: bool,
    on_press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    sidebar_row(key, label, icon(ic, space::LG), active, on_press)
}

fn sidebar_row(
    key: impl Into<String>,
    label: &str,
    glyph: El,
    active: bool,
    on_press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let fg = if active {
        c(p().text_primary)
    } else {
        c(p().text_secondary)
    };
    row()
        .key(key.into())
        .role("tab")
        .label(label)
        .a11y_selected(active)
        .focusable(true)
        .on_press(on_press)
        .w_full()
        .items_center()
        .gap(space::SM + space::XS / 2.0)
        .px(space::SM + space::XS)
        .py(space::SM)
        .radius(space::SM)
        .fill(if active {
            c(p().surface3)
        } else {
            a(p().surface1, 0.0)
        })
        .hover(c(p().surface2))
        .child(glyph.color(fg))
        .child(
            text(label)
                .font(font(TypeRole::Caption, if active { 250.0 } else { 100.0 }))
                .color(fg)
                .truncate(),
        )
}

/// Lands the press in one frame. Sidebar navigation is constant, and the default crossfade
/// would ghost one page over the other.
fn instant(e: El) -> El {
    e.chain_on_press(|_: &mut DesktopState, tx: &mut rune::Tx| tx.instant())
}

/// Icon-only button beside a sidebar row.
fn sidebar_icon_button(key: String, label: String, glyph: El) -> El {
    el().key(key)
        .role("button")
        .label(label.clone())
        .help(label)
        .focusable(true)
        .size(space::XL + space::SM, space::XL + space::SM)
        .radius(space::SM)
        .center()
        .hover_group()
        .hover(c(p().surface3))
        .press_scale(PRESS_SCALE)
        .child(glyph)
}

/// Pin toggle for one library on the More page: solid while pinned, outline while not.
fn sidebar_pin_button(s: &DesktopState, id: &str, title: &str, source: &Arc<PinnedSource>) -> El {
    let pinned = s.is_pinned(source);
    let verb = if pinned { "Unpin" } else { "Pin" };
    let glyph = if s.pin_pending(source) {
        spinner(space::LG).color(c(p().text_secondary))
    } else if pinned {
        icon(&ICON_PIN_SOLID, space::LG).color(c(p().text_primary))
    } else {
        icon(&ICON_PIN, space::LG)
            .color(c(p().text_tertiary))
            .group_color(c(p().text_primary))
    };
    let source = source.clone();
    sidebar_icon_button(
        format!("sidebar-pin-{id}"),
        format!("{verb} {title}"),
        glyph,
    )
    .disabled(s.pending_pin.is_some())
    .on_press(move |state: &mut DesktopState| state.toggle_pin(&source))
}

/// Section keys repeat across servers, so rows on another server are keyed by both.
fn elsewhere_id(source: &PinnedSource) -> String {
    format!("{}-{}", source.machine_identifier, source.directory_id)
}

/// A library on a server other than the connected one. A spinner stands in for its icon while
/// that server connects.
fn elsewhere_item(s: &DesktopState, prefix: &str, library: &ServerLibrary) -> El {
    let source = library.source.clone();
    let title = if source.title.is_empty() {
        media_kind_badge(library.kind)
    } else {
        &source.title
    };
    let glyph = if s.is_opening(&source) {
        spinner(space::LG)
    } else {
        icon(kind_icon(library.kind), space::LG)
    };
    let key = format!("{prefix}-{}", elsewhere_id(&source));
    let press = library.source.clone();
    sidebar_row(key, title, glyph, false, move |state| {
        state.open_elsewhere(&press)
    })
}

/// One sidebar row with its pin toggle beside it.
fn pinnable(link: El, pin: Option<El>) -> El {
    row()
        .w_full()
        .items_center()
        .gap(space::XS)
        .child(link.grow(1.0).min_w(0.0))
        .children(pin)
}

/// Heading and rows for one server on the More page: its libraries, a spinner while it lists
/// them, or a retry button when it could not.
fn server_group(s: &DesktopState, index: usize, server: &Server) -> Vec<El> {
    let heading = || {
        row()
            .key(format!("sidebar-server-{index}"))
            .w_full()
            .items_center()
            .gap(space::SM)
            .pl(space::SM + space::XS)
            .child(sidebar_group_text(&server.name).min_w(0.0))
    };
    match &server.libraries {
        _ if s.active_server == Some(index) => connected_group(s, &server.name),
        Libraries::Loading => vec![
            heading().pt(space::MD).pb(space::XS).child(
                el().key(format!("sidebar-server-loading-{index}"))
                    .role("status")
                    .label(format!("Loading {} libraries", server.name))
                    .child(spinner(space::MD).color(c(p().text_tertiary))),
            ),
        ],
        Libraries::Failed(error) => vec![
            // The retry button is taller than a heading, so it takes the place of its padding.
            row()
                .key(format!("sidebar-server-{index}"))
                .w_full()
                .items_center()
                .gap(space::XS)
                .pt(space::XS)
                .pl(space::SM + space::XS)
                .child(
                    sidebar_group_text(&server.name)
                        .grow(1.0)
                        .min_w(0.0)
                        .help(server.name.clone()),
                )
                .child(
                    sidebar_icon_button(
                        format!("sidebar-server-retry-{index}"),
                        format!("Retry {}", server.name),
                        icon(&ICON_REFRESH, space::LG)
                            .color(c(p().text_tertiary))
                            .group_color(c(p().text_primary)),
                    )
                    .on_press(move |state: &mut DesktopState| state.retry_server(index)),
                ),
            row()
                .role("status")
                .label(format!("{} is offline. {error}", server.name))
                .help(error.clone())
                .items_center()
                .gap(space::XS + space::XS / 2.0)
                .px(space::SM + space::XS)
                .pb(space::XS)
                .child(icon(&ICON_ALERT, space::MD).color(c(p().warning)))
                .child(
                    text("Server offline")
                        .font(font(TypeRole::Overline, 0.0))
                        .color(c(p().text_tertiary)),
                ),
        ],
        Libraries::Loaded(libraries) if libraries.is_empty() => vec![
            sidebar_group_label(&server.name),
            sidebar_note("No libraries found"),
        ],
        Libraries::Loaded(libraries) => std::iter::once(sidebar_group_label(&server.name))
            .chain(libraries.iter().map(|library| {
                let id = elsewhere_id(&library.source);
                pinnable(
                    elsewhere_item(s, "nav-more", library),
                    Some(sidebar_pin_button(
                        s,
                        &id,
                        &library.source.title,
                        &library.source,
                    )),
                )
            }))
            .collect(),
    }
}

/// The connected server's group, from the catalog already on screen.
fn connected_group(s: &DesktopState, name: &str) -> Vec<El> {
    std::iter::once(sidebar_group_label(name))
        .chain(s.library_shelves().into_iter().map(|index| {
            let shelf = &s.shelves[index];
            let active = s.screen == Screen::Library(LibraryTab::Catalog) && index == s.selection.0;
            let link = sidebar_item(
                format!("nav-more-shelf-{}", shelf.shelf_id),
                &shelf.title,
                kind_icon(shelf.kind),
                active,
                move |state| state.open_library(Some(index)),
            );
            let pin = s
                .section(index)
                .filter(|_| s.is_live())
                .map(|source| sidebar_pin_button(s, &shelf.shelf_id, &shelf.title, source));
            pinnable(link, pin)
        }))
        .collect()
}

fn sidebar_note(note: &str) -> El {
    text(note)
        .px(space::SM + space::XS)
        .pb(space::XS)
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_tertiary))
}

fn sidebar_group_label(label: &str) -> El {
    sidebar_group_text(label)
        .px(space::SM + space::XS)
        .pt(space::MD)
        .pb(space::XS)
}

fn sidebar_group_text(label: &str) -> El {
    text(label)
        .font(font(TypeRole::Overline, 200.0))
        .color(c(p().text_tertiary))
        .truncate()
}

/// v1 off-canvas inset left sidebar: Brand header, Home + synced Plex pinned libraries +
/// More (every server's libraries with pin/unpin), and bottom account/server footer.
fn app_sidebar(s: &DesktopState, width: f32) -> El {
    let server_sub = s.server_name.as_deref().unwrap_or("Plex Media");

    let brand = row()
        .key("multiplex-brand")
        .role("button")
        .label("Multiplex Home")
        .focusable(true)
        .on_press(DesktopState::open_home)
        .w_full()
        .items_center()
        .gap(space::SM + space::XS / 2.0)
        .px(space::SM + space::XS)
        .py(space::SM)
        .radius(space::SM)
        .hover(c(p().surface2))
        .child(
            icon(&MULTIPLEX_LOGO, space::XL)
                .key("multiplex-brand-mark")
                .role("img")
                .label("Multiplex logo")
                .color(c(p().text_primary)),
        )
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::LINE)
                .child(
                    text("Multiplex")
                        .font(font(TypeRole::Caption, 300.0))
                        .color(c(p().text_primary))
                        .truncate(),
                )
                .child(
                    text(server_sub)
                        .font(font(TypeRole::Overline, 0.0))
                        .color(c(p().text_tertiary))
                        .truncate(),
                ),
        );

    let mut nav = col()
        .key("multiplex-nav")
        .role("tablist")
        .label("Multiplex Navigation")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(space::XS)
        .scroll(rune::ScrollSpec::default());

    match s.sidebar_page {
        SidebarPage::Main => {
            let active_pin = s.screen == Screen::Library(LibraryTab::Catalog)
                && s.pinned_shelves().contains(&s.selection.0);
            nav = nav
                .child(sidebar_item(
                    "nav-home",
                    "Home",
                    &ICON_HOME,
                    s.screen == Screen::Home,
                    DesktopState::open_home,
                ))
                .children(s.sidebar_pins().into_iter().map(|pin| match pin {
                    SidebarPin::Shelf(index) => {
                        let shelf = &s.shelves[index];
                        sidebar_item(
                            format!("nav-pin-{}", shelf.shelf_id),
                            &shelf.title,
                            kind_icon(shelf.kind),
                            active_pin && index == s.selection.0,
                            move |state| state.open_library(Some(index)),
                        )
                    }
                    SidebarPin::Elsewhere(library) => elsewhere_item(s, "nav-pin", &library),
                }))
                .child(instant(sidebar_item(
                    "nav-more",
                    "More",
                    &ICON_MORE_HORIZONTAL,
                    // An unpinned library has no row of its own here, so More holds its place.
                    s.screen == Screen::Library(LibraryTab::Catalog) && !active_pin,
                    |state| state.set_sidebar_page(SidebarPage::All),
                )));
            if s.is_live() {
                nav = nav.child(sidebar_item(
                    "sidebar-downloads",
                    "Downloads",
                    &ICON_DOWNLOAD,
                    s.screen == Screen::Library(LibraryTab::Downloads),
                    DesktopState::open_downloads,
                ));
            }
        }
        SidebarPage::All => {
            nav = nav.child(instant(sidebar_item(
                "nav-back",
                "Back",
                &ICON_ARROW_LEFT,
                false,
                |state| state.set_sidebar_page(SidebarPage::Main),
            )));
            nav = if s.servers.is_empty() {
                nav.children(connected_group(s, server_sub))
            } else {
                nav.children(
                    s.servers
                        .iter()
                        .enumerate()
                        .flat_map(|(i, server)| server_group(s, i, server)),
                )
            };
        }
    }

    // Bottom account / server / Watch Together footer (v1 NavUser)
    let in_room = !s.room.room_id.is_empty();
    let (headline, detail) = if let Some(user) = &s.user_name {
        (
            user.clone(),
            s.server_name.clone().unwrap_or_else(|| "Connected".into()),
        )
    } else if in_room {
        (s.room.room_title.clone(), s.room.sync_status().into())
    } else if let Some(server) = &s.server_name {
        (server.clone(), String::from("Connected"))
    } else {
        (String::from("Watch Together"), String::from("Press R"))
    };
    let in_room = in_room && s.user_name.is_none();
    let sync_tint = sync_color(s.room.sync_status());
    let footer = row()
        .key("header-sync-status")
        .role("button")
        .label(if s.servers.is_empty() {
            format!("Watch Together: {headline}")
        } else {
            format!("Plex servers · {headline}")
        })
        .focusable(true)
        .on_press(|state: &mut DesktopState| {
            if state.servers.is_empty() {
                state.toggle_room_panel();
            } else {
                state.panel = Panel::Servers;
            }
        })
        .w_full()
        .items_center()
        .gap(space::SM + space::XS / 2.0)
        .px(space::SM)
        .py(space::SM)
        .radius(space::SM)
        .hover(c(p().surface2))
        .child(avatar(
            &headline,
            if in_room {
                sync_tint
            } else {
                p().text_secondary
            },
            space::XL + space::XS,
        ))
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::LINE)
                .child(
                    text(headline)
                        .font(font(TypeRole::Caption, 200.0))
                        .color(c(p().text_primary))
                        .truncate(),
                )
                .child(
                    text(detail)
                        .font(font(TypeRole::Overline, 0.0))
                        .color(if in_room {
                            c(sync_tint)
                        } else {
                            c(p().text_tertiary)
                        })
                        .truncate(),
                ),
        )
        .child(icon(&ICON_CHEVRON_DOWN, space::MD).color(c(p().text_tertiary)));

    col()
        .key("multiplex-sidebar")
        .w(width)
        .h_full()
        .px(space::SM)
        .py(space::MD)
        .gap(space::MD)
        .child(brand)
        .child(nav)
        .child(footer)
}

/// Pages above the current one, then its own name.
fn breadcrumbs(s: &DesktopState) -> Vec<El> {
    type Press = fn(&mut DesktopState);
    let shelf = s
        .shelves
        .get(s.selection.0)
        .map(|shelf| shelf.title.as_str());
    let shelf = shelf.unwrap_or("Library");
    let details = shows_details(s);
    let mut trail: Vec<(&str, Option<Press>)> = vec![("Home", Some(DesktopState::open_home))];
    match s.screen {
        Screen::Home => {}
        Screen::Library(LibraryTab::Catalog) => {
            trail.push((shelf, Some(DesktopState::close_details)))
        }
        Screen::Library(LibraryTab::Downloads) => trail.push(("Downloads", None)),
        Screen::Rooms => trail.push(("Watch Together", None)),
    }
    if details {
        trail.push((&s.active_title, None));
    }
    let last = trail.len() - 1;
    let mut crumbs = vec![];
    for (i, (label, press)) in trail.into_iter().enumerate() {
        if i > 0 {
            crumbs.push(
                icon(&ICON_CHEVRON_RIGHT, space::MD + space::XS / 2.0).color(c(p().text_tertiary)),
            );
        }
        let current = i == last;
        let crumb = text(label.to_owned())
            .key(format!("crumb-{i}"))
            .font(font(TypeRole::Caption, if current { 200.0 } else { 100.0 }))
            .color(c(if current {
                p().text_primary
            } else {
                p().text_secondary
            }))
            .truncate();
        crumbs.push(match press.filter(|_| !current) {
            Some(press) => crumb
                .role("link")
                .label(label.to_owned())
                .focusable(true)
                .on_press(press),
            None => crumb.shrink().min_w(0.0),
        });
    }
    crumbs
}

/// v1 sticky top bar inside the inset canvas: sidebar toggle and breadcrumbs on the left, the
/// library's views in the middle, and a bordered Search trigger on the right.
fn header_bar(s: &DesktopState) -> El {
    let toggle = el()
        .key("sidebar-toggle")
        .role("button")
        .label("Toggle Sidebar")
        .focusable(true)
        .on_press(DesktopState::toggle_sidebar)
        .chain_on_press(|_: &mut DesktopState, tx: &mut rune::Tx| tx.instant())
        .size(space::XL + space::SM, space::XL + space::SM)
        .radius(space::SM)
        .center()
        .hover(c(p().surface2))
        .child(icon(&ICON_PANEL_LEFT, space::LG).color(c(p().text_secondary)));

    let leading = row()
        .grow(1.0)
        .flex_basis(0.0)
        .min_w(0.0)
        .items_center()
        .gap(space::SM)
        .child(toggle)
        .child(
            el().w(space::LINE)
                .h(space::LG)
                .fill(a(p().text_primary, veil::FAINT)),
        )
        .children(breadcrumbs(s));

    let pivots = s.screen == Screen::Library(LibraryTab::Catalog) && !shows_details(s);
    let mut end = row().items_center().justify_end().gap(space::SM);
    if pivots {
        // Equal sides keep the view switcher centered.
        end = end.grow(1.0).flex_basis(0.0).min_w(0.0);
    }
    if s.is_live() && s.server_name.is_some() {
        let shortcut = if cfg!(target_os = "macos") {
            "⌘K"
        } else {
            "/"
        };
        let query = s.search_text();
        let mut search = row()
            .key("search")
            .role("button")
            .label(query.map_or_else(|| "Search".to_owned(), |q| format!("Search: {q}")))
            .focusable(true)
            .on_press(DesktopState::begin_search)
            .items_center()
            .gap(space::SM)
            .px(space::MD)
            .py(space::XS + space::XS / 2.0)
            .max_w(VIEW_W / 4.5)
            .radius(space::SM)
            .fill(c(p().surface1))
            .border(space::LINE, a(p().text_primary, veil::RAISED))
            .hover(c(p().surface2))
            .child(icon(&ICON_SEARCH, space::MD + space::XS).color(c(p().text_secondary)))
            .child(
                text(query.map_or_else(|| "Search".to_owned(), |q| format!("{q}_")))
                    .font(font(TypeRole::Caption, 100.0))
                    .color(c(p().text_secondary))
                    .truncate(),
            );
        if query.is_none() {
            search = search.child(
                el().px(space::XS + space::XS / 2.0)
                    .py(space::LINE)
                    .radius(space::XS)
                    .fill(c(p().surface2))
                    .border(space::LINE, a(p().text_primary, veil::FAINT))
                    .child(
                        text(shortcut)
                            .font(font(TypeRole::Overline, 100.0))
                            .color(c(p().text_tertiary)),
                    ),
            );
        }
        end = end.child(search);
    }

    row()
        .key("multiplex-header")
        .role("banner")
        .label("Multiplex Navigation Header")
        .w_full()
        .h(HEADER_H + space::SM)
        .px(space::XL)
        .items_center()
        .gap(space::LG)
        .child(leading)
        .children(pivots.then(|| browse::pivot_tabs(s)))
        .child(end)
}

/// Episode code with middot spacing (`S1 · E1`, `S10 · E10`), matching the mobile and Web clients.
pub fn episode_code(season: u32, episode: u32) -> String {
    format!("S{season} · E{episode}")
}

/// Compact duration rounded up to whole minutes: `45m`, `2h`, `1h 5m`.
pub fn format_minutes(ms: u64) -> String {
    let minutes = ms.div_ceil(60_000);
    match (minutes / 60, minutes % 60) {
        (0, m) => format!("{m}m"),
        (h, 0) => format!("{h}h"),
        (h, m) => format!("{h}h {m}m"),
    }
}

pub fn item_count(count: usize) -> String {
    if count == 1 {
        "1 item".into()
    } else {
        format!("{count} items")
    }
}

pub fn remaining_time(duration_ms: u64, offset_ms: u64) -> String {
    format!(
        "{} left",
        format_minutes(duration_ms.saturating_sub(offset_ms))
    )
}

/// Remaining playback time of a partly watched movie or episode (`4m left`).
fn time_left(item: &MediaItem) -> Option<String> {
    let (offset, duration) = match item {
        MediaItem::Movie(m) => (m.view_offset_ms, m.duration_ms),
        MediaItem::Tv(ep) => (ep.view_offset_ms, ep.duration_ms),
        _ => return None,
    };
    (offset > 0 && offset < duration).then(|| remaining_time(duration, offset))
}

fn media_headings(item: &MediaItem) -> (String, String) {
    match item {
        MediaItem::Tv(ep) => (
            ep.series_title.clone(),
            format!(
                "{} · {}",
                episode_code(ep.season_index, ep.episode_index),
                ep.title
            ),
        ),
        MediaItem::Movie(movie) if movie.duration_ms > 0 => {
            let runtime = format_minutes(movie.duration_ms);
            let meta = match movie.year {
                Some(year) => format!("{year} · {runtime}"),
                None => runtime,
            };
            (movie.title.clone(), meta)
        }
        _ => (media_item_title(item), media_item_subtitle(item)),
    }
}

/// Clamps `summary` to `lines` lines wrapped at `width`, cutting between words (never inside
/// one) and ending with "…". Rune's own `max_lines` cuts between graphemes, so it stays only as
/// a backstop for hosts that cannot measure text.
fn clamp_words(summary: &str, style: TextStyle, width: f32, lines: usize) -> String {
    let words: Vec<&str> = summary.split_whitespace().collect();
    let joined = words.join(" ");
    let height = |text: &str| rune::text::measure(text, &[], style, Some(width)).1;
    let limit = height("Ag") * lines as f32 + 0.5;
    if height(&joined) <= limit {
        return joined;
    }
    let cut = |n: usize| {
        let head = words[..n].join(" ");
        format!(
            "{}…",
            head.trim_end_matches(|ch: char| ch.is_ascii_punctuation())
        )
    };
    // Largest word count whose cut still fits; at least one word so the clamp never empties.
    let (mut lo, mut hi) = (1, words.len());
    while lo + 1 < hi {
        let mid = (lo + hi) / 2;
        if height(&cut(mid)) <= limit {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    cut(lo)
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
    let focused = s.focus_visible && s.focus == FocusTarget::RoomSeat { seat_idx: idx };
    // An absent seat has no player whose buffer could be ready.
    let status = pt.is_present.then(|| {
        if pt.is_ready {
            status_pill("Ready", p().sync_active)
        } else {
            status_pill("Buffering", p().warning)
        }
    });
    let place = if !pt.is_present {
        "Offline"
    } else if pt.is_host {
        "Host"
    } else {
        "Guest"
    };

    let badge = el()
        .child(avatar(&pt.display_name, seat_color(idx), AVATAR.round()))
        .child(
            el().pin(None, None, Some(-space::LINE), Some(-space::LINE))
                .size(space::MD, space::MD)
                .radius(PILL)
                .fill(c(if pt.is_present {
                    p().sync_active
                } else {
                    p().offline
                }))
                .border(space::LINE * 2.0, c(p().surface1)),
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
            p().text_primary,
            if focused {
                veil::SOFT
            } else {
                veil::FAINT / 1.5
            },
        ))
        .motion(tokens::lift_spring())
        .on_press(move |state: &mut DesktopState| {
            state.focus = FocusTarget::RoomSeat { seat_idx: idx };
        })
        .child(badge)
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::LINE)
                .child(
                    text(pt.display_name.as_str())
                        .truncate()
                        .font(font(TypeRole::Caption, 200.0))
                        .color(c(p().text_primary)),
                )
                .child(
                    text(place)
                        .font(font(TypeRole::Overline, 0.0))
                        .color(c(p().text_tertiary)),
                ),
        )
        .children(status);

    if focused {
        seat = seat
            .border(space::LINE, a(p().text_primary, veil::TRACK))
            .shadow(
                0.0,
                tokens::focus_glow_radius() * 2.0,
                a(seat_color(idx), veil::TRACK),
            );
    }
    seat
}

fn sync_color(status: &str) -> Rgba8 {
    match status {
        "In sync" => p().sync_active,
        "Offline" => p().offline,
        "Paused" => p().text_secondary,
        _ => p().warning,
    }
}

/// Watch Together room: a side drawer over the library or video, or the centered Rooms screen.
fn room_panel(s: &DesktopState, width: f32) -> El {
    let in_room = !s.room.room_id.is_empty();
    let invite = |s: &mut DesktopState| s.pick_friends();
    let style = font(TypeRole::Title, 300.0);
    let pad = space::LG + space::XS;
    let title = text(clamp_words(&s.room.room_title, style, width - pad * 2.0, 2))
        .label(s.room.room_title.clone())
        .wrap()
        .max_lines(2)
        .font(style)
        .color(c(p().text_primary));
    let mut header = col().w_full().gap(space::SM);
    if in_room {
        let status = s.room.sync_status();
        header = header.child(
            row()
                .w_full()
                .items_center()
                .justify_between()
                .child(
                    text("Watch Together")
                        .font(font(TypeRole::Overline, 200.0))
                        .color(c(p().text_secondary)),
                )
                .child(status_pill(status, sync_color(status))),
        );
    }
    header = header.child(title);
    if in_room && s.room.is_host() {
        header = header.child(row().child(action("invite-friends", "Invite Friends", invite)));
    } else if s.server_name.is_some() && !in_room && !s.is_offline() {
        header = header.child(
            row()
                .gap(space::SM)
                .flex_wrap()
                .child(action("invite-friends", "Invite Friends", invite))
                .child(action(
                    "refresh-rooms",
                    "Refresh",
                    DesktopState::refresh_rooms,
                )),
        );
    }
    let mut seats = col()
        .key("room-seats")
        .role("list")
        .label("Watch Together Seats")
        .scroll(rune::ScrollSpec::default())
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(space::XS + space::XS / 2.0)
        .children(
            s.room
                .participants
                .iter()
                .enumerate()
                .map(|(idx, pt)| seat_row(s, idx, pt)),
        );

    if !in_room && let Some(rooms) = &s.invitations {
        if rooms.is_empty() {
            seats = seats.child(
                text("No active invitations")
                    .font(font(TypeRole::Body, 100.))
                    .color(c(p().text_secondary)),
            );
        }
        for (i, room) in rooms.iter().enumerate() {
            let button = action(
                format!("join-room-{i}"),
                format!("Join  ·  {}", room.title),
                move |s| s.join_invitation(i),
            )
            .w_full();
            let button = if s.is_joining(room) {
                busy(button)
            } else {
                button
            };
            seats = seats.child(if s.screen == Screen::Rooms && i == s.invitation_cursor {
                button.fill(c(p().surface3))
            } else {
                button
            });
        }
    }

    let mut panel = glass(
        col()
            .key("multiplex-room")
            .role("region")
            .label("Watch Together Room")
            .w(width)
            .h_full()
            .padding(pad)
            .gap(space::LG)
            .shadow(space::LG, space::XL * 2.0, shade(veil::GLASS)),
        tokens::sheet_radius() + space::XS,
    )
    .child(header)
    .child(seats);
    if in_room {
        panel = panel
            .child(
                el().w_full()
                    .h(space::LINE)
                    .fill(a(p().text_primary, veil::FAINT)),
            )
            .child(room_controls(s));
    }
    panel
}

fn room_controls(s: &DesktopState) -> El {
    let lobby = s.room.phase == crate::state::RoomPhase::Lobby;
    let lead = if lobby && s.room.is_host() {
        // The spacer keeps Leave Room on the right whatever Start's width.
        row().grow(1.0).child(enabled(
            action("room-start", "Start", DesktopState::start_room),
            s.room_can_start(),
        ))
    } else {
        text(if lobby {
            "Waiting for the host to start"
        } else {
            ""
        })
        .grow(1.0)
        .min_w(0.0)
        .wrap()
        .font(font(TypeRole::Caption, 0.0))
        .color(c(p().text_secondary))
    };
    row()
        .key("room-controls")
        .role("group")
        .label("Room Controls")
        .w_full()
        .items_center()
        .gap(space::SM)
        .child(lead)
        .child(action("room-leave", "Leave Room", |s| {
            s.send(Command::Leave)
        }))
}

fn transport_button(s: &DesktopState, ctrl: TransportControl) -> El {
    let (glyph, label) = match ctrl {
        TransportControl::PlayPause if s.is_paused() => (&ICON_PLAY, "Play"),
        TransportControl::PlayPause => (&ICON_PAUSE, "Pause"),
        TransportControl::SeekBack => (&ICON_SKIP_BACK, ctrl.label()),
        TransportControl::SeekForward => (&ICON_SKIP_FORWARD, ctrl.label()),
        TransportControl::ToggleMute if s.muted => (&ICON_VOLUME_MUTE, "Unmute"),
        TransportControl::ToggleMute => (&ICON_VOLUME, "Mute"),
        TransportControl::ToggleRoom => (&ICON_USERS, ctrl.label()),
    };
    let size = match ctrl {
        TransportControl::ToggleMute | TransportControl::ToggleRoom => space::LG + space::XS,
        _ => space::XL,
    };
    let mut button = el()
        .key(ctrl.key())
        .role("button")
        .label(label)
        .focusable(true)
        .size(size + space::LG, size + space::LG)
        .center()
        .radius(PILL)
        .motion(tokens::lift_spring())
        .hover_scale(focus::HOVER_SCALE)
        .press_scale(PRESS_SCALE)
        .hover_fill(a(p().text_primary, veil::RAISED))
        .on_press(move |state: &mut DesktopState| {
            state.focus = FocusTarget::Transport(ctrl);
            state.activate_focused();
        })
        .child(
            icon(glyph, size).color(c(if ctrl == TransportControl::PlayPause {
                p().on_accent
            } else {
                p().text_primary
            })),
        );

    if ctrl == TransportControl::PlayPause {
        button = button
            .size(DOCK_THUMB_H, DOCK_THUMB_H)
            .fill(c(p().text_primary))
            .hover_fill(c(p().text_primary));
    } else if ctrl == TransportControl::ToggleRoom {
        button = button
            .w(space::GUTTER + space::MD)
            .checked(s.show_room_panel)
            .fill(a(
                p().text_primary,
                if s.show_room_panel {
                    veil::RAISED
                } else {
                    veil::FAINT
                },
            ))
            .hover_fill(a(p().text_primary, veil::TRACK));
    }
    if s.focus_visible && s.focus == FocusTarget::Transport(ctrl) {
        button = button
            .scale(focus::SCALE)
            .outline(
                tokens::focus_outline_width() - space::LINE,
                space::XS / 2.0,
                c(p().accent),
            )
            .shadow(0.0, tokens::focus_glow_radius(), c(p().accent_glow));
    }
    button
}

fn transport_progress(tel: &PlaybackTelemetry) -> El {
    let duration = tel.duration_ms;
    let position = tel.position_ms.min(duration);
    let fraction = |ms: u64| ms.min(duration) as f32 / duration.max(1) as f32;
    let time = |ms| {
        text(format_mmss(ms))
            .font(font(TypeRole::Overline, 100.0).mono())
            .color(c(p().text_secondary))
    };
    let mut track = el()
        .w_full()
        .h(space::XS + space::LINE)
        .radius(PILL)
        .fill(a(p().text_primary, veil::TRACK));
    if tel.buffered_ms > 0 {
        track = track.child(
            el().key("transport-buffered")
                .absolute(0., 0.)
                .w_frac(fraction(position.saturating_add(tel.buffered_ms)))
                .h_full()
                .radius(PILL)
                .fill(a(p().text_secondary, veil::TRACK)),
        );
    }
    if position > 0 {
        track = track.child(
            el().key("transport-played")
                .absolute(0., 0.)
                .w_frac(fraction(position))
                .h_full()
                .radius(PILL)
                .fill(c(p().text_primary)),
        );
    }

    row()
        .w_full()
        .items_center()
        .gap(space::MD)
        .child(time(position))
        .child(
            el().key("transport-scrubber")
                .role("slider")
                .label("Playback position")
                .range_value(position as f64, 0.0, duration as f64)
                .range_step(SKIP_MS as f64)
                .a11y_value(format_mmss(position))
                .disabled(duration == 0)
                .grow(1.0)
                .h(space::XL)
                .center()
                .on_step(|state: &mut DesktopState, delta, _| {
                    state.seek_relative_ms(i64::from(delta) * SKIP_MS)
                })
                .on_drag(move |state: &mut DesktopState, drag, _| {
                    if drag.phase == Phase::Up && !drag.cancelled() && drag.w > 0.0 {
                        let target = (f64::from((drag.x / drag.w).clamp(0.0, 1.0))
                            * duration as f64)
                            .round();
                        state.seek(SeekTarget::Absolute(target as u64));
                    }
                })
                .child(track),
        )
        .child(time(duration))
}

fn volume_slider(s: &DesktopState) -> El {
    let level = s.audible_volume();
    el().key("transport-volume")
        .role("slider")
        .label("Volume")
        .range_value(f64::from(level), 0.0, 100.0)
        .range_step(5.0)
        .a11y_value(format!("{level}%"))
        .w(space::GUTTER * 2.0)
        .shrink()
        .h(space::XL)
        .center()
        .on_step(move |state: &mut DesktopState, delta, _| {
            state.set_volume((i32::from(level) + delta * 5).clamp(0, 100) as u8);
        })
        .on_drag(|state: &mut DesktopState, drag, _| {
            if drag.phase == Phase::Down {
                drag.data = f32::from(state.audible_volume());
            }
            if drag.cancelled() {
                state.set_volume(drag.data as u8);
            } else if drag.w > 0.0 {
                state.set_volume(((drag.x / drag.w).clamp(0.0, 1.0) * 100.0).round() as u8);
            }
        })
        .child(
            el().w_full()
                .h(space::XS)
                .radius(PILL)
                .fill(a(p().text_primary, veil::RAISED))
                .child(
                    el().w_frac(f32::from(level) / 100.0)
                        .h_full()
                        .radius(PILL)
                        .fill(c(p().accent)),
                ),
        )
}

/// Where the transport is drawn.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Dock {
    /// Under the video it controls. The bar above already names the title.
    Player,
    /// Under the library, for a player that was closed or runs in another window.
    Shell,
}

fn transport_overlay(s: &DesktopState, dock: Dock) -> El {
    let (playing, tel) = s
        .player
        .clone()
        .unwrap_or_else(|| (s.active_title.clone(), s.video.telemetry()));
    let featured = if s.player.is_some() {
        s.shelves
            .iter()
            .flat_map(|shelf| &shelf.items)
            .find(|item| item.key() == tel.media_key)
    } else {
        s.featured_item()
    };
    let thumb_w = DOCK_THUMB_H * primitive::TILE_STILL.w as f32 / primitive::TILE_STILL.h as f32;

    let thumb = match (s.is_live(), featured) {
        (true, Some(item)) => art_box(&item_art(s, item), thumb_w, DOCK_THUMB_H)
            .key("transport-artwork")
            .role("img")
            .label("Now Playing Artwork"),
        (true, None) => art_box(
            &Art::Missing(kind_icon(tel.media_kind)),
            thumb_w,
            DOCK_THUMB_H,
        ),
        (false, _) => el()
            .key("video-surface")
            .role("img")
            .label("Active Video Surface")
            .size(thumb_w, DOCK_THUMB_H)
            .radius(tokens::tile_radius())
            .clip_rounded(tokens::tile_radius())
            .native_surface(s.video.native_surface(), SurfaceFit::Fill),
    }
    .child(tile_edge());

    let detail = if s.is_offline() {
        "Offline".to_owned()
    } else if let Some(server) = &s.server_name {
        format!("On {server}")
    } else if s.is_live() {
        "Connecting".to_owned()
    } else {
        "4K HDR10  ·  Direct Play".to_owned()
    };
    let detail = text(detail)
        .truncate()
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_secondary));
    let mut info = row()
        .grow(1.0)
        .flex_basis(0.0)
        .min_w(0.0)
        .items_center()
        .gap(space::MD);
    info = match dock {
        Dock::Player if s.room.room_id.is_empty() => info.child(detail),
        Dock::Player => {
            let status = s.room.sync_status();
            info.child(status_pill(status, sync_color(status))).child(
                text(format!("{} in room", s.room.participants.len()))
                    .font(font(TypeRole::Overline, 0.0))
                    .color(c(p().text_secondary)),
            )
        }
        Dock::Shell => {
            let info = info.child(thumb).child(
                col()
                    .shrink()
                    .min_w(0.0)
                    .gap(space::XS)
                    .child(
                        text(playing)
                            .truncate()
                            .font(font(TypeRole::Caption, 300.0))
                            .color(c(p().text_primary)),
                    )
                    .child(detail),
            );
            if s.is_docked() {
                info.key("transport-expand")
                    .role("button")
                    .label("Return to the player")
                    .help("Return to the player")
                    .focusable(true)
                    .on_press(DesktopState::expand_player)
            } else {
                info
            }
        }
    };

    let controls = row()
        .key("transport-controls")
        .items_center()
        .gap(space::MD)
        .child(transport_button(s, TransportControl::SeekBack))
        .child(transport_button(s, TransportControl::PlayPause))
        .child(transport_button(s, TransportControl::SeekForward));
    let audio_room = row()
        .grow(1.0)
        .flex_basis(0.0)
        .min_w(0.0)
        .items_center()
        .justify_end()
        .gap(space::SM)
        .child(transport_button(s, TransportControl::ToggleMute))
        .child(volume_slider(s))
        .children(
            (!s.is_offline())
                .then(|| transport_button(s, TransportControl::ToggleRoom).ml(space::LG)),
        );

    glass(
        col()
            .key("multiplex-transport")
            .role("region")
            .label("Transport Player")
            .w_full()
            .px(space::LG)
            .pt(space::SM)
            .pb(space::MD)
            .gap(space::SM)
            .shadow(space::LG, space::XL * 2.0, shade(veil::SCRIM)),
        tokens::sheet_radius() + space::XS,
    )
    .child(transport_progress(&tel))
    .child(
        row()
            .w_full()
            .items_center()
            .gap(space::MD)
            .child(info)
            .child(controls)
            .child(audio_room),
    )
}

fn player_view(s: &DesktopState, title: &str, tel: &PlaybackTelemetry, fullscreen: bool) -> El {
    let mut root = col()
        .key("multiplex-root")
        .role("main")
        .label("Multiplex Player")
        .on_pointer_move(|s: &mut DesktopState, _| s.reveal_controls())
        .w_full()
        .h_full()
        .fill(c(p().canvas))
        .child(
            el().key("video-surface")
                .role("img")
                .label("Active Video Surface")
                .absolute(0., 0.)
                .w_full()
                .h_full()
                .native_surface(&s.cinema.surface, SurfaceFit::Fit),
        );
    let mut chrome = col()
        .key("player-overlay")
        .w_full()
        .h_full()
        .padding(space::XL)
        .gap(space::LG);
    if s.show_transport_overlay {
        chrome = chrome.child(
            glass(
                row()
                    .key("player-top-bar")
                    .w_full()
                    .items_center()
                    .gap(space::LG)
                    .padding(space::SM),
                tokens::sheet_radius(),
            )
            .child(action(
                "player-back",
                if s.is_offline() && s.downloads.rows.is_empty() {
                    "Pause"
                } else {
                    "‹  Back"
                },
                DesktopState::close_player,
            ))
            .child(
                text(title.to_owned())
                    .font(font(TypeRole::Body, 200.))
                    .color(c(p().text_primary))
                    .grow(1.)
                    .truncate(),
            )
            .child(
                action(
                    "player-fullscreen",
                    if fullscreen {
                        "Exit fullscreen  F"
                    } else {
                        "Fullscreen  F"
                    },
                    DesktopState::reveal_controls,
                )
                .chain_on_press(|_: &mut DesktopState, tx: &mut rune::Tx| tx.toggle_full_screen()),
            )
            // A room's shared clock sets the speed, so only solo playback offers it.
            .children(s.room.room_id.is_empty().then(|| {
                action("player-speed", format!("{}×", tel.playback_rate), |s| {
                    s.panel = Panel::Speed
                })
            }))
            .children(s.video_settings_available().then(|| {
                action(
                    "player-settings",
                    if s.is_offline() {
                        "Audio   ·   Subtitles"
                    } else {
                        "Audio   ·   Subtitles   ·   Quality"
                    },
                    |s| s.panel = Panel::Settings,
                )
            })),
        );
    }
    let mut body = row()
        .key("player-body")
        .w_full()
        .grow(1.)
        .min_h(0.)
        .justify_end()
        .gap(space::LG);
    if let Some(end) = s.cinema.details.intro_end(tel.position_ms) {
        body = body.child(col().h_full().justify_end().child(action(
            "skip-intro",
            "Skip Intro  ›",
            move |s| s.seek(SeekTarget::Absolute(end)),
        )));
    }
    if let Some(end) = s.cinema.details.marker_end("credits", tel.position_ms) {
        body = body.child(col().h_full().justify_end().child(action(
            "skip-credits",
            "Skip Credits  ›",
            move |s| s.seek(SeekTarget::Absolute(end)),
        )));
    }
    if s.room.room_id.is_empty()
        && let Some(next) = &s.cinema.details.next
        && let Some(remaining) = s.cinema.details.countdown(tel)
    {
        let card = glass(
            col().key("up-next").padding(space::LG).gap(space::SM),
            tokens::sheet_radius(),
        )
        .child(
            text(format!("Up Next  ·  {remaining}s"))
                .font(font(TypeRole::Overline, 300.))
                .color(c(p().text_secondary)),
        )
        .child(
            text(format!(
                "{}  ·  {}",
                episode_code(next.season_index, next.episode_index),
                next.title
            ))
            .max_w(VIEW_W / 4.)
            .truncate()
            .font(font(TypeRole::Body, 200.))
            .color(c(p().text_primary)),
        )
        .child(
            row()
                .gap(space::SM)
                .child(action("next-play", "Play Now", |s| s.send(Command::Next)))
                .child(action("next-dismiss", "Dismiss", |s| {
                    s.send(Command::Dismiss)
                })),
        );
        body = body.child(col().h_full().justify_end().child(card));
    }
    if s.show_room_panel {
        body = body.child(room_panel(s, ROOM_DRAWER_W));
    }
    chrome = chrome.child(body);
    if let Some(caption) = &s.cinema.caption {
        chrome = chrome.child(
            row()
                .key("player-caption-row")
                .w_full()
                .justify_center()
                .child(
                    text(caption.clone())
                        .key("player-subtitle")
                        .role("status")
                        .label(caption.clone())
                        .wrap()
                        .font(font(TypeRole::Title, 200.))
                        .color(c(p().text_primary))
                        .fill(c(p().canvas))
                        .radius(tokens::tile_radius())
                        .px(space::LG)
                        .py(space::SM),
                ),
        );
    }
    if s.has_active_prompt() {
        let prompt = s.prompt();
        chrome = chrome.child(
            row().w_full().justify_center().child(
                text(prompt.clone())
                    .key("live-status")
                    .role("status")
                    .label(prompt)
                    .min_w(0.0)
                    .wrap()
                    .font(font(TypeRole::Caption, 100.))
                    .color(c(p().text_primary))
                    .fill(a(p().canvas, veil::SCRIM))
                    .px(space::LG)
                    .py(space::SM)
                    .radius(tokens::sheet_radius()),
            ),
        );
    }
    if s.show_transport_overlay {
        chrome = chrome.child(transport_overlay(s, Dock::Player));
    }
    root = root.child(chrome);
    s.overlays.draw(panel(s, root))
}

fn settings(s: &DesktopState, mut list: El) -> El {
    let heading = |title: &'static str| {
        text(title)
            .mt(space::MD)
            .font(font(TypeRole::Body, 300.))
            .color(c(p().text_primary))
    };
    let option = |key: String, title: String, selected: bool, setting: Setting| {
        menu_row(key, Lead::Choice(selected), title, move |s| {
            s.send(Command::Configure(setting))
        })
    };
    for (kind, title) in [(2, "Audio"), (3, "Subtitles")] {
        list = list.child(heading(title));
        if kind == 3 {
            list = list.child(option(
                "sub-off".into(),
                "Off".into(),
                s.cinema.subtitle.is_none() && s.cinema.external.is_none(),
                Setting::Subtitle(None),
            ));
        }
        let mut count = 0;
        let mut labels = std::collections::HashMap::new();
        for stream in s
            .cinema
            .details
            .streams
            .iter()
            .filter(|t| t.stream_type == kind)
        {
            let mut label = stream.label();
            let n = labels.entry(label.clone()).or_insert(0);
            *n += 1;
            if *n > 1 {
                label.push_str(&format!(" #{n}"));
            }
            if kind == 3 && stream.key.is_some() {
                list = list.child(option(
                    format!("stream-{}", stream.id),
                    label,
                    s.cinema.external == Some(stream.id),
                    Setting::External(stream.id),
                ));
                continue;
            }
            let (selected, setting) = if kind == 2 {
                (s.cinema.audio == count, Setting::Audio(count))
            } else {
                (
                    s.cinema.subtitle == Some(count),
                    Setting::Subtitle(Some(count)),
                )
            };
            list = list.child(option(
                format!("stream-{}", stream.id),
                label,
                selected,
                setting,
            ));
            count += 1;
        }
        if count == 0 && kind == 2 {
            list = list.child(
                text("Default track")
                    .font(font(TypeRole::Caption, 100.))
                    .color(c(p().text_secondary)),
            );
        }
    }
    if !s.is_offline() && s.video_settings_available() {
        list = list.child(heading("Streaming quality"));
        for q in crate::quality::Quality::ALL {
            list = list.child(option(
                format!("quality-{}", q.id()),
                q.label().into(),
                s.cinema.quality == q,
                Setting::Quality(q),
            ));
        }
    }
    list
}

/// Saved-video rows shared by the Downloads sheet and the Library Downloads tab.
fn downloads_list(s: &DesktopState, mut list: El) -> El {
    if let Some(transfer) = &s.downloads.transfer {
        let cancel = transfer.cancel.clone();
        list = list
            .child(
                text(format!("{}  ·  {}%", transfer.title, transfer.percent))
                    .font(font(TypeRole::Body, 200.))
                    .color(c(p().text_primary))
                    .truncate(),
            )
            .child(action("cancel-download", "Cancel", move |_| {
                cancel.store(true, std::sync::atomic::Ordering::Release)
            }));
    } else if s.downloads.rows.is_empty() {
        list = list.child(
            text("No saved videos for this profile and server.")
                .wrap()
                .font(font(TypeRole::Body, 100.))
                .color(c(p().text_secondary)),
        );
    }
    if s.downloads.verifying.is_some() {
        list = list.child(
            row()
                .role("status")
                .label("Verifying video")
                .items_center()
                .gap(space::SM)
                .child(spinner(space::LG).color(c(p().text_secondary)))
                .child(
                    text("Verifying video")
                        .font(font(TypeRole::Caption, 100.))
                        .color(c(p().text_secondary)),
                ),
        );
    } else if !s.status.is_empty() {
        list = list.child(
            text(&s.status)
                .wrap()
                .font(font(TypeRole::Caption, 100.))
                .color(c(p().text_secondary)),
        );
    }
    list.children(
        s.downloads
            .rows
            .iter()
            .enumerate()
            .map(|(i, saved)| download_row(s, i, saved)),
    )
}

/// One saved video: poster, title, time, then Play and a quieter Delete.
fn download_row(s: &DesktopState, i: usize, saved: &crate::downloads::Saved) -> El {
    let play = saved.key.clone();
    let delete = play.clone();
    let resume = saved.resume();
    let (label, time) = if resume > 0 {
        ("Resume", remaining_time(saved.duration, resume))
    } else {
        ("Play", format_minutes(saved.duration))
    };
    let art = s
        .art
        .loaded(&saved.key, ArtSlot::Tile)
        .map_or(Art::Missing(kind_icon(saved.kind)), Art::Image);
    let poster_w = space::XL * 2.5;
    row()
        .key(format!("download-{i}"))
        .w_full()
        .items_start()
        .gap(space::MD)
        .py(space::SM)
        .child(art_box(&art, poster_w, poster_w * 1.5).child(tile_edge()))
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::XS)
                .child(
                    text(saved.title.clone())
                        .wrap()
                        .max_lines(2)
                        .font(font(TypeRole::Caption, 200.))
                        .color(c(p().text_primary)),
                )
                .child(
                    text(time)
                        .font(font(TypeRole::Overline, 0.))
                        .color(c(p().text_secondary)),
                )
                .child(
                    row()
                        .mt(space::XS)
                        .items_center()
                        .gap(space::XS)
                        .child(action(format!("play-download-{i}"), label, move |s| {
                            s.play_download(&play)
                        }))
                        .child(quiet_action(
                            format!("delete-download-{i}"),
                            "Delete",
                            move |s| s.delete_download(&delete),
                        )),
                ),
        )
}

/// Borderless text button for an action that should not compete with the one beside it.
fn quiet_action(
    key: String,
    label: &'static str,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    row()
        .key(key)
        .role("button")
        .label(label)
        .focusable(true)
        .on_press(press)
        .h(controls::PILL_H)
        .items_center()
        .px(space::MD)
        .radius(PILL)
        .hover(c(p().surface3))
        .hover_group()
        .child(
            text(label)
                .font(font(TypeRole::Caption, 100.))
                .color(c(p().text_tertiary))
                .group_color(c(p().text_primary)),
        )
}

fn panel(s: &DesktopState, root: El) -> El {
    let mut list = col()
        .key("picker-list")
        .w_full()
        .min_h(0.)
        .grow(1.)
        .gap(space::SM)
        .scroll(rune::ScrollSpec::default());
    // Stays in view under the scrolling list.
    let mut footer = None;
    let title = match &s.panel {
        Panel::Closed => return root,
        Panel::TitleActions => return root.children(detail::more_menu(s)),
        Panel::Downloads => {
            list = downloads_list(s, list);
            "Downloads"
        }
        Panel::Watchlist(item) => {
            let key = item.rating_key.clone();
            list = list
                .child(
                    text("Unavailable on this server.")
                        .font(font(TypeRole::Caption, 100.))
                        .color(c(p().text_secondary)),
                )
                .child(action(
                    "remove-watchlist",
                    "Remove from Watchlist",
                    move |s| {
                        s.panel = Panel::Closed;
                        s.library_command(LibraryCommand::SetWatchlist(key.clone(), false));
                    },
                ));
            &item.title
        }
        Panel::AddToPlaylist(key, _, playlists) => {
            list = list.child(menu_row(
                "new-playlist",
                Lead::Icon(&ICON_LIST),
                "New Playlist",
                DesktopState::new_playlist,
            ));
            for playlist in playlists {
                let key = key.clone();
                let id = playlist.rating_key.clone();
                list = list.child(menu_row(
                    format!("add-to-{id}"),
                    Lead::Icon(&ICON_LAYERS),
                    playlist.title.clone(),
                    move |s| {
                        s.panel = Panel::Closed;
                        s.library_command(LibraryCommand::AddToPlaylist(id.clone(), key.clone()));
                    },
                ));
            }
            "Add to Playlist"
        }
        Panel::Playlist(playlist) => {
            let open = playlist.clone();
            let delete = playlist.clone();
            list = list
                .child(menu_row(
                    "playlist-items",
                    Lead::Icon(&ICON_LAYERS),
                    "View Items",
                    move |s| {
                        s.library_command(LibraryCommand::Playlist(open.clone()));
                    },
                ))
                .child(menu_row(
                    "delete-playlist",
                    Lead::Icon(&ICON_TRASH),
                    "Delete Playlist",
                    move |s| {
                        s.panel = Panel::ConfirmDelete(delete.clone());
                    },
                ));
            &playlist.title
        }
        Panel::ConfirmDelete(playlist) => {
            let key = playlist.rating_key.clone();
            list = list
                .child(
                    action(
                        "confirm-delete-playlist",
                        format!("Delete {}", playlist.title),
                        move |s| {
                            s.panel = Panel::Closed;
                            s.library_command(LibraryCommand::DeletePlaylist(key.clone()));
                        },
                    )
                    .w_full(),
                )
                .child(action("cancel-delete", "Cancel", |s| s.panel = Panel::Closed).w_full());
            "Delete Playlist?"
        }
        Panel::Speed => {
            for rate in crate::quality::Speed::RATES {
                if let Some(speed) = crate::quality::Speed::new(rate) {
                    let selected = s
                        .player
                        .as_ref()
                        .is_some_and(|(_, t)| t.playback_rate == rate);
                    list = list.child(menu_row(
                        format!("speed-{rate}"),
                        Lead::Choice(selected),
                        format!("{rate}×"),
                        move |s| s.send(Command::Configure(Setting::Speed(speed))),
                    ));
                }
            }
            "Playback speed"
        }
        Panel::Profiles(users) => {
            for (i, user) in users.iter().enumerate() {
                let id = user.uuid.clone();
                let pin = user.protected;
                let label = if pin {
                    format!("{}  ·  PIN", user.title)
                } else {
                    user.title.clone()
                };
                list = list.child(menu_row(
                    format!("profile-{i}"),
                    Lead::Icon(&ICON_USERS),
                    label,
                    move |s| s.profile(id.clone(), pin),
                ));
            }
            "Plex Home"
        }
        Panel::FriendsLoading => {
            list = list.child(
                el().w_full()
                    .py(space::XL)
                    .center()
                    .role("status")
                    .label("Loading Plex friends")
                    .child(spinner(space::XL).color(c(p().text_secondary))),
            );
            "Invite Friends"
        }
        Panel::Friends { users, selected } => {
            let creating = s.room.room_id.is_empty();
            if users.is_empty() {
                list = list.child(
                    text(if creating || s.room.participants.len() < 2 {
                        "Add Plex friends at plex.tv to invite them to Watch Together."
                    } else {
                        "Everyone on your Plex friends list is already in this room."
                    })
                    .wrap()
                    .font(font(TypeRole::Caption, 100.))
                    .color(c(p().text_secondary)),
                );
            }
            for user in users {
                let id = user.id;
                list = list.child(menu_row(
                    format!("friend-{id}"),
                    Lead::Choice(selected.contains(&id)),
                    user.name(),
                    move |s| s.toggle_friend(id),
                ));
            }
            // A room can open with just you in it. An invitation needs someone to send it to.
            footer = (creating || !users.is_empty()).then(|| {
                let label = match (creating, selected.len()) {
                    (true, 0) => "Create Room".into(),
                    (true, 1) => "Create Room with 1 friend".into(),
                    (true, n) => format!("Create Room with {n} friends"),
                    (false, n) => format!("Send Invites ({n})"),
                };
                enabled(
                    button(
                        "send-invites",
                        label,
                        Some(&ICON_USERS),
                        Tone::Primary,
                        DesktopState::invite_selected,
                    )
                    .w_full(),
                    creating || !selected.is_empty(),
                )
            });
            "Invite Friends"
        }
        Panel::Servers => {
            list = list
                .child(menu_row(
                    "home-profiles",
                    Lead::Icon(&ICON_USERS),
                    "Switch Plex Home Profile",
                    |s| {
                        s.panel = Panel::Closed;
                        s.send(Command::Profiles);
                    },
                ))
                .child(menu_row(
                    "downloads",
                    Lead::Icon(&ICON_DOWNLOAD),
                    "Downloads",
                    |s| s.panel = Panel::Downloads,
                ))
                .child(menu_row(
                    "toggle-theme",
                    Lead::Icon(if s.light_mode { &ICON_MOON } else { &ICON_SUN }),
                    if s.light_mode {
                        "Use Dark Mode"
                    } else {
                        "Use Light Mode"
                    },
                    DesktopState::toggle_theme,
                ))
                .child(sidebar_group_label("Servers"));
            for (i, server) in s.servers.iter().enumerate() {
                list = list.child(menu_row(
                    format!("server-{i}"),
                    Lead::Choice(s.active_server == Some(i)),
                    server.name.clone(),
                    move |s| {
                        s.panel = Panel::Closed;
                        if s.active_server != Some(i) {
                            s.send(Command::Switch(i));
                        }
                    },
                ));
            }
            footer = Some(menu_row(
                "sign-out",
                Lead::Icon(&ICON_LOG_OUT),
                "Sign Out",
                |s| s.send(Command::SignOut),
            ));
            "Account and Servers"
        }
        Panel::List {
            thumbnails,
            title,
            entries,
            cursor,
        } => {
            if entries.is_empty() {
                list = list.child(
                    text("No results")
                        .font(font(TypeRole::Body, 100.))
                        .color(c(p().text_secondary)),
                );
            }
            for (i, entry) in entries.iter().enumerate() {
                if let crate::catalog::Entry::Playable(item, info) = entry
                    && let MediaItem::Tv(ep) = item.as_ref()
                {
                    let watched = info.watched || s.item_watch_state(item) == WatchState::Watched;
                    let title = format!(
                        "{} · {}",
                        episode_code(ep.season_index, ep.episode_index),
                        ep.title
                    );
                    let h = DOCK_THUMB_H;
                    let art = thumbnails
                        .episode(item.key())
                        .map_or(Art::Missing(&ICON_TV), Art::Image);
                    let thumbnail = art_box(
                        &art,
                        h * primitive::HERO_BACKDROP.w as f32 / primitive::HERO_BACKDROP.h as f32,
                        h,
                    )
                    .child(tile_edge());
                    let progress = media_item_progress_pct(item);
                    let meta = col()
                        .grow(1.)
                        .min_w(0.)
                        .gap(space::XS)
                        .child(
                            text(title.clone())
                                .font(font(TypeRole::Caption, 200.))
                                .color(c(p().text_primary))
                                .truncate(),
                        )
                        .child(
                            text(if watched {
                                format!("{} · Watched", format_minutes(ep.duration_ms))
                            } else {
                                format_minutes(ep.duration_ms)
                            })
                            .font(font(TypeRole::Overline, 100.))
                            .color(c(p().text_secondary)),
                        )
                        .children((progress > 0).then(|| {
                            controls::progress_bar(
                                progress,
                                el().w_full().fill(a(p().text_primary, veil::TRACK)),
                                p().accent,
                            )
                        }));
                    list = list.child(
                        row()
                            .key(format!("result-{i}"))
                            .role("button")
                            .label(title)
                            .focusable(true)
                            .items_center()
                            .padding(space::SM)
                            .w_full()
                            .gap(space::SM)
                            .radius(tokens::tile_radius())
                            .fill(c(if i == *cursor {
                                p().surface3
                            } else {
                                p().surface1
                            }))
                            .hover(c(p().surface3))
                            .on_press(move |s: &mut DesktopState| s.choose_entry(i))
                            .child(thumbnail)
                            .child(meta),
                    );
                    continue;
                }
                let glyph = match entry {
                    crate::catalog::Entry::Folder { .. } => &ICON_LAYERS,
                    crate::catalog::Entry::Playable(item, _) => kind_icon(item.media_kind()),
                };
                let row = menu_row(
                    format!("result-{i}"),
                    Lead::Icon(glyph),
                    entry.title(),
                    move |s| s.choose_entry(i),
                );
                list = list.child(if i == *cursor {
                    row.fill(c(p().surface3))
                } else {
                    row
                });
            }
            title.as_str()
        }
        Panel::Settings if !s.video_settings_available() => return root,
        Panel::Settings => {
            list = settings(s, list);
            "Playback"
        }
    };
    let sheet = col()
        .key("picker")
        .modal(true, |s: &mut DesktopState| s.panel = Panel::Closed)
        .role("dialog")
        .label(title.to_owned())
        // Flush with the window, so nothing of the page shows around its outer edges.
        .pin(None, Some(0.0), Some(0.0), Some(0.0))
        .w(ROOM_DRAWER_W + space::XL)
        .padding(space::LG)
        .gap(space::LG)
        .corners([tokens::sheet_radius(), 0.0, 0.0, tokens::sheet_radius()])
        .fill(c(p().surface1))
        .border(space::LINE, a(p().text_primary, veil::RAISED))
        .child(
            row()
                .items_center()
                .w_full()
                .gap(space::MD)
                .child(
                    text(title.to_owned())
                        .font(font(TypeRole::Title, 300.))
                        .color(c(p().text_primary))
                        .grow(1.)
                        .truncate(),
                )
                .child(icon_button("close-picker", "Close", &ICON_CLOSE, |s| {
                    s.panel = Panel::Closed
                })),
        )
        .child(list)
        .children(footer);
    root.child(
        el().absolute(0., 0.)
            .w_full()
            .h_full()
            .fill(shade(veil::GLASS))
            .on_press(|s: &mut DesktopState| s.panel = Panel::Closed),
    )
    .child(sheet)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn long_titles_clamp_on_a_word_boundary() {
        const LINES: usize = 2;
        let title = "The Extremely Long Unbroken Subtitle And Cinema Title That Stress Tests \
            Truncation Across Cards, Headers And Players";
        let style = font(TypeRole::Display, 0.0);
        let width = ROOM_DRAWER_W;
        let clamped = clamp_words(title, style, width, LINES);
        let head = clamped.strip_suffix('…').unwrap_or_default();
        assert!(
            !head.is_empty(),
            "expected an ellipsis cut, got `{clamped}`"
        );
        let words: Vec<&str> = head.split(' ').collect();
        let source: Vec<&str> = title.split_whitespace().collect();
        // Every word but the last is whole and in order; the last loses only trailing punctuation.
        let (last, whole) = words.split_last().unwrap_or((&"", &[]));
        assert_eq!(whole, &source[..whole.len()]);
        assert_eq!(
            *last,
            source[whole.len()].trim_end_matches(|c: char| c.is_ascii_punctuation())
        );
        let lines = rune::text::measure(&clamped, &[], style, Some(width)).1
            / rune::text::measure("Ag", &[], style, None).1;
        assert!(lines <= LINES as f32 + 0.01, "{lines} lines");
        assert_eq!(
            clamp_words("First  Light\nReturns", style, 10_000.0, LINES),
            "First Light Returns"
        );
    }

    #[test]
    fn avatars_use_the_first_and_last_word() {
        for (name, expected) in [
            ("Viewer 1", "V1"),
            ("Viewer 2", "V2"),
            ("Maya", "M"),
            ("Mary Jane van Dyke", "MD"),
            ("  ", ""),
        ] {
            assert_eq!(initials(name), expected, "{name}");
        }
    }

    #[test]
    fn episode_codes_and_durations_are_compact() {
        assert_eq!(episode_code(1, 1), "S1 · E1");
        assert_eq!(episode_code(10, 10), "S10 · E10");
        assert_eq!(format_minutes(240_000), "4m");
        assert_eq!(format_minutes(3_900_000), "1h 5m");
    }
}
