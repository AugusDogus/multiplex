//! Multiplex Rune UI: the window shell around each page. Web v1 is the design reference.
//!
//! Zero raw visual tokens: every color, corner radius, spacing step, translucency, focus metric,
//! and motion spring is sourced from `mpx-tokens` via `crate::tokens`, or from the viewer's theme
//! mapped onto the same names.

use std::f32::consts::{FRAC_PI_2, PI};

use mpx_protocol::MediaKind;
use mpx_tokens::{Palette, Rgba8, TypeRole, focus};
use rune::{
    Color, Cx, El, Icon, LoopSpec, Pixels, SurfaceFit, TextStyle, Tx, col, el, icon, row, text,
};

mod browse;
pub(crate) use browse::HOME_ROW_H;
mod controls;
mod detail;
mod dialogs;
mod downloads;
mod guide;
mod icons;
mod library;
mod lobby;
mod menus;
mod notice;
mod person;
mod photo;
mod player;
mod search;
mod settings;
mod sidebar;
mod sign_in;

use self::{controls::icon_button, icons::*};
use crate::{
    live::Flow,
    metadata::Kind,
    state::{DesktopState, LibraryTab, Page, Panel, Screen},
    themes::Skin,
    tokens::{self, palette as p, space, veil},
};

/// Palette for anything drawn over artwork or video, which stays dark in light mode.
const ART: Palette = tokens::desktop_palette(false);
const VIEW_H: f32 = crate::DEFAULT_WINDOW_SIZE.1;
const HEADER_H: f32 = space::XL * 2.0 + space::LG;
const PILL: f32 = VIEW_H;
/// Press feedback: buttons sink by as much as they lift on hover.
const PRESS_SCALE: f32 = 2.0 - focus::HOVER_SCALE;
/// One spinner turn, in whole sheet transitions.
const SPIN_SECS: f64 = mpx_tokens::motion::SHEET_MS as f64 * 2.0 / 1000.0;
/// Page widths from which a library's views fit beside its name, and the search field beside both.
const TABS_BESIDE_W: f32 = space::XL * 34.0;
const TABS_AND_FIELD_W: f32 = space::XL * 48.0;
/// Narrowest page column. A smaller window scrolls its edge out of view instead of overlapping.
const MIN_PAGE_W: f32 = space::XL * 10.0;
/// Lines of a message in the middle of a page.
const MESSAGE_W: f32 = space::XL * 18.0;

const fn kind_icon(kind: MediaKind) -> &'static Icon {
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

/// Indeterminate activity ring. The owning control names what is in progress.
fn spinner(size: f32) -> El {
    icon(&ICON_SPINNER, size).looping(LoopSpec::rotation(SPIN_SECS).essential(true))
}

/// Shadow or scrim color. Light surfaces need far less of it to separate.
fn shade(opacity: f32) -> Color {
    let light = p().canvas != ART.canvas;
    a(ART.canvas, if light { opacity / 3.0 } else { opacity })
}

/// A placeholder shaped like the content that loads. [`skeleton`] brings it to life.
fn blank(shape: El) -> El {
    shape.fill(c(p().surface3))
}

/// A tile, or anything else with the corners of one, that is not here yet.
fn blank_tile(w: f32, h: f32) -> El {
    blank(el().size(w, h).radius(tokens::tile_radius()))
}

/// A line of text that is not here yet, as high as it will be.
fn blank_line(style: TextStyle, w: f32) -> El {
    let bar = blank(el().size(w, (style.size * 0.75).round()).radius(space::XS));
    row().h(blank_line_h(style)).items_center().child(bar)
}

/// How high one line of text is.
fn blank_line_h(style: TextStyle) -> f32 {
    rune::text::measure("Ag", &[], style, None).1
}

/// Pulses placeholders while the content they are shaped like loads.
fn skeleton(shapes: El) -> El {
    shapes.looping(LoopSpec::opacity(SPIN_SECS * 3.0, 0.0, veil::TRACK, 1.0))
}

/// Placeholders for something of the server's, which say what they stand for.
fn server_skeleton(s: &DesktopState, what: &str, shapes: El) -> El {
    pulsing(s, shapes.role("status").label(awaited(s, what)))
}

/// Placeholders for something of the server's. While it is known to be away nothing is on its way, so
/// they stand still.
fn pulsing(s: &DesktopState, shapes: El) -> El {
    if s.notice().is_some() {
        shapes
    } else {
        skeleton(shapes)
    }
}

/// How many rows, one every `pitch`, run past the bottom of the window wherever on a page they start.
fn rows_past_window(pitch: f32) -> usize {
    let height = rune::memo::window_height().unwrap_or(VIEW_H);
    ((height / pitch).ceil() as usize).max(4)
}

/// What a placeholder says of itself: that `what` is being read, or what it waits for.
fn awaited(s: &DesktopState, what: &str) -> String {
    s.notice().or_else(|| s.reaching()).map_or_else(
        || format!("Loading {what}"),
        |gone| format!("Waiting for {} to show {what}", gone.server_name()),
    )
}

/// Artwork behind a page's header, fading into the page to the left and below. `strength` is how
/// much of the page's color stays over the middle and right.
fn backdrop(pixels: &Pixels, strength: (f32, f32)) -> Vec<El> {
    let canvas = p().canvas;
    let fill = || el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0));
    let (middle, end) = strength;
    vec![
        // The image stops short of the corners it has faded out in, so their smoothed edges
        // cannot let it through.
        el().key("backdrop-art")
            .pin(Some(space::LG), Some(0.0), Some(0.0), Some(space::LG))
            .pixels_fit(pixels, SurfaceFit::Fill),
        fill().key("backdrop-side").linear_gradient(
            FRAC_PI_2,
            [
                (0.0, c(canvas)),
                (0.02, c(canvas)),
                (0.5, a(canvas, middle)),
                (1.0, a(canvas, end)),
            ],
        ),
        fill().key("backdrop-base").linear_gradient(
            PI,
            [
                (0.0, a(canvas, 0.0)),
                (0.5, a(canvas, 0.3)),
                (0.95, c(canvas)),
                (1.0, c(canvas)),
            ],
        ),
    ]
}

/// Keyboard focus ring drawn inside a card frame. It never changes the card's layout box, so
/// every card in a row keeps the same size, gap, and caption baseline.
fn focus_ring(radius: f32) -> El {
    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .radius(radius)
        .border(tokens::focus_outline_width(), c(p().text_primary))
}

/// Root Multiplex desktop view driven by [`DesktopState`].
pub fn view(s: &DesktopState, cx: &mut Cx<DesktopState>) -> El {
    let skin = s.skin(cx.system_dark());
    tokens::with_palette(skin.page, || shell(s, skin, cx))
}

fn shell(s: &DesktopState, skin: Skin, cx: &mut Cx<DesktopState>) -> El {
    // The state looks at this as it polls: a viewer who is back need not sit out a wait.
    let focused = cx.window_focused();
    if s.window_focused.replace(focused) != focused {
        s.wake_soon();
    }
    if let Some((title, tel)) = &s.player
        && s.player_open()
        && !matches!(
            tel.interop,
            crate::playback::ZeroCopyInteropHandle::ExternalWindow
        )
    {
        // Video plays in the dark whatever the app's theme, as on Web.
        return tokens::with_palette(ART, || {
            let root = player::screen(s, title, tel, cx.is_full_screen());
            overlaid(s, root)
        });
    }
    if let Some(view) = &s.photo {
        return tokens::with_palette(ART, || overlaid(s, photo::screen(s, view)));
    }
    if let Some(sign_in) = &s.sign_in
        && !s.is_arriving()
    {
        return overlaid(s, sign_in::screen(s, sign_in)).children(offline_banner(s));
    }
    s.window_height.set(cx.window_size().1);
    let sidebar_w = if s.sidebar_collapsed {
        space::SM
    } else {
        sidebar::WIDTH
    };
    let inset_w = cx.window_size().0 - sidebar_w - space::SM - space::LINE * 2.0;
    let width = inset_w.max(MIN_PAGE_W);

    let mut inset = col()
        .key("multiplex-content")
        .grow(1.0)
        .min_w(0.0)
        .h_full()
        .radius(space::MD)
        .fill(c(p().canvas))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .clip_rounded(space::MD)
        .child(header_bar(s, width))
        .child(
            el().w_full()
                .h(space::LINE)
                .fill(a(p().text_primary, veil::SOFT)),
        )
        // Over the page, which stays where it is.
        .child(
            el().w_full()
                .grow(1.0)
                .min_h(0.0)
                .child(page(s, width).h_full())
                .children(
                    (!notice::fills_page(s))
                        .then(|| notice::card(s, width))
                        .flatten(),
                ),
        );
    if player::has_dock(s) {
        inset = inset.child(
            row()
                .px(space::LG)
                .pb(space::MD)
                .pt(space::SM)
                .child(player::dock(s)),
        );
    }

    let mut root = row()
        .key("multiplex-root")
        .role("main")
        .label("Multiplex Desktop")
        .w_full()
        .h_full()
        .fill(c(skin.sidebar.surface1));
    if !s.sidebar_collapsed {
        root = root.child(tokens::with_palette(skin.sidebar, || sidebar::sidebar(s)));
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
    overlaid(s, root).children(offline_banner(s))
}

/// The page below the header: whatever is open on top, otherwise the screen itself.
fn page(s: &DesktopState, width: f32) -> El {
    let body = col().key("multiplex-body").w_full().grow(1.0).min_h(0.0);
    // Every page starts this far in, and rows of tiles run past it to the edge.
    let column = width - browse::INSET * 2.0;
    if notice::fills_page(s) {
        return body.children(notice::page(s));
    }
    body.child(match (s.page(), s.screen) {
        (Some(Page::Item(_)), _) => detail::page(s, width),
        (
            Some(Page::Titles {
                title,
                collection,
                list,
            }),
            _,
        ) => browse::titles(s, title, collection.as_deref(), list, width),
        (Some(Page::Watchlist), _) => browse::watchlist(s, width),
        (Some(Page::Person { .. }), _) => person::page(s, width),
        (Some(Page::Playlist { .. }), _) => library::playlist_page(s, column),
        (None, Screen::Home) => browse::home(s, width),
        (None, Screen::Library(LibraryTab::Downloads)) => downloads::page(s, width),
        (None, Screen::Library(LibraryTab::Catalog)) if s.is_guide() => guide::page(s, column),
        (None, Screen::Library(LibraryTab::Catalog)) => library::page(s, width),
        (None, Screen::Rooms) => lobby::page(s, column),
        (None, Screen::Settings) => settings::page(s, column),
    })
}

/// Menus, dialogs, the toast and the shortcut sheet, over whatever is on screen.
fn overlaid(s: &DesktopState, root: El) -> El {
    let root = match &s.panel {
        Panel::Closed => root,
        Panel::Menu(menu) => root.children(menus::open_menu(s, menu)),
        Panel::Search(palette) => root
            .child(controls::dialog_backdrop())
            .child(search::palette(s, palette)),
        _ => root
            .child(controls::dialog_backdrop())
            .children(dialogs::dialog_of(s)),
    };
    s.overlays.draw(root.children(toast(s)))
}

/// What just happened, or went wrong, until it is dismissed or something else happens.
fn toast(s: &DesktopState) -> Option<El> {
    // The player's own card says more once the picture stands still.
    let stands = s.player_open() && s.is_unsaved_notice() && s.cinema.flow != Flow::Playing;
    // So does the notice over the page.
    let said = !s.player_open() && s.is_unsaved_notice() && s.notice().is_some();
    let in_frame = s.sign_in.is_none() || s.is_arriving();
    let shown = s.is_live() && !s.status.is_empty() && in_frame && !stands && !said;
    shown.then(|| {
        let message = controls::floating(
            row()
                .key("live-status")
                .role("status")
                .label(s.status.clone())
                .max_w(space::XL * 24.0)
                .items_center()
                .gap(space::MD)
                .pl(space::LG)
                .pr(space::SM)
                .py(space::SM),
            tokens::tile_radius(),
        )
        .child(
            text(s.status.clone())
                .shrink()
                .min_w(0.0)
                .wrap()
                .font(font(TypeRole::Caption, 0.0))
                .color(c(p().text_primary)),
        )
        .child(icon_button("dismiss-status", "Dismiss", &ICON_CLOSE, |s| {
            s.status.clear()
        }));
        // Clear of the player's bar, and in the player of the card that says why it stands still.
        let lift = match (s.player_open(), player::has_dock(s)) {
            (true, _) => 8.0,
            (false, true) => 6.0,
            // So is the notice at the bottom of the page.
            (false, false) if s.notice().is_some() && !notice::fills_page(s) => 5.5,
            (false, false) => 2.0,
        };
        row()
            .pin(Some(0.0), None, Some(0.0), Some(space::XL * lift))
            .justify_center()
            .child(message)
    })
}

/// Left out where the card says why the server does not answer.
fn offline_banner(s: &DesktopState) -> Option<El> {
    let on_card = s.notice().is_some()
        || (s.reaching().is_some() && !s.is_arriving() && !matches!(s.panel, Panel::Downloads));
    (s.is_network_down() && !on_card).then(|| {
        let label = "Offline, waiting to reconnect";
        row()
            .pin(Some(0.0), Some(space::MD), Some(0.0), None)
            .justify_center()
            .child(
                controls::floating(
                    row()
                        .key("offline-banner")
                        .role("status")
                        .label(label)
                        .items_center()
                        .gap(space::SM)
                        .px(space::MD)
                        .py(space::SM),
                    PILL,
                )
                .child(icon(&ICON_WIFI_OFF, space::LG).color(c(p().warning)))
                .child(
                    text(label)
                        .font(font(TypeRole::Caption, 0.0))
                        .color(c(p().text_primary)),
                ),
            )
    })
}

/// Lands a press in one frame. Navigation is constant, and the default crossfade would ghost one
/// page over the other.
fn instant(e: El) -> El {
    e.chain_on_press(|_: &mut DesktopState, tx: &mut Tx| tx.instant())
}

type Press = Box<dyn Fn(&mut DesktopState)>;

/// One step of the trail in the header.
struct Crumb {
    label: String,
    press: Option<Press>,
}

impl Crumb {
    fn here(label: impl Into<String>) -> Self {
        Self {
            label: label.into(),
            press: None,
        }
    }

    fn to(label: impl Into<String>, press: impl Fn(&mut DesktopState) + 'static) -> Self {
        Self {
            label: label.into(),
            press: Some(Box::new(press)),
        }
    }
}

/// The library an item is in, the series it belongs to, then its own name. Home has no trail.
fn trail(s: &DesktopState) -> Vec<Crumb> {
    let library = |index: usize| {
        let title = s.shelves.get(index)?.title.clone();
        Some(Crumb::to(title, move |s| s.open_library(Some(index))))
    };
    match (s.page(), s.screen) {
        (Some(Page::Item(_)), _) => {
            let Some(view) = s.open_item() else {
                return vec![];
            };
            let item = &view.page.item;
            let mut crumbs: Vec<_> = s.item_library(item).and_then(library).into_iter().collect();
            if let Some(key) = detail::series_key(item)
                && let Some(title) = detail::series_title(s, item)
            {
                let (key, name) = (key.to_owned(), title.clone());
                crumbs.push(Crumb::to(title, move |s| {
                    s.open_parent(&key, Kind::Show, &name)
                }));
            }
            crumbs.push(Crumb::here(item.title.clone()));
            crumbs
        }
        (Some(Page::Titles { title, .. }), screen) => {
            let from = (screen == Screen::Library(LibraryTab::Catalog))
                .then(|| library(s.selection.0))
                .flatten();
            from.into_iter()
                .chain([Crumb::here(title.clone())])
                .collect()
        }
        (Some(Page::Playlist { playlist, .. }), _) => library(s.selection.0)
            .into_iter()
            .chain([Crumb::here(playlist.title.clone())])
            .collect(),
        (Some(Page::Watchlist), _) => vec![Crumb::here("Watchlist")],
        (Some(Page::Person { name, .. }), _) => vec![Crumb::here(name.clone())],
        (None, Screen::Home) => vec![],
        (None, Screen::Library(LibraryTab::Downloads)) => vec![Crumb::here("Downloads")],
        (None, Screen::Library(LibraryTab::Catalog)) => {
            let title = s
                .shelves
                .get(s.selection.0)
                .map(|shelf| shelf.title.clone());
            let title = title.unwrap_or_else(|| "Library".into());
            vec![Crumb::here(title)]
        }
        (None, Screen::Rooms) => vec![Crumb::here("Watch Together")],
        (None, Screen::Settings) => vec![
            Crumb::here("Settings"),
            Crumb::here(s.settings_page.label()),
        ],
    }
}

/// What the page on screen is called: where its trail ends.
pub(crate) fn page_name(s: &DesktopState) -> String {
    trail(s)
        .pop()
        .map_or_else(|| "Home".into(), |here| here.label)
}

fn breadcrumbs(s: &DesktopState) -> Vec<El> {
    let trail = trail(s);
    let last = trail.len().saturating_sub(1);
    let mut crumbs = vec![];
    for (i, Crumb { label, press }) in trail.into_iter().enumerate() {
        if i == 0 {
            crumbs.push(
                el().w(space::LINE)
                    .h(space::LG)
                    .mx(space::SM)
                    .fill(a(p().text_primary, veil::SOFT)),
            );
        } else {
            crumbs.push(icon(&ICON_CHEVRON_RIGHT, space::LG).color(c(p().text_tertiary)));
        }
        // The library that is open heads its page, which has no title of its own.
        let style = if s.open_library_index().is_some() {
            font(TypeRole::Body, 200.0)
        } else {
            font(TypeRole::Caption, 0.0)
        };
        let crumb = text(label.clone())
            .key(format!("crumb-{i}"))
            .font(style)
            .color(c(if i == last {
                p().text_primary
            } else {
                p().text_secondary
            }))
            .truncate();
        // The page's own name gives way first, so the way back stays readable.
        let crumb = if i == last {
            crumb.shrink().min_w(0.0)
        } else {
            crumb.max_w(space::XL * 9.0).shrink_by(0.0)
        };
        crumbs.push(match press {
            Some(press) => crumb
                .role("link")
                .label(label)
                .focusable(true)
                .on_press(press),
            None => crumb,
        });
    }
    crumbs
}

/// v1 top bar inside the inset canvas: sidebar toggle and breadcrumbs on the left, the library's
/// views in the middle, and the Search field on the right.
///
/// A library's name always stays readable: beside its views the search is only an icon, and in a
/// narrow window the views have a line of their own.
fn header_bar(s: &DesktopState, width: f32) -> El {
    let toggle = instant(icon_button(
        "sidebar-toggle",
        "Toggle Sidebar",
        &ICON_PANEL_LEFT,
        DesktopState::toggle_sidebar,
    ));
    let leading = row()
        .grow(1.0)
        .flex_basis(0.0)
        .min_w(0.0)
        .items_center()
        .gap(space::SM)
        .child(toggle)
        .children(breadcrumbs(s));
    let tabs = s.open_library_index().is_some() && !s.is_guide();
    let beside = tabs && width >= TABS_BESIDE_W;
    let search = s.can_search().then(|| {
        if beside && width < TABS_AND_FIELD_W {
            icon_button("search", "Search", &ICON_SEARCH, DesktopState::begin_search)
        } else {
            search_button(space::XL * 12.5)
        }
    });
    let bar = row()
        .w_full()
        .h(HEADER_H)
        // The toggle's glyph, not its box, starts where the page does.
        .pl(browse::INSET - space::SM)
        .pr(browse::INSET)
        .items_center()
        .gap(space::SM)
        .child(leading)
        .children(beside.then(|| library::tabs(s)))
        .child(if beside {
            // As wide as what is on the other side, so the views are in the middle.
            row()
                .grow(1.0)
                .flex_basis(0.0)
                .justify_end()
                .children(search)
        } else {
            row().children(search)
        });
    let header = col()
        .key("multiplex-header")
        .role("banner")
        .label("Multiplex Navigation Header")
        .w_full()
        .child(bar);
    if tabs && !beside {
        header.child(
            row()
                .key("library-tabs-line")
                .w_full()
                .px(browse::INSET)
                .pb(space::MD)
                .scroll_x()
                .child(library::tabs(s)),
        )
    } else {
        header
    }
}

fn search_button(width: f32) -> El {
    let shortcut = if cfg!(target_os = "macos") {
        "⌘ K"
    } else {
        "Ctrl K"
    };
    row()
        .key("search")
        .role("button")
        .label("Search")
        .focusable(true)
        .on_press(DesktopState::begin_search)
        .w(width)
        .shrink()
        .h(controls::CONTROL_H)
        .items_center()
        .gap(space::MD)
        .pl(space::SM)
        .pr(space::XS)
        .radius(tokens::tile_radius())
        .fill(a(p().text_primary, veil::FAINT / 2.0))
        .border(space::LINE, a(p().text_primary, veil::RAISED))
        .hover(a(p().text_primary, veil::FAINT))
        .child(icon(&ICON_SEARCH, space::LG).color(c(p().text_secondary)))
        .child(
            text("Search")
                .grow(1.0)
                .font(font(TypeRole::Caption, 0.0))
                .color(c(p().text_secondary)),
        )
        .child(key_cap(shortcut))
}

/// A key as it is printed on a keyboard.
fn key_cap(label: &str) -> El {
    el().px(space::XS + space::LINE * 2.0)
        .py(space::LINE * 2.0)
        .radius(space::XS)
        .fill(c(p().surface3))
        .child(
            text(label.to_owned())
                .font(font(TypeRole::Overline, 0.0))
                .color(c(p().text_secondary)),
        )
}

/// Sets letters closer, as large titles are on Web.
fn tight(style: TextStyle) -> TextStyle {
    style.tracking(style.size * -0.025)
}

/// Large section title.
fn heading(title: impl Into<String>) -> El {
    text(title.into())
        .role("heading")
        .font(tight(font(TypeRole::Title, 200.0)))
        .color(c(p().text_primary))
        .truncate()
}

/// Title of a dialog or card, between a page's own title and its text.
fn subheading(title: impl Into<String>) -> El {
    let style = font(TypeRole::Title, 200.0);
    text(title.into())
        .role("heading")
        .font(TextStyle::new((style.size * 0.84).round(), style.weight))
        .color(c(p().text_primary))
        .truncate()
}

fn note(message: impl Into<String>) -> El {
    text(message.into())
        .wrap()
        .font(font(TypeRole::Caption, 0.0))
        .color(c(p().text_secondary))
}

/// [`failure`] of a page that has nothing else to show, in the middle of it.
fn whole_page_failure(
    message: &str,
    key: &'static str,
    retry: impl Fn(&mut DesktopState) + 'static,
) -> El {
    col().w_full().h_full().center().px(browse::INSET).child(
        col()
            .role("alert")
            .label(message.to_owned())
            .max_w(MESSAGE_W)
            .items_center()
            .gap(space::LG)
            .child(note(message).wrap().align(rune::Align::Center))
            .child(controls::button(
                key,
                "Try Again",
                Some(&ICON_REFRESH),
                controls::Tone::Primary,
                retry,
            )),
    )
}

/// Why something could not be shown, with a button to try again. While the notice over the page says
/// that the server is gone, a placeholder stands here instead.
fn failure(message: &str, key: &'static str, retry: impl Fn(&mut DesktopState) + 'static) -> El {
    row()
        .role("alert")
        .label(message.to_owned())
        .w_full()
        .items_center()
        .gap(space::MD)
        .child(icon(&ICON_ALERT, space::LG).color(c(p().warning)))
        .child(note(message).shrink().min_w(0.0))
        .child(controls::button(
            key,
            "Try Again",
            None,
            controls::Tone::Secondary,
            retry,
        ))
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

fn sync_color(status: &str) -> Rgba8 {
    match status {
        "In sync" => p().sync_active,
        "Offline" => p().offline,
        "Paused" => p().text_secondary,
        _ => p().warning,
    }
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
        let width = space::XL * 15.0;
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
