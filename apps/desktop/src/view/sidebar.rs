//! v1 inset left sidebar: brand, Home, Watchlist, pinned libraries, Live TV, More, Downloads, and the
//! account.
use std::sync::Arc;

use mpx_tokens::TypeRole;
use rune::{El, Icon, col, el, icon, row, text};

use super::{
    PRESS_SCALE, a, blank, blank_line, blank_tile, browse, c,
    controls::{Art, art_box},
    font,
    icons::*,
    initials, instant, kind_icon, pulsing, rows_past_window, server_skeleton, spinner,
};
use crate::{
    net::PinnedSource,
    servers::{Libraries, Server, ServerLibrary, SidebarPin},
    state::{
        DesktopState, LibraryTab, Menu, Panel, Screen, SettingsPage, SidebarPage, media_kind_badge,
    },
    tokens::{self, palette as p, space},
};

pub(super) const WIDTH: f32 = space::XL * 10.0 + space::LG;
const ROW_H: f32 = space::XL + space::SM;
/// Pinned libraries that are made room for before the account's own are known.
const BLANK_PINS: usize = 4;
const MORE_BUTTON: f32 = space::LG + space::XS;
pub(super) const AVATAR: f32 = space::XL + space::SM;

pub(super) fn sidebar(s: &DesktopState) -> El {
    let settings = s.screen == Screen::Settings && s.page().is_none();
    col()
        .key("multiplex-sidebar")
        .w(WIDTH)
        .h_full()
        .px(space::LG)
        .py(space::LG)
        .gap(space::LG)
        .child(brand(s))
        .child(if settings { settings_nav(s) } else { nav(s) })
        .child(account(s))
}

fn brand(s: &DesktopState) -> El {
    row()
        .key("multiplex-brand")
        .role("button")
        .label("Multiplex Home")
        .focusable(true)
        .on_press(DesktopState::open_home)
        .w_full()
        .h(space::XL * 2.0)
        .items_center()
        .gap(space::MD)
        .pl(space::MD)
        .radius(tokens::tile_radius())
        .child(
            icon(&MULTIPLEX_LOGO, space::XL)
                .key("multiplex-brand-mark")
                .role("img")
                .label("Multiplex logo")
                .color(c(p().text_primary)),
        )
        .child(two_lines(s, Some("Multiplex"), server_name(s)))
}

/// The open server, or the one that is looked for. `None` until that is known.
fn server_name(s: &DesktopState) -> Option<&str> {
    match s.reaching() {
        Some(reaching) => reaching.server.as_deref(),
        None => Some(s.server_name.as_deref().unwrap_or("Not connected")),
    }
}

/// A name over what it is about. What is not known yet has a placeholder.
fn two_lines(s: &DesktopState, title: Option<&str>, detail: Option<&str>) -> El {
    let line = |words: Option<&str>, style, w| match words {
        Some(words) => text(words.to_owned())
            .font(style)
            .color(c(p().text_primary))
            .truncate(),
        None => pulsing(s, blank_line(style, w)),
    };
    col()
        .grow(1.0)
        .min_w(0.0)
        .child(line(title, font(TypeRole::Caption, 100.0), space::XL * 3.0))
        .child(line(detail, font(TypeRole::Overline, 0.0), space::XL * 4.0))
}

/// Libraries that are not listed yet.
fn blank_items(s: &DesktopState, count: usize) -> El {
    /// Names of libraries are not all as long.
    const NAMES: [f32; 3] = [space::XL * 3.0, space::XL * 4.0, space::XL * 2.0];
    let rows = (0..count).map(|i| {
        row()
            .h(ROW_H)
            .items_center()
            .gap(space::SM)
            .px(space::SM)
            .child(blank(el().size(space::LG, space::LG).radius(space::XS)))
            .child(blank_line(
                font(TypeRole::Caption, 0.0),
                NAMES[i % NAMES.len()],
            ))
    });
    let list = col().key("libraries-loading").w_full().gap(space::XS);
    server_skeleton(s, "your libraries", list.children(rows))
}

fn item(
    key: impl Into<String>,
    label: &str,
    glyph: &'static Icon,
    active: bool,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    item_with(key, label, icon(glyph, space::LG), active, press)
}

fn item_with(
    key: impl Into<String>,
    label: &str,
    glyph: El,
    active: bool,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    row()
        .key(key.into())
        .role("tab")
        .label(label.to_owned())
        .a11y_selected(active)
        .focusable(true)
        .on_press(press)
        .w_full()
        .h(ROW_H)
        .items_center()
        .gap(space::SM)
        .px(space::SM)
        .radius(tokens::tile_radius())
        .fill(a(p().surface3, if active { 1.0 } else { 0.0 }))
        .hover_fill(c(if active { p().surface3 } else { p().surface2 }))
        .child(glyph.color(c(if active {
            p().text_primary
        } else {
            p().text_tertiary
        })))
        .child(
            text(label.to_owned())
                .grow(1.0)
                .min_w(0.0)
                .font(font(TypeRole::Caption, if active { 100.0 } else { 0.0 }))
                .color(c(p().text_primary))
                .truncate(),
        )
}

/// A library row with the menu that pins it, shown on hover or keyboard focus as on Web.
fn library_item(
    s: &DesktopState,
    link: El,
    id: &str,
    title: &str,
    source: &Arc<PinnedSource>,
) -> El {
    let anchor = format!("sidebar-options-{id}");
    let saving = s.pin_pending(source);
    let open = matches!(&s.panel, Panel::Menu(Menu::Library { anchor: a, .. }) if *a == anchor);
    let label = format!("{title} options");
    let (key, source) = (anchor.clone(), source.clone());
    let button = el()
        .key(anchor)
        .role("button")
        .label(label.clone())
        .help(label)
        .focusable(true)
        .on_press(move |s: &mut DesktopState| {
            s.panel = Panel::Menu(Menu::Library {
                anchor: key.clone(),
                source: source.clone(),
            });
        })
        .disabled(s.pending_pin.is_some())
        .pin(
            None,
            Some((ROW_H - MORE_BUTTON) / 2.0),
            Some(space::XS),
            None,
        )
        .size(MORE_BUTTON, MORE_BUTTON)
        .radius(space::XS)
        .center()
        .hover(c(p().surface3))
        .press_scale(PRESS_SCALE)
        .child(if saving {
            spinner(space::LG).color(c(p().text_secondary))
        } else {
            icon(&ICON_MORE_HORIZONTAL, space::LG).color(c(p().text_primary))
        });
    let button = if open || saving {
        button
    } else {
        button.group_opacity(0.0, 1.0)
    };
    el().key(format!("sidebar-library-{id}"))
        .w_full()
        .hover_group()
        .child(link)
        .child(button)
}

fn nav(s: &DesktopState) -> El {
    let nav = col()
        .key("multiplex-nav")
        .role("tablist")
        .label("Multiplex Navigation")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(space::XS)
        .scroll(rune::ScrollSpec::default());
    match s.sidebar_page {
        SidebarPage::Main => nav.children(main_items(s)),
        SidebarPage::All => nav
            .child(instant(item(
                "nav-back",
                "Back",
                &ICON_ARROW_LEFT,
                false,
                |s| s.set_sidebar_page(SidebarPage::Main),
            )))
            .children(all_servers(s)),
    }
}

fn main_items(s: &DesktopState) -> Vec<El> {
    let open = s.current_library();
    let live = s.live_tv_entry();
    let is_watchlist = s.is_in_watchlist();
    let mut items = vec![item(
        "nav-home",
        "Home",
        &ICON_HOME,
        s.screen == Screen::Home && !is_watchlist,
        DesktopState::open_home,
    )];
    if s.is_live() {
        items.push(item(
            "nav-watchlist",
            "Watchlist",
            &ICON_BOOKMARK,
            is_watchlist,
            DesktopState::open_watchlist,
        ));
    }
    items.extend(s.sidebar_pins().into_iter().filter_map(|pin| match pin {
        SidebarPin::Shelf(index) => {
            let shelf = &s.shelves[index];
            let link = item(
                format!("nav-pin-{}", shelf.shelf_id),
                &shelf.title,
                kind_icon(shelf.kind),
                open == Some(index),
                move |s| s.open_library(Some(index)),
            );
            Some(library_item(
                s,
                link,
                &shelf.shelf_id,
                &shelf.title,
                s.section(index)?,
            ))
        }
        SidebarPin::Elsewhere(library) => Some(elsewhere(s, "nav-pin", &library)),
    }));
    if s.is_arriving() {
        items.push(blank_items(s, BLANK_PINS));
    }
    items.extend(live.map(|index| {
        item(
            "nav-live-tv",
            "Live TV",
            &ICON_RADIO,
            open == Some(index),
            move |s| s.open_library(Some(index)),
        )
    }));
    items.push(instant(item(
        "nav-more",
        "More",
        &ICON_MORE_HORIZONTAL,
        // An unpinned library has no row of its own here, so More holds its place.
        open.is_some_and(|index| Some(index) != live && !s.pinned_shelves().contains(&index)),
        |s| s.set_sidebar_page(SidebarPage::All),
    )));
    if s.is_live() {
        items.push(item(
            "sidebar-downloads",
            "Downloads",
            &ICON_DOWNLOAD,
            s.screen == Screen::Library(LibraryTab::Downloads),
            DesktopState::open_downloads,
        ));
    }
    items
}

fn all_servers(s: &DesktopState) -> Vec<El> {
    if s.is_arriving() {
        let name = s.reaching().map_or("", |reaching| reaching.server_name());
        let count = rows_past_window(ROW_H + space::XS);
        return vec![server_heading(name), blank_items(s, count)];
    }
    if s.servers.is_empty() {
        return connected(s, s.server_name.as_deref().unwrap_or("Plex Media"));
    }
    s.servers
        .iter()
        .enumerate()
        .flat_map(|(i, server)| group(s, i, server))
        .collect()
}

/// Section keys repeat across servers, so rows on another server are keyed by both.
fn elsewhere_id(source: &PinnedSource) -> String {
    format!("{}-{}", source.machine_identifier, source.directory_id)
}

/// A library on a server other than the connected one. A spinner stands in for its icon while
/// that server connects.
fn elsewhere(s: &DesktopState, prefix: &str, library: &ServerLibrary) -> El {
    let source = &library.source;
    let title = if source.title.is_empty() {
        media_kind_badge(library.kind)
    } else {
        &source.title
    };
    let glyph = if s.is_opening(source) {
        spinner(space::LG)
    } else {
        icon(kind_icon(library.kind), space::LG)
    };
    let id = elsewhere_id(source);
    let press = source.clone();
    let link = item_with(format!("{prefix}-{id}"), title, glyph, false, move |s| {
        s.open_elsewhere(&press)
    });
    library_item(s, link, &id, title, source)
}

/// Heading and rows for one server: its libraries, a spinner while it lists them, or a retry
/// button when it could not.
fn group(s: &DesktopState, index: usize, server: &Server) -> Vec<El> {
    let heading = |end: Option<El>| {
        row()
            .key(format!("sidebar-server-{index}"))
            .w_full()
            .min_h(ROW_H)
            .mt(space::SM)
            .items_center()
            .gap(space::SM)
            .px(space::SM)
            .child(group_text(&server.name).shrink().min_w(0.0))
            .children(end)
    };
    match &server.libraries {
        _ if s.active_server == Some(index) => connected(s, &server.name),
        Libraries::Loading => {
            let label = format!("Loading {} libraries", server.name);
            vec![heading(Some(
                el().key(format!("sidebar-server-loading-{index}"))
                    .role("status")
                    .label(label)
                    .child(spinner(space::MD).color(c(p().text_tertiary))),
            ))]
        }
        Libraries::Failed(error) => {
            let label = format!("Retry {}", server.name);
            let offline = format!("{} is offline. {error}", server.name);
            let retry = el()
                .key(format!("sidebar-server-retry-{index}"))
                .role("button")
                .label(label.clone())
                .help(label)
                .focusable(true)
                .on_press(move |s: &mut DesktopState| s.retry_server(index))
                .size(space::XL, space::XL)
                .radius(space::XS)
                .center()
                .hover(c(p().surface3))
                .press_scale(PRESS_SCALE)
                .child(icon(&ICON_REFRESH, space::LG).color(c(p().text_tertiary)));
            let warning = el()
                .role("status")
                .label(offline.clone())
                .help(offline)
                .child(icon(&ICON_ALERT, space::MD).color(c(p().text_tertiary)));
            vec![
                heading(Some(warning)).child(el().grow(1.0)).child(retry),
                hint("No libraries available"),
            ]
        }
        Libraries::Loaded(libraries) if libraries.is_empty() => {
            vec![heading(None), hint("No libraries found")]
        }
        Libraries::Loaded(libraries) => std::iter::once(heading(None))
            .chain(libraries.iter().map(|l| elsewhere(s, "nav-more", l)))
            .collect(),
    }
}

fn server_heading(name: &str) -> El {
    row()
        .key("sidebar-server-connected")
        .w_full()
        .h(ROW_H)
        .mt(space::SM)
        .items_center()
        .px(space::SM)
        .child(group_text(name))
}

/// The connected server's group, from the catalog already on screen.
fn connected(s: &DesktopState, name: &str) -> Vec<El> {
    std::iter::once(server_heading(name))
        .chain(s.library_shelves().into_iter().map(|index| {
            let shelf = &s.shelves[index];
            let link = item(
                format!("nav-more-shelf-{}", shelf.shelf_id),
                &shelf.title,
                kind_icon(shelf.kind),
                s.current_library() == Some(index),
                move |s| s.open_library(Some(index)),
            );
            match s.section(index).filter(|_| s.is_live()) {
                Some(source) => library_item(s, link, &shelf.shelf_id, &shelf.title, source),
                None => link,
            }
        }))
        .collect()
}

fn hint(note: &str) -> El {
    text(note.to_owned())
        .px(space::SM)
        .pb(space::XS)
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_tertiary))
}

fn group_text(label: &str) -> El {
    text(label.to_owned())
        .font(font(TypeRole::Overline, 100.0))
        .color(c(p().text_primary))
        .truncate()
}

fn settings_nav(s: &DesktopState) -> El {
    col()
        .key("settings-nav")
        .role("tablist")
        .label("Settings")
        .w_full()
        .grow(1.0)
        .gap(space::XS)
        .child(
            row()
                .h(ROW_H)
                .items_center()
                .px(space::SM)
                .child(group_text("Settings")),
        )
        .children(SettingsPage::ALL.map(|page| {
            let (key, glyph) = match page {
                SettingsPage::Appearance => ("settings-appearance", &ICON_PALETTE),
                SettingsPage::Playback => ("settings-playback", &ICON_MONITOR_PLAY),
                SettingsPage::Account => ("settings-account", &ICON_ACCOUNT),
            };
            item(
                key,
                page.label(),
                glyph,
                s.settings_page == page,
                move |s| s.open_settings(page),
            )
        }))
        .child(instant(item(
            "settings-back",
            "Back to Multiplex",
            &ICON_ARROW_LEFT,
            false,
            DesktopState::open_home,
        )))
}

/// A person's picture, or their initials while it loads or when they have none.
pub(super) fn portrait(s: &DesktopState, name: &str, thumb: Option<&str>, size: f32) -> El {
    match browse::person_art(s, thumb) {
        Some(pixels) => art_box(&Art::Image(pixels), size, size),
        None => el()
            .size(size, size)
            .radius(tokens::tile_radius())
            .center()
            .fill(c(p().surface3))
            .child(
                text(initials(name))
                    .font(font(TypeRole::Overline, 100.0))
                    .color(c(p().text_primary)),
            ),
    }
}

fn account(s: &DesktopState) -> El {
    let (name, detail, thumb) = match (&s.account, s.reaching()) {
        (Some(account), _) => (
            Some(account.name()),
            account.email.as_deref().or(server_name(s)),
            account.thumb.as_deref(),
        ),
        (None, Some(reaching)) => (reaching.user.as_deref(), server_name(s), None),
        (None, None) => (
            Some(s.user_name.as_deref().unwrap_or("Multiplex")),
            server_name(s),
            None,
        ),
    };
    let face = match name {
        Some(name) => portrait(s, name, thumb, AVATAR),
        None => pulsing(s, blank_tile(AVATAR, AVATAR)),
    };
    let open = matches!(s.panel, Panel::Menu(Menu::User(_)));
    row()
        .key("user-menu")
        .role("button")
        .label(name.map_or_else(
            || "Account menu".into(),
            |name| format!("Account menu for {name}"),
        ))
        .focusable(true)
        .on_press(DesktopState::open_user_menu)
        .w_full()
        .items_center()
        .gap(space::SM)
        .padding(space::SM)
        .radius(tokens::tile_radius())
        .fill(a(p().surface3, if open { 1.0 } else { 0.0 }))
        .hover_fill(c(p().surface2))
        .child(face)
        .child(two_lines(s, name, detail))
        .child(icon(&ICON_CHEVRONS, space::LG).color(c(p().text_tertiary)))
}
