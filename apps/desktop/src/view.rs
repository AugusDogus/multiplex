//! Multiplex dark-cinema Rune UI shell (`Hero`, `Shelf`/`Tile`, `Room`, and `Transport`).
//!
//! Zero raw visual tokens: every color, corner radius, spacing step, translucency, focus metric,
//! and motion spring is sourced from `mpx-tokens` via `crate::tokens`, and artwork hues come
//! from the per-title key colors in `crate::artwork`.

use std::f32::consts::{FRAC_PI_2, PI};
use std::sync::Arc;

use mpx_protocol::{MediaItem, MediaKind, Participant};
use mpx_tokens::{Palette, Rgba8, TypeRole, focus, primitive};
use rune::{Color, Cx, El, Icon, LoopSpec, Phase, SurfaceFit, TextStyle, col, el, icon, row, text};

use crate::artwork::{ArtSlot, Artwork};
use crate::playback::{PlaybackBackend, PlaybackTelemetry, SeekTarget, VideoSurface};
use crate::state::{
    DesktopState, FocusTarget, LibraryTab, Screen, SidebarPage, TransportControl, WatchState,
    media_item_progress_pct, media_item_subtitle, media_item_title, media_kind_badge,
};
use crate::tokens::{self, space, veil};
use crate::{
    in_window::Setting,
    live::{Command, LibraryCommand},
    net::PinnedSource,
    servers::{Libraries, Server, ServerLibrary, SidebarPin},
    state::Panel,
};

pub(crate) const P: Palette = tokens::desktop_palette(false);
const VIEW_W: f32 = crate::DEFAULT_WINDOW_SIZE.0;
const VIEW_H: f32 = crate::DEFAULT_WINDOW_SIZE.1;
const HEADER_H: f32 = space::XL + space::LG;
/// Hero synopsis measure: the token hero copy width (~60ch at the caption size, as on Web).
const HERO_SYNOPSIS_W: f32 = VIEW_W * primitive::HERO_LOGO_MAX_WIDTH_PCT / 100.0;
/// Watch Together drawer width: seven tenths of the token hero copy measure (28% of the window).
const ROOM_DRAWER_W: f32 = HERO_SYNOPSIS_W * 0.7;
/// Hero synopsis line clamp.
const HERO_SYNOPSIS_LINES: usize = 2;
const SHELF_DENSITY: f32 = 0.68;
const AVATAR: f32 = VIEW_H * primitive::ROOM_AVATAR_VH / 100.0 * SHELF_DENSITY;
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
static ICON_SKIP_BACK: Icon = Icon {
    name: "skip-back",
    view: 24.0,
    body: r#"<path d="M19 20 9 12l10-8v16ZM5 19V5" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
};
static ICON_SKIP_FORWARD: Icon = Icon {
    name: "skip-forward",
    view: 24.0,
    body: r#"<path d="M5 4l10 8-10 8V4ZM19 5v14" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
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
static ICON_INFO: Icon = Icon {
    name: "info",
    view: 24.0,
    body: r#"<path d="M12 11v5M12 8h.01M21 12a9 9 0 1 1-18 0 9 9 0 0 1 18 0Z" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/>"#,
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
const COMPACT_HERO_H: f32 = space::XL * 7.2;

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
    [P.host, P.sync_active, P.accent, P.warning, P.live][index % 5]
}

fn initials(name: &str) -> String {
    name.chars()
        .filter(|ch| ch.is_alphanumeric())
        .take(2)
        .collect::<String>()
        .to_uppercase()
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

/// Indeterminate activity ring. The owning control names what is in progress.
fn spinner(size: f32) -> El {
    icon(&ICON_SPINNER, size).looping(LoopSpec::rotation(SPIN_SECS).essential(true))
}

/// Covers a button's label with a spinner while its action runs, so the button keeps its size.
fn busy(button: El) -> El {
    button.disabled(true).child(
        el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
            .radius(PILL)
            .center()
            .fill(c(P.surface2))
            .child(spinner(space::MD + space::XS).color(c(P.text_primary))),
    )
}

/// Translucent frosted glass surface over artwork.
fn glass(e: El, radius: f32) -> El {
    e.radius(radius)
        .fill(a(P.surface1, veil::GLASS))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(P.text_primary, veil::FAINT))
}

/// Keyboard focus ring drawn inside a card frame. It never changes the card's layout box, so
/// every card in a row keeps the same size, gap, and caption baseline.
fn focus_ring(radius: f32) -> El {
    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .radius(radius)
        .border(tokens::focus_outline_width(), c(P.text_primary))
}

/// Hairline over a tile's artwork, so white-edged posters keep a crisp edge on the canvas.
fn tile_edge() -> El {
    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .radius(tokens::tile_radius())
        .border(space::LINE, a(P.text_primary, veil::RAISED))
}

/// Root Multiplex desktop view driven by [`DesktopState`].
pub fn view(s: &DesktopState, cx: &mut Cx<DesktopState>) -> El {
    if let Some((title, tel)) = &s.player
        && !matches!(
            tel.interop,
            crate::playback::ZeroCopyInteropHandle::ExternalWindow
        )
    {
        return player_view(s, title, tel, cx.is_full_screen());
    }
    let sidebar_w = if s.sidebar_collapsed { 0.0 } else { SIDEBAR_W };
    let drawer_w = ROOM_DRAWER_W;
    let drawer = room_drawer(s);
    let inset_w = (cx.window_size().0 - sidebar_w - space::MD).max(320.0);
    let width =
        (inset_w - space::XL * 2.0 - if drawer { drawer_w + space::XL } else { 0.0 }).max(240.0);

    let main = match s.screen {
        Screen::Home => col()
            .key("multiplex-catalog")
            .grow(1.0)
            .min_w(0.0)
            .gap(space::XL)
            .child(featured_card(s, width))
            .child(shelves_section(s, width)),
        Screen::Library(tab) => col()
            .key("multiplex-catalog")
            .grow(1.0)
            .min_w(0.0)
            .child(library_section(s, tab, width)),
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
        .fill(c(P.canvas))
        .border(space::LINE, a(P.text_primary, veil::FAINT))
        .clip_rounded(space::LG)
        .pb(if prompt || transport { space::MD } else { 0.0 })
        .child(header_bar(s))
        .child(
            el().w_full()
                .h(space::LINE)
                .fill(a(P.text_primary, veil::FAINT)),
        )
        .child(body);

    if s.pin_expired {
        inset = inset.child(row().px(space::XL).pt(space::SM).child(action(
            "retry-pin",
            "Request new PIN  ·  Enter",
            DesktopState::retry_pin,
        )));
    }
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
                        .color(c(P.text_secondary))
                        .truncate(),
                ),
        );
    }
    if transport {
        inset = inset.child(
            row()
                .px(space::XL)
                .pt(space::SM)
                .child(transport_overlay(s)),
        );
    }

    let mut root = row()
        .key("multiplex-root")
        .role("main")
        .label("Multiplex Desktop")
        .w_full()
        .h_full()
        .fill(c(P.surface1));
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

/// Compact v1 rounded featured hero card inside the inset canvas so Continue Watching & shelves
/// sit cleanly above the fold while keeping artwork atmosphere and Play / Watch Together actions.
fn featured_card(s: &DesktopState, width: f32) -> El {
    let (id, kind) = if let Some(item) = s.featured_item() {
        (item.key(), item.media_kind())
    } else if let Some(show) = s.featured_show() {
        (show.key.as_str(), MediaKind::Tv)
    } else {
        return col().key("hero-block").w_full().child(hero_section(s));
    };
    let art = Artwork::new(id, kind);
    let key = art.keys.key;
    let full = |e: El| e.pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0));
    let backdrop = el()
        .key("hero-backdrop")
        .role("img")
        .label(format!("Featured artwork: {}", s.active_title))
        .pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .clip_rounded(space::LG)
        .child(
            el().key("hero-art")
                .pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
                .pixels_fit(&s.art.by_key(id, kind, ArtSlot::Backdrop), SurfaceFit::Fill),
        )
        .child(full(el()).linear_gradient(
            FRAC_PI_2,
            [
                (0.0, a(P.surface1, 0.94)),
                (0.58, a(P.surface1, 0.78)),
                (1.0, a(P.surface1, 0.35)),
            ],
        ))
        .child(full(el()).radial_gradient(
            [0.14, 0.72],
            [width * 0.55, COMPACT_HERO_H * 0.9],
            [(0.0, a(key, veil::SOFT)), (1.0, a(key, 0.0))],
        ));

    el().key("hero-block")
        .w_full()
        .min_h(COMPACT_HERO_H)
        .radius(space::LG)
        .fill(c(P.surface1))
        .border(space::LINE, a(P.text_primary, veil::FAINT))
        .clip_rounded(space::LG)
        .child(backdrop)
        .child(
            col()
                .w_full()
                .min_h(COMPACT_HERO_H)
                .px(space::XL)
                .py(space::LG)
                .justify_end()
                .child(hero_section(s)),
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
        c(P.text_primary)
    } else {
        c(P.text_secondary)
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
            c(P.surface3)
        } else {
            a(P.surface1, 0.0)
        })
        .hover(c(P.surface2))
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
        .hover(c(P.surface3))
        .press_scale(PRESS_SCALE)
        .child(glyph)
}

/// Pin toggle for one library on the More page: solid while pinned, outline while not.
fn sidebar_pin_button(s: &DesktopState, id: &str, title: &str, source: &Arc<PinnedSource>) -> El {
    let pinned = s.is_pinned(source);
    let verb = if pinned { "Unpin" } else { "Pin" };
    let glyph = if s.pin_pending(source) {
        spinner(space::LG).color(c(P.text_secondary))
    } else if pinned {
        icon(&ICON_PIN_SOLID, space::LG).color(c(P.text_primary))
    } else {
        icon(&ICON_PIN, space::LG)
            .color(c(P.text_tertiary))
            .group_color(c(P.text_primary))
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
                    .child(spinner(space::MD).color(c(P.text_tertiary))),
            ),
        ],
        Libraries::Failed(error) => vec![
            // The retry button is taller than a heading, so it takes the place of its padding.
            heading()
                .pt(space::XS)
                .child(
                    el().role("img")
                        .label(format!("{} is offline. {error}", server.name))
                        .help(error.clone())
                        .child(icon(&ICON_ALERT, space::MD).color(c(P.text_tertiary))),
                )
                .child(el().grow(1.0))
                .child(
                    sidebar_icon_button(
                        format!("sidebar-server-retry-{index}"),
                        format!("Retry {}", server.name),
                        icon(&ICON_REFRESH, space::LG)
                            .color(c(P.text_tertiary))
                            .group_color(c(P.text_primary)),
                    )
                    .on_press(move |state: &mut DesktopState| state.retry_server(index)),
                ),
            sidebar_note("No libraries available"),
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
        .color(c(P.text_tertiary))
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
        .color(c(P.text_tertiary))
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
        .hover(c(P.surface2))
        .child(
            icon(&MULTIPLEX_LOGO, space::XL)
                .key("multiplex-brand-mark")
                .role("img")
                .label("Multiplex logo")
                .color(c(P.text_primary)),
        )
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::LINE)
                .child(
                    text("Multiplex")
                        .font(font(TypeRole::Caption, 300.0))
                        .color(c(P.text_primary))
                        .truncate(),
                )
                .child(
                    text(server_sub)
                        .font(font(TypeRole::Overline, 0.0))
                        .color(c(P.text_tertiary))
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
                    matches!(s.screen, Screen::Library(_)) && !active_pin,
                    |state| state.set_sidebar_page(SidebarPage::All),
                )));
            if s.is_live() && s.shelves.is_empty() {
                nav = nav.child(action("downloads", "Downloads", |state| {
                    state.panel = Panel::Downloads;
                }));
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
    let sync_snap = s.room.syncplay.snapshot();
    let in_room = !s.room.room_id.is_empty();
    let (headline, detail) = if in_room {
        (s.room.room_title.clone(), s.room.sync_status().into())
    } else if let Some(user) = &s.user_name {
        (
            user.clone(),
            s.server_name.clone().unwrap_or_else(|| "Connected".into()),
        )
    } else if let Some(server) = &s.server_name {
        (server.clone(), String::from("Connected"))
    } else {
        (String::from("Watch Together"), String::from("Press R"))
    };
    let sync_tint = sync_color(s.room.sync_status());
    let footer = row()
        .key("header-sync-status")
        .role("button")
        .label(if s.servers.is_empty() {
            format!("Watch Together: {headline}, sync #{}", sync_snap.command_id)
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
        .hover(c(P.surface2))
        .child(avatar(
            &headline,
            if in_room { sync_tint } else { P.text_secondary },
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
                        .color(c(P.text_primary))
                        .truncate(),
                )
                .child(
                    text(detail)
                        .font(font(TypeRole::Overline, 0.0))
                        .color(if in_room {
                            c(sync_tint)
                        } else {
                            c(P.text_tertiary)
                        })
                        .truncate(),
                ),
        )
        .child(icon(&ICON_CHEVRON_DOWN, space::MD).color(c(P.text_tertiary)));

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

/// v1 sticky top bar inside the inset canvas: sidebar toggle + breadcrumb on the left,
/// bordered Search trigger on the right.
fn header_bar(s: &DesktopState) -> El {
    let crumb_label: String = match s.screen {
        Screen::Home => String::from("Home"),
        Screen::Library(LibraryTab::Downloads) => String::from("Home  ›  Downloads"),
        Screen::Library(LibraryTab::Catalog) => s.shelves.get(s.selection.0).map_or_else(
            || String::from("Home  ›  Library"),
            |shelf| format!("Home  ›  {}", shelf.title),
        ),
        Screen::Rooms => String::from("Home  ›  Watch Together"),
    };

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
        .hover(c(P.surface2))
        .child(icon(&ICON_PANEL_LEFT, space::LG).color(c(P.text_secondary)));

    let leading = row()
        .items_center()
        .gap(space::MD)
        .child(toggle)
        .child(
            el().w(space::LINE)
                .h(space::LG)
                .fill(a(P.text_primary, veil::FAINT)),
        )
        .child(
            text(crumb_label)
                .font(font(TypeRole::Caption, 200.0))
                .color(c(P.text_primary))
                .truncate(),
        );

    let mut end = row().items_center().gap(space::SM);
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
            .fill(c(P.surface1))
            .border(space::LINE, a(P.text_primary, veil::RAISED))
            .hover(c(P.surface2))
            .child(icon(&ICON_SEARCH, space::MD + space::XS).color(c(P.text_secondary)))
            .child(
                text(query.map_or_else(|| "Search".to_owned(), |q| format!("{q}_")))
                    .font(font(TypeRole::Caption, 100.0))
                    .color(c(P.text_secondary))
                    .truncate(),
            );
        if query.is_none() {
            search = search.child(
                el().px(space::XS + space::XS / 2.0)
                    .py(space::LINE)
                    .radius(space::XS)
                    .fill(c(P.surface2))
                    .border(space::LINE, a(P.text_primary, veil::FAINT))
                    .child(
                        text(shortcut)
                            .font(font(TypeRole::Overline, 100.0))
                            .color(c(P.text_tertiary)),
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
        .justify_between()
        .child(leading)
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

fn utility(
    key: &'static str,
    label: &'static str,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    el().key(key)
        .role("button")
        .label(label)
        .on_press(press)
        .focusable(true)
        .px(space::LG)
        .py(space::SM)
        .radius(PILL)
        .fill(a(P.surface2, veil::GLASS))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(P.text_primary, veil::SOFT))
        .hover(c(P.surface3))
        .child(
            text(label)
                .font(font(TypeRole::Caption, 100.))
                .color(c(P.text_primary)),
        )
}

fn hero_section(s: &DesktopState) -> El {
    let featured = s.featured_item();
    let cta_focused = s.focus_visible && s.focus == FocusTarget::HeroCta;

    let cta_label = if !s.is_live() {
        "Play Featured"
    } else if s.featured_show().is_some() {
        "Episodes"
    } else if featured.is_some_and(|item| crate::catalog::resume_ms(item) > 0) {
        "Resume"
    } else if s.active_kind == MediaKind::Photo {
        "Open photo"
    } else {
        "Play"
    };
    let mut cta = row()
        .key("hero-cta")
        .role("button")
        .label(cta_label)
        .focusable(true)
        .items_center()
        .gap(space::SM)
        .px(space::XL)
        .py(space::SM - space::XS / 2.0)
        .radius(PILL)
        .fill(c(P.text_primary))
        .motion(tokens::lift_spring())
        .hover_scale(focus::HOVER_SCALE)
        .press_scale(PRESS_SCALE)
        .shadow(space::SM, space::XL, a(P.canvas, veil::GLASS))
        .on_press(|state: &mut DesktopState| state.play_selected())
        .child(icon(&ICON_PLAY, space::XL).color(c(P.on_accent)))
        .child(
            text(cta_label)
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

    let room_button = row()
        .key("hero-room")
        .role("button")
        .label("Toggle Watch Together Room")
        .on_press(DesktopState::toggle_room_panel)
        .focusable(true)
        .items_center()
        .gap(space::SM)
        .px(space::LG)
        .py(space::SM + space::XS / 2.0)
        .radius(PILL)
        .fill(a(P.surface2, veil::GLASS))
        .backdrop_blur(space::XL)
        .border(space::LINE, a(P.text_primary, veil::TRACK))
        .hover(c(P.surface3))
        .child(icon(&ICON_USERS, space::LG).color(c(P.text_primary)))
        .child(
            text(if s.show_room_panel {
                "Hide Room"
            } else {
                "Watch Together"
            })
            .font(font(TypeRole::Caption, 200.0))
            .color(c(P.text_primary)),
        );

    let synopsis = match featured {
        Some(MediaItem::Movie(m)) => m.summary.clone(),
        // The episode's own Continue Watching summary; the series synopsis only when it has none.
        Some(MediaItem::Tv(ep)) => s.synopses.get(&ep.rating_key).cloned().or_else(|| {
            s.show_position(&ep.series_rating_key)
                .and_then(|(tab, index)| s.shelf_shows(tab).get(index))
                .and_then(|show| show.summary.clone())
        }),
        _ => s.featured_show().and_then(|show| show.summary.clone()),
    };

    let (title, meta) = match featured {
        Some(item @ (MediaItem::Movie(_) | MediaItem::Tv(_))) => {
            let (title, meta) = media_headings(item);
            match time_left(item) {
                Some(left) => (title, format!("{meta} · {left}")),
                None => (title, meta),
            }
        }
        _ => (s.active_title.clone(), s.active_subtitle.clone()),
    };
    let mut copy = col()
        .gap(space::XS + space::XS / 2.0)
        .max_w(VIEW_W * primitive::HERO_LOGO_MAX_WIDTH_PCT / 100.0 * 1.4)
        .child(
            text(title)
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
    if let Some(summary) = synopsis.filter(|text| !text.trim().is_empty())
        && summary != s.active_subtitle
    {
        let style = font(TypeRole::Caption, 0.0);
        copy = copy.child(
            text(clamp_words(
                &summary,
                style,
                HERO_SYNOPSIS_W,
                HERO_SYNOPSIS_LINES,
            ))
            .key("hero-synopsis")
            .wrap()
            .max_lines(HERO_SYNOPSIS_LINES)
            .max_w(HERO_SYNOPSIS_W)
            .mt(space::XS)
            .font(style)
            .color(c(P.text_secondary))
            .text_shadow(0.0, space::XS / 2.0, space::LG, a(P.canvas, veil::GLASS)),
        );
    }

    let mut actions = row()
        .items_center()
        .gap(space::LG)
        .child(cta)
        .child(room_button);
    let detailed = featured
        .is_some_and(|item| crate::catalog::PlaylistType::for_item(item).is_some())
        || s.featured_show().is_some()
        || s.discover_key().is_some();
    if s.is_live() && detailed && !s.details {
        actions = actions.child(
            el().key("hero-info")
                .role("button")
                .label("Details")
                .focusable(true)
                .on_press(|state: &mut DesktopState| state.details = true)
                .size(space::XL + space::LG, space::XL + space::LG)
                .radius(PILL)
                .center()
                .fill(a(P.surface2, veil::GLASS))
                .backdrop_blur(space::XL)
                .border(space::LINE, a(P.text_primary, veil::TRACK))
                .hover(c(P.surface3))
                .child(icon(&ICON_INFO, space::LG).color(c(P.text_primary))),
        );
    }
    // Secondary item actions live in the detail state (tile press or `i`), not the Home hero.
    if s.is_live() && s.details {
        let mut tools = row().items_center().gap(space::SM);
        let watch_target = if let Some(item @ (MediaItem::Movie(_) | MediaItem::Tv(_))) = featured {
            if let MediaItem::Tv(ep) = item
                && !ep.series_rating_key.is_empty()
            {
                let id = ep.series_rating_key.clone();
                let title = ep.series_title.clone();
                tools = tools.child(utility("episodes", "Episodes", move |s| {
                    s.send(Command::Children(id.clone(), title.clone()))
                }));
            }
            if !s.show_room_panel {
                tools = tools.child(utility("download", "Download", |s| {
                    if let Some(item) = s.featured_item() {
                        s.send(Command::Download(Box::new(item.clone())));
                    }
                }));
            }
            Some((item.key().to_owned(), s.item_watch_state(item)))
        } else {
            s.featured_show()
                .map(|show| (show.key.clone(), s.show_watch_state(show)))
        };
        if let Some((key, state)) = watch_target {
            if state.can_mark_watched() {
                let mark_key = key.clone();
                tools = tools.child(utility("mark-watched", "Mark watched", move |s| {
                    s.send(Command::Watched(mark_key.clone(), true))
                }));
            }
            if state.can_mark_unwatched() {
                tools = tools.child(utility("mark-unwatched", "Mark unwatched", move |s| {
                    s.send(Command::Watched(key.clone(), false))
                }));
            }
            actions = actions.child(tools);
        }
    }
    if s.is_live() && s.details {
        actions = actions.w_full().flex_wrap();
        if let Some(item) = featured
            && let Some(kind) = crate::catalog::PlaylistType::for_item(item)
        {
            let key = item.key().to_owned();
            actions = actions.child(utility("add-playlist", "Add to Playlist", move |s| {
                s.library_command(LibraryCommand::ChoosePlaylist(key.clone(), kind));
            }));
            if crate::catalog::resume_ms(item) > 0 {
                let key = item.key().to_owned();
                actions = actions.child(utility(
                    "remove-recent",
                    "Remove from Continue Watching",
                    move |s| {
                        s.library_command(LibraryCommand::RemoveRecent(key.clone()));
                    },
                ));
            }
        }
        if let Some(key) = s.discover_key() {
            let add = !s.watchlist.iter().any(|entry| entry.rating_key == key);
            let label = if add {
                "Add to Watchlist"
            } else {
                "Remove from Watchlist"
            };
            let key = key.to_owned();
            actions = actions.child(utility("toggle-watchlist", label, move |s| {
                s.library_command(LibraryCommand::SetWatchlist(key.clone(), add));
            }));
        }
    }
    col()
        .key("multiplex-hero")
        .role("region")
        .label("Featured Hero")
        .w_full()
        .gap(space::LG)
        .child(copy)
        .child(actions)
}

fn format_room_participants(users: &[crate::net::User]) -> String {
    let names: Vec<&str> = users
        .iter()
        .map(crate::net::User::name)
        .filter(|name| !name.is_empty())
        .collect();
    match names.as_slice() {
        [] => String::from("Watch Together session"),
        [only] => (*only).to_owned(),
        [first, second] => format!("{first} and {second}"),
        [first, rest @ ..] => format!("{first} and {} others", rest.len()),
    }
}

/// Active rooms, first on Home. Rendered only while there is a room to open.
fn watch_together_row(s: &DesktopState, width: f32) -> El {
    let rooms = s.rooms();
    let layout = TileLayout::posters(s, width);
    let mut cards = row().w_full().items_start().gap(space::LG).children(
        rooms
            .iter()
            .enumerate()
            .map(|(i, room)| room_card(s, i, room, layout)),
    );
    // Scrolling clips the hover lift, so the row scrolls only when it has to.
    if rooms.len() > layout.count {
        cards = cards.scroll_x().scroll_x_wheel(true);
    }
    col()
        .key("home-watch-together")
        .role("group")
        .label("Watch Together")
        .w_full()
        .gap(space::MD)
        .child(
            text("Watch Together")
                .font(font(TypeRole::Body, 300.0))
                .color(c(P.text_primary)),
        )
        .child(cards)
}

/// Overlapping participant avatars, each cut out of its neighbor by a canvas ring.
fn room_faces(users: &[crate::net::User]) -> El {
    let shown = if users.len() > ROOM_FACES + 1 {
        ROOM_FACES
    } else {
        users.len()
    };
    let size = space::XL + space::XS;
    let seat = |face: El, i: usize| {
        face.border(space::LINE * 2.0, c(P.canvas))
            .ml(if i == 0 { 0.0 } else { -space::SM })
    };
    let mut faces = row()
        .items_center()
        .children(users[..shown].iter().enumerate().map(|(i, user)| {
            // One letter: the next face covers the second.
            let initial: String = user.name().chars().take(1).collect();
            seat(avatar(&initial, seat_color(i), size), i)
        }));
    if users.len() > shown {
        faces = faces.child(seat(
            el().size(size, size)
                .radius(size / 2.0)
                .fill(c(P.surface3))
                .center()
                .child(
                    text(format!("+{}", users.len() - shown))
                        .font(font(TypeRole::Overline, 300.0))
                        .color(c(P.text_primary)),
                ),
            shown,
        ));
    }
    faces
}

fn room_card(s: &DesktopState, i: usize, room: &crate::net::Room, layout: TileLayout) -> El {
    let title = if room.title.is_empty() {
        "Watch Together"
    } else {
        room.title.as_str()
    };
    let joining = s.is_joining(room);
    let people = format_room_participants(&room.users);
    let full = |e: El| e.pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0));

    let badge = row()
        .pin(Some(space::SM), Some(space::SM), None, None)
        .items_center()
        .gap(space::XS)
        .px(space::SM)
        .py(space::XS / 2.0)
        .radius(PILL)
        .fill(a(P.canvas, veil::GLASS))
        .backdrop_blur(space::MD)
        .child(icon(&ICON_USERS, space::MD).color(c(P.text_primary)))
        .child(
            text("Together")
                .font(font(TypeRole::Overline, 300.0))
                .color(c(P.text_primary)),
        );
    // The affordance: play on hover, a spinner from the press until the lobby opens.
    let disc = el()
        .size(DOCK_THUMB_H, DOCK_THUMB_H)
        .radius(PILL)
        .center()
        .fill(c(P.text_primary))
        .shadow(space::XS, space::MD, a(P.canvas, veil::GLASS))
        .child(if joining {
            spinner(space::XL).color(c(P.on_accent))
        } else {
            icon(&ICON_PLAY, space::XL).color(c(P.on_accent))
        });
    let mut cue = full(el())
        .center()
        .fill(a(P.canvas, veil::TRACK))
        .child(disc);
    if !joining {
        cue = cue.group_opacity(0.0, 1.0);
    }

    let mut poster = el()
        .role("img")
        .label(format!("{title} poster"))
        .size(layout.art_w, layout.row_h)
        .radius(tokens::tile_radius())
        .pixels_fit(&s.room_poster(room), SurfaceFit::Fill)
        .clip_rounded(tokens::tile_radius())
        .motion(tokens::lift_spring())
        .group_scale(focus::HOVER_SCALE);
    if !room.users.is_empty() {
        poster = poster.child(
            el().pin(Some(0.0), None, Some(0.0), Some(0.0))
                .h(space::XL * 3.0)
                .linear_gradient(
                    PI,
                    [(0.0, a(P.canvas, 0.0)), (1.0, a(P.canvas, veil::SCRIM))],
                ),
        );
    }
    poster = poster.child(cue).child(badge);
    if !room.users.is_empty() {
        poster = poster.child(
            row()
                .pin(Some(space::SM), None, None, Some(space::SM))
                .child(room_faces(&room.users)),
        );
    }
    poster = poster
        .child(tile_edge())
        .shadow(space::XS, space::MD, a(P.canvas, veil::GLASS));

    col()
        .key(format!("home-room-{i}"))
        .role("button")
        .label(if joining {
            format!("Joining {title}")
        } else {
            format!("Open Watch Together room for {title}, {people}")
        })
        .focusable(true)
        .w(layout.art_w)
        .gap(space::XS)
        .hover_group()
        .press_scale(PRESS_SCALE)
        .on_press(move |state: &mut DesktopState| state.open_home_room(i))
        .child(poster)
        .child(
            text(title)
                .mt(space::XS)
                .font(font(TypeRole::Caption, 200.0))
                .color(c(P.text_secondary))
                .group_color(c(P.text_primary))
                .truncate(),
        )
        .child(
            text(people)
                .font(font(TypeRole::Overline, 0.0))
                .color(c(P.text_tertiary))
                .truncate(),
        )
}

/// Home shelves. The scroll viewport reaches into the page gutter on both sides, so tiles at
/// either edge lift on hover without being cut.
fn shelves_section(s: &DesktopState, width: f32) -> El {
    let visible: Vec<(usize, &mpx_protocol::LibraryShelf)> = if s.is_live() {
        let mut out = Vec::new();
        if let Some(active) = s.shelves.get(s.selection.0)
            && (!active.items.is_empty() || !s.shelf_shows(s.selection.0).is_empty())
        {
            out.push((s.selection.0, active));
        }
        for (i, shelf) in s.shelves.iter().enumerate() {
            if i != s.selection.0 && (!shelf.items.is_empty() || !s.shelf_shows(i).is_empty()) {
                out.push((i, shelf));
            }
        }
        out
    } else {
        s.shelves.iter().enumerate().collect()
    };

    let mut shelves = col()
        .key("multiplex-shelves")
        .role("region")
        .label("Library Shelves")
        .scroll(rune::ScrollSpec::default())
        .w(width + space::SM * 2.0)
        .ml(-space::SM)
        .px(space::SM)
        .grow(1.0)
        .min_h(0.0)
        .gap(space::XL);
    if !s.rooms().is_empty() {
        shelves = shelves.child(watch_together_row(s, width));
    }
    if !s.watchlist.is_empty() {
        shelves = shelves.child(
            col()
                .key("watchlist")
                .role("group")
                .label("Watchlist")
                .w_full()
                .gap(space::MD)
                .child(
                    text("Watchlist")
                        .font(font(TypeRole::Body, 300.))
                        .color(c(P.text_primary)),
                )
                .child(
                    row()
                        .w_full()
                        .scroll_x()
                        .scroll_x_wheel(true)
                        .gap(space::SM)
                        .children(s.watchlist.iter().enumerate().map(|(i, item)| {
                            let title = match item.year {
                                Some(year) => format!("{} · {year}", item.title),
                                None => item.title.clone(),
                            };
                            action(format!("watchlist-{i}"), title, move |s| {
                                s.open_watchlist_item(i)
                            })
                        })),
                ),
        );
    }
    shelves
        .children(visible.into_iter().map(|(shelf_idx, shelf)| {
            let layout = TileLayout::new(s, shelf, width);
            let mut display_items = shelf_tiles(s, shelf_idx, shelf);
            // At rest the hero already features this Continue Watching item; skip the duplicate
            // while the row stays full. Keyboard browsing shows every tile so focus can land.
            if s.is_live()
                && shelf.shelf_id == "recent"
                && shelf_idx == s.selection.0
                && !s.focus_visible
                && !s.details
                && display_items.len() > layout.count
            {
                display_items.retain(|(idx, _)| *idx != s.selection.1);
            }
            let start = if s.is_live() && shelf_idx == s.selection.0 {
                let pos = display_items
                    .iter()
                    .position(|(idx, _)| *idx == s.selection.1)
                    .unwrap_or(0);
                pos.saturating_sub(layout.count - 1)
            } else {
                0
            };
            col()
                .key(format!("shelf-{}", shelf.shelf_id))
                .role("group")
                .label(shelf.title.clone())
                .w_full()
                .gap(space::MD)
                .child(shelf_header(s, shelf_idx, shelf))
                .child(
                    row()
                        .key(format!("shelf-row-{shelf_idx}"))
                        .w_full()
                        .items_start()
                        .gap(space::LG)
                        .children(
                            display_items
                                .into_iter()
                                .skip(start)
                                .take(layout.count)
                                .map(|(tile_idx, item)| {
                                    tile_card(s, shelf_idx, tile_idx, item, layout)
                                }),
                        ),
                )
        }))
        // Zero-height end marker: the column gap leaves breathing room after the last shelf
        // without insetting the scroll viewport from the window's bottom edge.
        .child(el().key("shelves-end").w_full().h(0.0))
}

/// Home shelf heading. Library shelves drill into Library (`Movies ›` over the server name);
/// Continue Watching stays a plain heading.
fn shelf_header(s: &DesktopState, shelf_idx: usize, shelf: &mpx_protocol::LibraryShelf) -> El {
    let title = text(shelf.title.as_str())
        .font(font(TypeRole::Body, 300.0))
        .color(c(P.text_primary));
    if !s.is_live() || shelf.shelf_id == "recent" {
        return title;
    }
    let mut header = col()
        .key(format!("shelf-open-{shelf_idx}"))
        .role("link")
        .label(format!("Open {} in Library", shelf.title))
        .focusable(true)
        .on_press(move |state: &mut DesktopState| state.open_library(Some(shelf_idx)))
        .gap(space::LINE * 2.0)
        .child(
            row().items_center().gap(space::SM).child(title).child(
                text("›")
                    .font(font(TypeRole::Body, 300.0))
                    .color(c(P.text_tertiary)),
            ),
        );
    if let Some(server) = &s.server_name {
        header = header.child(
            text(server.as_str())
                .font(font(TypeRole::Overline, 0.0))
                .color(c(P.text_tertiary))
                .truncate(),
        );
    }
    header
}

/// Tiles for one shelf in [`DesktopState::tile_order`]; the TV library shows one poster per
/// series when shows are loaded.
fn shelf_tiles<'a>(
    s: &'a DesktopState,
    shelf_idx: usize,
    shelf: &'a mpx_protocol::LibraryShelf,
) -> Vec<(usize, Tile<'a>)> {
    let shows = s.shelf_shows(shelf_idx);
    s.tile_order(shelf_idx)
        .into_iter()
        .filter_map(|i| {
            let tile = if !shows.is_empty() {
                shows.get(i).map(Tile::Show)
            } else {
                shelf.items.get(i).map(Tile::Item)
            };
            tile.map(|tile| (i, tile))
        })
        .collect()
}

/// Artwork slot and tile size for a shelf row or Library grid `width` points wide.
#[derive(Clone, Copy)]
struct TileLayout {
    slot: ArtSlot,
    count: usize,
    art_w: f32,
    row_h: f32,
}

impl TileLayout {
    fn new(s: &DesktopState, shelf: &mpx_protocol::LibraryShelf, width: f32) -> Self {
        let slot = ArtSlot::for_shelf(shelf);
        // Continue Watching stills: four per row span the content width, as on Web.
        let (count, aspect) = if slot == ArtSlot::Still {
            (if room_drawer(s) { 3 } else { 4 }, primitive::TILE_STILL)
        } else if matches!(shelf.kind, MediaKind::Movie | MediaKind::Tv) {
            return Self::posters(s, width);
        } else {
            (
                if room_drawer(s) { 4 } else { 6 },
                Artwork::tile_aspect(shelf.kind),
            )
        };
        Self::sized(slot, count, aspect, width)
    }

    fn posters(s: &DesktopState, width: f32) -> Self {
        let count = if room_drawer(s) { 4 } else { 7 };
        Self::sized(ArtSlot::Tile, count, primitive::TILE_POSTER, width)
    }

    fn sized(slot: ArtSlot, count: usize, aspect: mpx_tokens::Aspect, width: f32) -> Self {
        let art_w = ((width + space::LG) / count as f32 - space::LG)
            .floor()
            .max(space::XL);
        Self {
            slot,
            count,
            art_w,
            row_h: art_w * aspect.h as f32 / aspect.w as f32,
        }
    }
}

/// Whether the Watch Together drawer takes width from the page.
fn room_drawer(s: &DesktopState) -> bool {
    s.show_room_panel && s.screen != Screen::Rooms
}

/// Underline text tab used by the Library switcher.
fn underline_tab(
    key: String,
    label: &str,
    active: bool,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    col()
        .key(key)
        .role("tab")
        .label(label.to_owned())
        .focusable(true)
        .on_press(press)
        .gap(space::SM)
        .child(
            text(label.to_owned())
                .font(font(TypeRole::Body, if active { 300.0 } else { 100.0 }))
                .color(c(if active {
                    P.text_primary
                } else {
                    P.text_tertiary
                })),
        )
        .child(
            el().w_full()
                .h(space::LINE * 2.0)
                .radius(PILL)
                .fill(if active {
                    c(P.text_primary)
                } else {
                    a(P.text_primary, 0.0)
                }),
        )
}

fn library_groups(s: &DesktopState) -> Option<El> {
    let browse = &s.section_browse;
    if browse.hubs.is_empty() && browse.collections.is_empty() && browse.playlists.is_empty() {
        return None;
    }
    let mut groups = row()
        .w_full()
        .scroll_x()
        .scroll_x_wheel(true)
        .gap(space::SM);

    for (i, hub) in browse.hubs.iter().enumerate() {
        groups = groups.child(action(format!("hub-{i}"), hub.title.clone(), move |s| {
            s.open_hub(i)
        }));
    }
    for collection in &browse.collections {
        let key = collection.rating_key.clone();
        let title = collection.title.clone();
        groups = groups.child(action(
            format!("collection-{key}"),
            format!("Collection · {title}"),
            move |s| {
                s.library_command(LibraryCommand::Collection(key.clone(), title.clone()));
            },
        ));
    }
    for list in &browse.playlists {
        let list = list.clone();
        groups = groups.child(action(
            format!("playlist-{}", list.rating_key),
            format!("Playlist · {}", list.title),
            move |s| {
                s.panel = Panel::Playlist(list.clone());
            },
        ));
    }
    Some(groups)
}

/// Library screen: underline switcher over server sections (+ Downloads), then a wrapping grid.
fn library_section(s: &DesktopState, tab: LibraryTab, width: f32) -> El {
    let shelves = s.library_shelves();
    let mut switcher = row()
        .key("library-tabs")
        .role("tablist")
        .label("Library sections")
        .items_end()
        .gap(space::XL)
        .children(shelves.iter().map(|&i| {
            let shelf = &s.shelves[i];
            let active = tab == LibraryTab::Catalog && s.selection.0 == i;
            underline_tab(
                format!("library-tab-{i}"),
                &shelf.title,
                active,
                move |state: &mut DesktopState| state.open_library(Some(i)),
            )
        }));
    if s.is_live() {
        switcher = switcher.child(underline_tab(
            "library-tab-downloads".into(),
            "Downloads",
            tab == LibraryTab::Downloads,
            DesktopState::open_downloads,
        ));
    }

    let body = match tab {
        LibraryTab::Catalog => match s.shelves.get(s.selection.0) {
            Some(shelf) if shelves.contains(&s.selection.0) => {
                let shelf_idx = s.selection.0;
                let layout = TileLayout::new(s, shelf, width);
                let count = s.library_count(shelf_idx);
                let grid =
                    row()
                        .key(format!("library-grid-{shelf_idx}"))
                        .role("grid")
                        .label(shelf.title.clone())
                        .w_full()
                        .flex_wrap()
                        .items_start()
                        .gap(space::LG)
                        .children(shelf_tiles(s, shelf_idx, shelf).into_iter().map(
                            |(tile_idx, tile)| tile_card(s, shelf_idx, tile_idx, tile, layout),
                        ));
                let mut body = col().w_full().gap(space::MD);
                if let Some(groups) = library_groups(s) {
                    body = body.child(groups);
                }
                body.child(
                    text(item_count(count))
                        .key("library-count")
                        .font(font(TypeRole::Caption, 0.0))
                        .color(c(P.text_tertiary)),
                )
                .child(grid)
            }
            _ => col().child(
                text("No libraries on this server yet.")
                    .font(font(TypeRole::Body, 100.))
                    .color(c(P.text_secondary)),
            ),
        },
        // The Downloads sheet already lists these rows; avoid duplicate keyed buttons under it.
        LibraryTab::Downloads if matches!(s.panel, Panel::Downloads) => col(),
        LibraryTab::Downloads => downloads_list(s, col().w_full().gap(space::SM)),
    };

    let mut section = col()
        .key("multiplex-library")
        .role("region")
        .label("Library")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(space::LG);
    if tab == LibraryTab::Catalog && s.details {
        section = section.child(hero_section(s));
    } else {
        section = section.child(
            text("Library")
                .key("library-heading")
                .role("heading")
                .font(font(TypeRole::Title, 300.0))
                .color(c(P.text_primary)),
        );
    }
    let sortable = tab == LibraryTab::Catalog
        && s.shelves
            .get(s.selection.0)
            .is_some_and(|shelf| shelf.kind != MediaKind::LiveTv);
    let mut bar = row().w_full().items_center().gap(space::SM).child(
        row()
            .grow(1.0)
            .min_w(0.0)
            .scroll_x()
            .scroll_x_wheel(true)
            .child(switcher),
    );
    if tab == LibraryTab::Catalog
        && let Some(pinned) = s.active_pin()
    {
        let label = if pinned { "Unpin" } else { "Pin" };
        let button = action("library-pin", label, DesktopState::toggle_library_pin);
        bar = bar.child(if s.shelf_pin_pending(s.selection.0) {
            busy(button)
        } else {
            button.disabled(s.pending_pin.is_some())
        });
    }
    if sortable {
        let label = s.library_sort.label();
        bar = bar.child(
            row()
                .key("library-sort")
                .role("button")
                .label(format!("Sort by: {label}"))
                .focusable(true)
                .on_press(DesktopState::cycle_library_sort)
                .items_center()
                .gap(space::XS)
                .px(space::LG)
                .py(space::XS + space::XS / 2.0)
                .radius(PILL)
                .fill(a(P.canvas, veil::GLASS))
                .border(space::LINE, a(P.text_primary, veil::RAISED))
                .hover(a(P.surface3, veil::GLASS))
                .child(
                    text(label)
                        .font(font(TypeRole::Caption, 200.0))
                        .color(c(P.text_primary)),
                )
                .child(icon(&ICON_CHEVRON_DOWN, space::LG).color(c(P.text_secondary))),
        );
    }
    section
        .child(
            col().w_full().child(bar).child(
                el().w_full()
                    .h(space::LINE)
                    .fill(a(P.text_primary, veil::FAINT)),
            ),
        )
        .child(
            col()
                .key("library-content")
                .scroll(rune::ScrollSpec::default())
                .w(width + space::SM * 2.0)
                .ml(-space::SM)
                .px(space::SM)
                .grow(1.0)
                .min_h(0.0)
                .pt(space::SM)
                .child(body),
        )
}

enum Tile<'a> {
    Show(&'a crate::catalog::Show),
    Item(&'a MediaItem),
}
fn tile_card(
    s: &DesktopState,
    shelf_idx: usize,
    tile_idx: usize,
    tile: Tile<'_>,
    layout: TileLayout,
) -> El {
    let TileLayout {
        slot, art_w, row_h, ..
    } = layout;
    let focused = s.focus_visible
        && s.focus
            == FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            };
    let (id, kind, title, subtitle, progress) = match tile {
        Tile::Show(show) => (
            show.key.as_str(),
            MediaKind::Tv,
            show.title.clone(),
            "Episodes  ›".into(),
            0,
        ),
        Tile::Item(item) => {
            let (title, subtitle) = media_headings(item);
            (
                item.key(),
                item.media_kind(),
                title,
                subtitle,
                media_item_progress_pct(item),
            )
        }
    };
    let mut poster = el()
        .key(format!("tile-art-{shelf_idx}-{tile_idx}"))
        .role("img")
        .label(format!("{title} artwork"))
        .size(art_w, row_h)
        .radius(tokens::tile_radius())
        .pixels_fit(&s.art.by_key(id, kind, slot), SurfaceFit::Fill)
        .clip_rounded(tokens::tile_radius())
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
                        .h(space::XS)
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

    // Hairline drawn over the artwork so white-edged posters keep a crisp edge on the canvas;
    // keyboard focus swaps it for the ring without touching the card's box.
    poster = poster
        .child(if focused {
            focus_ring(tokens::tile_radius()).key(format!("tile-focus-{shelf_idx}-{tile_idx}"))
        } else {
            tile_edge()
        })
        .shadow(space::XS, space::MD, a(P.canvas, veil::GLASS));

    col()
        .key(format!("tile-{shelf_idx}-{tile_idx}"))
        .role("button")
        .label(format!(
            "{}: {}",
            media_kind_badge(kind),
            match tile {
                Tile::Show(_) => title.clone(),
                Tile::Item(item) => media_item_title(item),
            }
        ))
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
                .mt(space::XS)
                .font(font(TypeRole::Caption, 200.0))
                .color(c(if focused {
                    P.text_primary
                } else {
                    P.text_secondary
                }))
                .truncate(),
        )
        .child(
            text(subtitle)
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
    let (status, tint) = if pt.is_ready {
        ("READY", P.sync_active)
    } else {
        ("BUFFERING", P.warning)
    };
    let device = if pt.is_present {
        pt.device_id.as_str()
    } else {
        "Offline"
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
                    text(if pt.is_host {
                        format!("Host  ·  {device}")
                    } else {
                        device.to_owned()
                    })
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

fn sync_color(status: &str) -> Rgba8 {
    match status {
        "In sync" => P.sync_active,
        "Offline" => P.offline,
        "Paused" => P.text_secondary,
        _ => P.warning,
    }
}

/// Watch Together room: a side drawer on Home/Library, or the centered Rooms screen.
fn room_panel(s: &DesktopState, width: f32) -> El {
    let snap = s.room.syncplay.snapshot();
    let in_room = !s.room.room_id.is_empty();
    let sync_status = if in_room || s.server_name.is_none() {
        s.room.sync_status()
    } else {
        "N  CREATE    J  JOIN"
    };
    let sync_tint = if in_room {
        sync_color(sync_status)
    } else {
        P.text_tertiary
    };

    let mut title = row().w_full().items_center().gap(space::SM).child(
        text(s.room.room_title.as_str())
            .grow(1.)
            .min_w(0.)
            .truncate()
            .font(font(TypeRole::Title, 300.0))
            .color(c(P.text_primary)),
    );
    if in_room && s.room.is_host() {
        title = title.child(action("invite-friends", "Invite friends", |s| {
            s.send(Command::Friends)
        }));
    }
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
                .child(status_pill(sync_status, sync_tint)),
        )
        .child(title);

    let header = if s.server_name.is_some() && !in_room && !s.is_offline() {
        header.child(
            row()
                .gap(space::SM)
                .flex_wrap()
                .child(action("invite-friends", "Invite friends", |s| {
                    s.send(Command::Friends)
                }))
                .child(action(
                    "refresh-rooms",
                    "Refresh",
                    DesktopState::refresh_rooms,
                )),
        )
    } else {
        header
    };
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
                    .color(c(P.text_secondary)),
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
                button.fill(c(P.surface3))
            } else {
                button
            });
        }
    }

    let footnote = text(if in_room {
        format!(
            "{}  ·  sync #{}  ·  {} ms drift",
            s.room.room_id, snap.command_id, s.room.last_drift_ms
        )
    } else {
        String::from("Not in a room")
    })
    .truncate()
    .font(font(TypeRole::Overline, 0.0))
    .color(c(P.text_tertiary));

    let mut panel = glass(
        col()
            .key("multiplex-room")
            .role("region")
            .label("Watch Together Room")
            .w(width)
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
    );
    if in_room {
        panel = panel.child(room_controls(s));
    }
    panel.child(footnote)
}

fn room_controls(s: &DesktopState) -> El {
    let mut controls = row()
        .key("room-controls")
        .role("group")
        .label("Room Controls")
        .w_full()
        .items_center()
        .flex_wrap()
        .gap(space::SM);
    if s.room.phase == crate::state::RoomPhase::Lobby {
        controls = if s.room.is_host() {
            controls.child(
                action("room-start", "Start", DesktopState::start_room)
                    .disabled(!s.room_can_start()),
            )
        } else {
            controls.child(
                text("Waiting for the host to start")
                    .font(font(TypeRole::Caption, 0.0))
                    .color(c(P.text_tertiary)),
            )
        };
    }
    controls.child(action("room-leave", "Leave Room", |s| {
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
        .hover_fill(a(P.text_primary, veil::RAISED))
        .on_press(move |state: &mut DesktopState| {
            state.focus = FocusTarget::Transport(ctrl);
            state.activate_focused();
        })
        .child(icon(glyph, size).color(c(P.text_primary)));

    if ctrl == TransportControl::PlayPause {
        button = button
            .size(DOCK_THUMB_H, DOCK_THUMB_H)
            .fill(a(P.text_primary, veil::SOFT));
    } else if ctrl == TransportControl::ToggleRoom {
        button = button
            .w(space::GUTTER + space::MD)
            .checked(s.show_room_panel)
            .fill(a(
                P.text_primary,
                if s.show_room_panel {
                    veil::RAISED
                } else {
                    veil::FAINT
                },
            ))
            .hover_fill(a(P.text_primary, veil::TRACK));
    }
    if s.focus == FocusTarget::Transport(ctrl) {
        button = button
            .scale(focus::SCALE)
            .outline(
                tokens::focus_outline_width() - space::LINE,
                space::XS / 2.0,
                c(focus::OUTLINE_COLOR),
            )
            .shadow(0.0, tokens::focus_glow_radius(), c(focus::GLOW_COLOR));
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
            .color(c(P.text_secondary))
    };
    let mut track = el()
        .w_full()
        .h(space::XS + space::LINE)
        .radius(PILL)
        .fill(a(P.text_primary, veil::FAINT));
    if tel.buffered_ms > 0 {
        track = track.child(
            el().key("transport-buffered")
                .absolute(0., 0.)
                .w_frac(fraction(position.saturating_add(tel.buffered_ms)))
                .h_full()
                .radius(PILL)
                .fill(a(P.text_secondary, veil::TRACK)),
        );
    }
    if position > 0 {
        track = track.child(
            el().key("transport-played")
                .absolute(0., 0.)
                .w_frac(fraction(position))
                .h_full()
                .radius(PILL)
                .fill(c(P.text_primary)),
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
                .range_step(15_000.0)
                .a11y_value(format_mmss(position))
                .disabled(duration == 0)
                .grow(1.0)
                .h(space::XL)
                .center()
                .on_step(|state: &mut DesktopState, delta, _| {
                    state.seek_relative_ms(i64::from(delta) * 15_000)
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
                .fill(a(P.text_primary, veil::RAISED))
                .child(
                    el().w_frac(f32::from(level) / 100.0)
                        .h_full()
                        .radius(PILL)
                        .fill(c(P.accent)),
                ),
        )
}

fn transport_overlay(s: &DesktopState) -> El {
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

    let detail = if s.is_offline() {
        "Offline".to_owned()
    } else if let Some(server) = &s.server_name {
        format!("On {server}")
    } else if s.is_live() {
        "Connecting".to_owned()
    } else {
        "4K HDR10  ·  Direct Play".to_owned()
    };
    let info = row()
        .grow(1.0)
        .flex_basis(0.0)
        .min_w(0.0)
        .items_center()
        .gap(space::MD)
        .child(thumb)
        .child(
            col()
                .shrink()
                .gap(space::XS)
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
        );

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
        .child(if s.is_offline() {
            el()
        } else {
            transport_button(s, TransportControl::ToggleRoom).ml(space::LG)
        });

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
            .shadow(space::LG, space::XL * 2.0, a(P.canvas, veil::SCRIM)),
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

fn action(
    key: impl Into<String>,
    label: impl Into<String>,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    el().key(key.into())
        .role("button")
        .label(label.clone())
        .focusable(true)
        .on_press(press)
        .px(space::LG)
        .py(space::SM)
        .radius(PILL)
        .fill(a(P.surface1, veil::SCRIM))
        .border(space::LINE, a(P.text_primary, veil::RAISED))
        .hover(c(P.surface3))
        .child(
            text(label)
                .font(font(TypeRole::Caption, 200.))
                .color(c(P.text_primary))
                .truncate(),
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
        .fill(c(P.canvas))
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
                |s| s.send(Command::Close),
            ))
            .child(
                text(title.to_owned())
                    .font(font(TypeRole::Body, 200.))
                    .color(c(P.text_primary))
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
            .child(if s.room.room_id.is_empty() {
                action("player-speed", format!("{}×", tel.playback_rate), |s| {
                    s.panel = Panel::Speed
                })
            } else {
                el()
            })
            .child(if s.video_settings_available() {
                action(
                    "player-settings",
                    if s.is_offline() {
                        "Audio   ·   Subtitles"
                    } else {
                        "Audio   ·   Subtitles   ·   Quality"
                    },
                    |s| s.panel = Panel::Settings,
                )
            } else {
                el()
            }),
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
                .color(c(P.text_secondary)),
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
            .color(c(P.text_primary)),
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
                        .color(c(P.text_primary))
                        .fill(c(P.canvas))
                        .radius(tokens::tile_radius())
                        .px(space::LG)
                        .py(space::SM),
                ),
        );
    }
    if s.has_active_prompt() || (s.show_room_panel && s.is_live()) {
        chrome = chrome.child(
            text(s.prompt())
                .key("live-status")
                .font(font(TypeRole::Caption, 100.))
                .color(c(P.text_primary))
                .fill(a(P.canvas, veil::SCRIM))
                .padding(space::SM)
                .radius(tokens::tile_radius()),
        );
    }
    if s.show_transport_overlay {
        chrome = chrome.child(transport_overlay(s));
    }
    root = root.child(chrome);
    s.overlays.draw(panel(s, root))
}

fn settings(s: &DesktopState, mut list: El) -> El {
    let heading = |title: &'static str| {
        text(title)
            .mt(space::MD)
            .font(font(TypeRole::Body, 300.))
            .color(c(P.text_primary))
    };
    let option = |key: String, title: String, selected: bool, setting: Setting| {
        action(
            key,
            if selected {
                format!("✓   {title}")
            } else {
                title
            },
            move |s| s.send(Command::Configure(setting)),
        )
        .w_full()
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
                    .color(c(P.text_secondary)),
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
                    .color(c(P.text_primary))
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
                .color(c(P.text_secondary)),
        );
    }
    if s.downloads.verifying.is_some() {
        list = list.child(
            row()
                .role("status")
                .label("Verifying video")
                .items_center()
                .gap(space::SM)
                .child(spinner(space::LG).color(c(P.text_secondary)))
                .child(
                    text("Verifying video")
                        .font(font(TypeRole::Caption, 100.))
                        .color(c(P.text_secondary)),
                ),
        );
    } else if !s.status.is_empty() {
        list = list.child(
            text(&s.status)
                .wrap()
                .font(font(TypeRole::Caption, 100.))
                .color(c(P.text_secondary)),
        );
    }
    for (i, saved) in s.downloads.rows.iter().enumerate() {
        let play = saved.key.clone();
        let delete = play.clone();
        let label = if saved.resume() > 0 {
            format!("Resume  {}", format_mmss(saved.resume()))
        } else {
            "Play".into()
        };
        list = list
            .child(
                text(saved.title.clone())
                    .mt(space::MD)
                    .font(font(TypeRole::Body, 200.))
                    .color(c(P.text_primary))
                    .wrap(),
            )
            .child(
                row()
                    .gap(space::SM)
                    .child(action(format!("play-download-{i}"), label, move |s| {
                        s.play_download(&play)
                    }))
                    .child(action(format!("delete-download-{i}"), "Delete", move |s| {
                        s.delete_download(&delete)
                    })),
            );
    }
    list
}

fn panel(s: &DesktopState, root: El) -> El {
    let mut list = col()
        .key("picker-list")
        .w_full()
        .min_h(0.)
        .grow(1.)
        .gap(space::SM)
        .scroll(rune::ScrollSpec::default());
    let title = match &s.panel {
        Panel::Closed => return root,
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
                        .color(c(P.text_secondary)),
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
            list = list
                .child(action("new-playlist", "New Playlist", DesktopState::new_playlist).w_full());
            for playlist in playlists {
                let key = key.clone();
                let id = playlist.rating_key.clone();
                list = list.child(
                    action(format!("add-to-{id}"), playlist.title.clone(), move |s| {
                        s.panel = Panel::Closed;
                        s.library_command(LibraryCommand::AddToPlaylist(id.clone(), key.clone()));
                    })
                    .w_full(),
                );
            }
            "Add to Playlist"
        }
        Panel::Playlist(playlist) => {
            let open = playlist.clone();
            let delete = playlist.clone();
            list = list
                .child(
                    action("playlist-items", "View items", move |s| {
                        s.library_command(LibraryCommand::Playlist(open.clone()));
                    })
                    .w_full(),
                )
                .child(
                    action("delete-playlist", "Delete Playlist", move |s| {
                        s.panel = Panel::ConfirmDelete(delete.clone());
                    })
                    .w_full(),
                );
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
                    let label = if selected {
                        format!("✓   {rate}×")
                    } else {
                        format!("{rate}×")
                    };
                    list = list.child(
                        action(format!("speed-{rate}"), label, move |s| {
                            s.send(Command::Configure(Setting::Speed(speed)))
                        })
                        .w_full(),
                    );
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
                list = list.child(
                    action(format!("profile-{i}"), label, move |s| {
                        s.profile(id.clone(), pin)
                    })
                    .w_full(),
                );
            }
            "Plex Home"
        }
        Panel::Friends { users, selected } => {
            if users.is_empty() {
                list = list.child(
                    text("Add Plex friends at plex.tv to invite them to Watch Together.")
                        .wrap()
                        .font(font(TypeRole::Caption, 100.))
                        .color(c(P.text_secondary)),
                );
            } else {
                list = list.child(
                    action(
                        "send-invites",
                        format!("Send invites ({})", selected.len()),
                        DesktopState::invite_selected,
                    )
                    .disabled(selected.is_empty())
                    .w_full(),
                );
            }
            for user in users {
                let id = user.id;
                let checked = selected.contains(&id);
                let label = if checked {
                    format!("✓   {}", user.name())
                } else {
                    user.name().to_owned()
                };
                list = list.child(
                    action(format!("friend-{id}"), label, move |s| s.toggle_friend(id))
                        .checked(checked)
                        .w_full(),
                );
            }
            "Invite friends"
        }
        Panel::Servers => {
            list = list
                .child(
                    action("home-profiles", "Switch Plex Home profile", |s| {
                        s.panel = Panel::Closed;
                        s.send(Command::Profiles);
                    })
                    .w_full(),
                )
                .child(
                    action("downloads", "Downloads", |s| {
                        s.panel = Panel::Downloads;
                    })
                    .w_full(),
                );
            for (i, server) in s.servers.iter().enumerate() {
                list = list.child(
                    action(format!("server-{i}"), server.name.clone(), move |s| {
                        s.panel = Panel::Closed;
                        s.send(Command::Switch(i));
                    })
                    .w_full(),
                );
            }
            list = list
                .child(action("sign-out", "Sign Out", |s| s.send(Command::SignOut)).mt(space::LG));
            "Account and servers"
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
                        .color(c(P.text_secondary)),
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
                    let thumbnail = el()
                        .size(
                            h * primitive::HERO_BACKDROP.w as f32
                                / primitive::HERO_BACKDROP.h as f32,
                            h,
                        )
                        .fill(c(P.surface3))
                        .clip_rounded(tokens::tile_radius());
                    let thumbnail = if let Some(image) = thumbnails.episode(item.key()) {
                        thumbnail.pixels_fit(&image, SurfaceFit::Fill)
                    } else {
                        thumbnail
                    };
                    let meta = col()
                        .grow(1.)
                        .min_w(0.)
                        .gap(space::XS)
                        .child(
                            text(title.clone())
                                .font(font(TypeRole::Caption, 200.))
                                .color(c(P.text_primary))
                                .truncate(),
                        )
                        .child(
                            text(format!(
                                "{}  {}",
                                format_minutes(ep.duration_ms),
                                if watched { "✓ Watched" } else { "" }
                            ))
                            .font(font(TypeRole::Overline, 100.))
                            .color(c(P.text_secondary)),
                        )
                        .child(
                            el().h(space::XS)
                                .w_full()
                                .radius(PILL)
                                .fill(a(P.text_primary, veil::TRACK))
                                .child(
                                    el().h_full()
                                        .w_frac(f32::from(media_item_progress_pct(item)) / 100.)
                                        .fill(c(P.accent))
                                        .radius(PILL),
                                ),
                        );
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
                            .fill(c(if i == *cursor { P.surface3 } else { P.surface1 }))
                            .hover(c(P.surface3))
                            .on_press(move |s: &mut DesktopState| s.choose_entry(i))
                            .child(thumbnail)
                            .child(meta),
                    );
                    continue;
                }
                let mut label = entry.title();
                if matches!(entry, crate::catalog::Entry::Folder { .. }) {
                    label.push_str("   ›");
                }
                let button =
                    action(format!("result-{i}"), label, move |s| s.choose_entry(i)).w_full();
                list = list.child(if i == *cursor {
                    button.fill(c(P.surface3))
                } else {
                    button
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
        .pin(None, Some(space::XL), Some(space::XL), Some(space::XL))
        .w(ROOM_DRAWER_W + space::XL)
        .padding(space::LG)
        .gap(space::LG)
        .radius(tokens::sheet_radius())
        .fill(c(P.surface1))
        .border(space::LINE, a(P.text_primary, veil::RAISED))
        .child(
            row()
                .items_center()
                .w_full()
                .gap(space::MD)
                .child(
                    text(title.to_owned())
                        .font(font(TypeRole::Title, 300.))
                        .color(c(P.text_primary))
                        .grow(1.)
                        .truncate(),
                )
                .child(action("close-picker", "Close", |s| s.panel = Panel::Closed)),
        )
        .child(list);
    root.child(
        el().absolute(0., 0.)
            .w_full()
            .h_full()
            .fill(a(P.canvas, veil::GLASS))
            .on_press(|s: &mut DesktopState| s.panel = Panel::Closed),
    )
    .child(sheet)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hero_synopsis_clamps_on_a_word_boundary() {
        let summary = "After a young male is transported to the future, he teams up and works \
            with a team of friends who work at a delivery company. Together, they travel on \
            countless adventures where they learn more about each other and get into situations.";
        let style = font(TypeRole::Caption, 0.0);
        let clamped = clamp_words(summary, style, HERO_SYNOPSIS_W / 2.0, HERO_SYNOPSIS_LINES);
        let head = clamped.strip_suffix('…').unwrap_or_default();
        assert!(
            !head.is_empty(),
            "expected an ellipsis cut, got `{clamped}`"
        );
        let words: Vec<&str> = head.split(' ').collect();
        let source: Vec<&str> = summary.split_whitespace().collect();
        // Every word but the last is whole and in order; the last loses only trailing punctuation.
        let (last, whole) = words.split_last().unwrap_or((&"", &[]));
        assert_eq!(whole, &source[..whole.len()]);
        assert_eq!(
            *last,
            source[whole.len()].trim_end_matches(|c: char| c.is_ascii_punctuation())
        );
        let lines = rune::text::measure(&clamped, &[], style, Some(HERO_SYNOPSIS_W / 2.0)).1
            / rune::text::measure("Ag", &[], style, None).1;
        assert!(lines <= HERO_SYNOPSIS_LINES as f32 + 0.01, "{lines} lines");
    }

    #[test]
    fn short_synopsis_is_untouched() {
        let style = font(TypeRole::Caption, 0.0);
        assert_eq!(
            clamp_words("The crew  reaches\norbit.", style, HERO_SYNOPSIS_W, 2),
            "The crew reaches orbit."
        );
    }

    #[test]
    fn episode_codes_and_durations_are_compact() {
        assert_eq!(episode_code(1, 1), "S1 · E1");
        assert_eq!(episode_code(10, 10), "S10 · E10");
        assert_eq!(format_minutes(240_000), "4m");
        assert_eq!(format_minutes(3_900_000), "1h 5m");
    }
}
