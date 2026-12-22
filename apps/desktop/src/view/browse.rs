//! Home and Library: poster rails, grids and the tiles in them.
use std::f32::consts::PI;

use mpx_protocol::{LibraryShelf, MediaItem, MediaKind};
use mpx_tokens::{TypeRole, focus, primitive};
use rune::{El, Tx, col, el, icon, row, text};

use super::controls::progress_bar;
use super::controls::{Art, PILL_H, action, art_box, busy, card_shadow, icon_button};
use super::{
    ART, DOCK_THUMB_H, ICON_CHEVRON_DOWN, ICON_CHEVRON_LEFT, ICON_CHEVRON_RIGHT, ICON_LAYERS,
    ICON_LIST, ICON_PLAY, ICON_USERS, PILL, PRESS_SCALE, ROOM_FACES, a, avatar, c, downloads_list,
    focus_ring, font, item_count, kind_icon, media_headings, seat_color, spinner, tile_edge,
};
use crate::{
    artwork::{ArtSlot, Artwork, discover_key, references},
    catalog::{Entry, Show},
    live::LibraryCommand,
    state::{
        DesktopState, FocusTarget, LibraryPivot, LibraryTab, Panel, Screen,
        media_item_progress_pct, media_item_title, media_kind_badge,
    },
    tokens::{self, palette as p, space, veil},
};

/// Room for a lifted tile inside a clipped scroll area.
const LIFT: f32 = space::SM;

/// Home, top to bottom as on Web: rooms to join, Continue Watching, Watchlist, then libraries.
/// The scroll viewport reaches into the page gutter, so tiles at either edge lift uncut.
pub(super) fn home(s: &DesktopState, width: f32) -> El {
    let shelves = s.home_shelves();
    let recent = shelves
        .iter()
        .filter(|&&i| s.shelves[i].shelf_id == "recent");
    let libraries = shelves
        .iter()
        .filter(|&&i| s.shelves[i].shelf_id != "recent");
    let mut page = col()
        .key("multiplex-shelves")
        .role("region")
        .label("Library Shelves")
        .scroll(rune::ScrollSpec::default())
        .w(width + LIFT * 2.0)
        .ml(-LIFT)
        .px(LIFT)
        .grow(1.0)
        .min_h(0.0)
        .gap(space::XL);
    if !s.rooms().is_empty() {
        page = page.child(watch_together_row(s, width));
    }
    page = page.children(recent.map(|&i| shelf_rail(s, i, width)));
    if !s.watchlist.is_empty() {
        page = page.child(watchlist_row(s, width));
    }
    page = page.children(libraries.map(|&i| shelf_rail(s, i, width)));
    if shelves.is_empty() && s.rooms().is_empty() && s.watchlist.is_empty() {
        page = page.child(note(format!(
            "No libraries are available on {}.",
            s.server_name.as_deref().unwrap_or("this server")
        )));
    }
    // Zero-height end marker: the column gap leaves breathing room after the last shelf without
    // insetting the scroll viewport from the window's bottom edge.
    page.child(el().key("shelves-end").w_full().h(0.0))
}

fn note(message: impl Into<String>) -> El {
    text(message.into())
        .wrap()
        .font(font(TypeRole::Caption, 100.0))
        .color(c(p().text_secondary))
}

fn heading(title: &str) -> El {
    text(title.to_owned())
        .role("heading")
        .font(font(TypeRole::Body, 300.0))
        .color(c(p().text_primary))
        .truncate()
}

fn subheading(detail: &str) -> El {
    text(detail.to_owned())
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_tertiary))
        .truncate()
}

/// Titled horizontal row of tiles. Its arrows appear only when there is more than fits.
fn rail(key: &str, label: &str, header: El, tiles: Vec<El>, layout: TileLayout) -> El {
    let row_key = format!("{key}-row");
    let page = f64::from(layout.art_w + space::LG) * layout.count as f64;
    let arrow = |name: &str, label: &str, glyph, step: f64| {
        let target = row_key.clone();
        icon_button(format!("{key}-{name}"), label, glyph, |_| {}).chain_on_press(
            move |_: &mut DesktopState, tx: &mut Tx| {
                tx.scroll_by_f64(target.clone(), Some(step), None);
            },
        )
    };
    let mut top = row()
        .w_full()
        .items_center()
        .gap(space::XS)
        .child(el().grow(1.0).min_w(0.0).child(header));
    if tiles.len() > layout.count {
        top = top
            .child(arrow("back", "Scroll left", &ICON_CHEVRON_LEFT, -page))
            .child(arrow("next", "Scroll right", &ICON_CHEVRON_RIGHT, page));
    }
    col()
        .key(key.to_owned())
        .role("group")
        .label(label.to_owned())
        .w_full()
        .gap(space::MD - LIFT)
        .child(top)
        .child(
            row()
                .key(row_key)
                .ml(-LIFT)
                .w(layout.width + LIFT * 2.0)
                .px(LIFT)
                .py(LIFT)
                .mb(-LIFT)
                .items_start()
                .gap(space::LG)
                .scroll_x()
                .scroll_edge_fade(space::XL)
                .children(tiles),
        )
}

fn shelf_rail(s: &DesktopState, index: usize, width: f32) -> El {
    let shelf = &s.shelves[index];
    let layout = TileLayout::new(s, shelf.kind, width);
    let tiles = shelf_tiles(s, index, layout);
    let header = if !s.is_live() || shelf.shelf_id == "recent" {
        heading(&shelf.title)
    } else {
        library_heading(s, index, shelf)
    };
    rail(
        &format!("shelf-{}", shelf.shelf_id),
        &shelf.title,
        header,
        tiles,
        layout,
    )
}

/// `Movies ›` over the server name. It opens the whole library.
fn library_heading(s: &DesktopState, index: usize, shelf: &LibraryShelf) -> El {
    row().child(
        col()
            .key(format!("shelf-open-{index}"))
            .role("link")
            .label(format!("Open {} in Library", shelf.title))
            .focusable(true)
            .on_press(move |state: &mut DesktopState| state.open_library(Some(index)))
            .hover_group()
            .gap(space::LINE)
            .child(
                row()
                    .items_center()
                    .gap(space::XS)
                    .child(heading(&shelf.title))
                    .child(
                        icon(&ICON_CHEVRON_RIGHT, space::LG)
                            .color(c(p().text_tertiary))
                            .group_color(c(p().text_primary)),
                    ),
            )
            .children(s.server_name.as_deref().map(subheading)),
    )
}

fn watchlist_row(s: &DesktopState, width: f32) -> El {
    let layout = TileLayout::new(s, MediaKind::Movie, width);
    let tiles = s.watchlist.iter().enumerate().map(|(i, entry)| {
        // A title this server has shows its library poster, which is already loaded.
        let art = match s.watchlist_position(entry) {
            Some((tab, index)) => match s.shelf_shows(tab).get(index) {
                Some(show) => show_art(s, show),
                None => item_art(s, &s.shelves[tab].items[index]),
            },
            None => s
                .art
                .loaded(&discover_key(&entry.rating_key), ArtSlot::Tile)
                .map_or(
                    Art::Missing(kind_icon(if entry.kind == "show" {
                        MediaKind::Tv
                    } else {
                        MediaKind::Movie
                    })),
                    Art::Image,
                ),
        };
        let year = entry.year.map(|y| y.to_string()).unwrap_or_default();
        tile(
            format!("watchlist-{i}"),
            entry.title.clone(),
            art_box(&art, layout.art_w, layout.row_h).child(tile_edge()),
            &entry.title,
            &year,
            false,
            layout,
        )
        .on_press(move |s: &mut DesktopState| s.open_watchlist_item(i))
    });
    rail(
        "watchlist",
        "Watchlist",
        col()
            .gap(space::LINE)
            .child(heading("Watchlist"))
            .child(subheading("Plex Discover")),
        tiles.collect(),
        layout,
    )
}

/// Active rooms, first on Home. Rendered only while there is a room to open.
fn watch_together_row(s: &DesktopState, width: f32) -> El {
    let layout = TileLayout::new(s, MediaKind::Movie, width);
    let rooms = s.rooms().iter().enumerate();
    rail(
        "home-watch-together",
        "Watch Together",
        heading("Watch Together"),
        rooms
            .map(|(i, room)| room_card(s, i, room, layout))
            .collect(),
        layout,
    )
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

/// Overlapping participant avatars, each cut out of its neighbor by a ring.
fn room_faces(users: &[crate::net::User]) -> El {
    let shown = if users.len() > ROOM_FACES + 1 {
        ROOM_FACES
    } else {
        users.len()
    };
    let size = space::XL + space::XS;
    let seat = |face: El, i: usize| {
        face.border(space::LINE * 2.0, c(ART.canvas))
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
                .fill(c(ART.surface3))
                .center()
                .child(
                    text(format!("+{}", users.len() - shown))
                        .font(font(TypeRole::Overline, 300.0))
                        .color(c(ART.text_primary)),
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
        .fill(a(ART.canvas, veil::GLASS))
        .backdrop_blur(space::MD)
        .child(icon(&ICON_USERS, space::MD).color(c(ART.text_primary)))
        .child(
            text("Together")
                .font(font(TypeRole::Overline, 300.0))
                .color(c(ART.text_primary)),
        );
    // The affordance: play on hover, a spinner from the press until the lobby opens.
    let disc = card_shadow(
        el().size(DOCK_THUMB_H, DOCK_THUMB_H)
            .radius(PILL)
            .center()
            .fill(c(ART.text_primary)),
    )
    .child(if joining {
        spinner(space::XL).color(c(ART.on_accent))
    } else {
        icon(&ICON_PLAY, space::XL).color(c(ART.on_accent))
    });
    let mut cue = full(el())
        .center()
        .fill(a(ART.canvas, veil::TRACK))
        .child(disc);
    if !joining {
        cue = cue.group_opacity(0.0, 1.0);
    }

    let mut poster = art_box(&Art::Image(s.room_poster(room)), layout.art_w, layout.row_h)
        .role("img")
        .label(format!("{title} poster"))
        .motion(tokens::lift_spring())
        .group_scale(focus::HOVER_SCALE);
    if !room.users.is_empty() {
        poster = poster.child(bottom_scrim(space::XL * 3.0));
    }
    poster = poster.child(cue).child(badge);
    if !room.users.is_empty() {
        poster = poster.child(
            row()
                .pin(Some(space::SM), None, None, Some(space::SM))
                .child(room_faces(&room.users)),
        );
    }
    let label = if joining {
        format!("Joining {title}")
    } else {
        format!("Open Watch Together room for {title}, {people}")
    };
    tile(
        format!("home-room-{i}"),
        label,
        poster.child(tile_edge()),
        title,
        &people,
        false,
        layout,
    )
    .press_scale(PRESS_SCALE)
    .on_press(move |state: &mut DesktopState| state.open_home_room(i))
}

/// Darkens the bottom of a poster so what sits on it stays legible over bright art.
fn bottom_scrim(height: f32) -> El {
    el().pin(Some(0.0), None, Some(0.0), Some(0.0))
        .h(height)
        .linear_gradient(
            PI,
            [(0.0, a(ART.canvas, 0.0)), (1.0, a(ART.canvas, veil::SCRIM))],
        )
}

/// Tile size for a rail or grid `width` points wide.
#[derive(Clone, Copy)]
pub(super) struct TileLayout {
    width: f32,
    /// Tiles that fit across.
    count: usize,
    art_w: f32,
    row_h: f32,
}

impl TileLayout {
    fn new(s: &DesktopState, kind: MediaKind, width: f32) -> Self {
        let aspect = Artwork::tile_aspect(kind);
        let count = match (aspect == primitive::TILE_POSTER, room_drawer(s)) {
            (true, false) => 7,
            (false, false) => 6,
            (_, true) => 4,
        };
        let art_w = ((width + space::LG) / count as f32 - space::LG)
            .floor()
            .max(space::XL);
        Self {
            width,
            count,
            art_w,
            row_h: art_w * aspect.h as f32 / aspect.w as f32,
        }
    }
}

/// Whether the Watch Together drawer takes width from the page.
pub(super) fn room_drawer(s: &DesktopState) -> bool {
    s.show_room_panel && s.screen != Screen::Rooms
}

/// Artwork for a library title: the server's, a painted stand-in while that is not loaded, or
/// an icon when the server has none.
pub(super) fn item_art(s: &DesktopState, item: &MediaItem) -> Art {
    if let Some(pixels) = s.art.loaded(item.key(), ArtSlot::Tile) {
        return Art::Image(pixels);
    }
    // An episode stands in with its series poster.
    if let MediaItem::Tv(ep) = item
        && let Some(pixels) = s.art.loaded(&ep.series_rating_key, ArtSlot::Tile)
    {
        return Art::Image(pixels);
    }
    if s.is_live() && references(item).thumb.is_none() {
        return Art::Missing(kind_icon(item.media_kind()));
    }
    Art::Image(s.art.pixels(item, ArtSlot::Tile))
}

pub(super) fn show_art(s: &DesktopState, show: &Show) -> Art {
    if show.thumb.is_none() && s.art.loaded(&show.key, ArtSlot::Tile).is_none() {
        return Art::Missing(kind_icon(MediaKind::Tv));
    }
    Art::Image(s.art.by_key(&show.key, MediaKind::Tv, ArtSlot::Tile))
}

/// Poster with a two-line caption. The whole tile is one button.
fn tile(
    key: String,
    label: String,
    poster: El,
    title: &str,
    subtitle: &str,
    focused: bool,
    layout: TileLayout,
) -> El {
    col()
        .key(key)
        .role("button")
        .label(label)
        .focusable(true)
        .hover_group()
        .w(layout.art_w)
        .gap(space::XS)
        .child(card_shadow(
            poster
                .motion(tokens::lift_spring())
                .group_scale(focus::HOVER_SCALE),
        ))
        .child(
            text(title.to_owned())
                .mt(space::XS)
                .font(font(TypeRole::Caption, 200.0))
                .color(c(if focused {
                    p().text_primary
                } else {
                    p().text_secondary
                }))
                .group_color(c(p().text_primary))
                .truncate(),
        )
        .child(subheading(subtitle))
}

fn poster_progress(percent: u8) -> El {
    bottom_scrim(space::XL + space::SM).child(progress_bar(
        percent,
        el().pin(Some(space::SM), None, Some(space::SM), Some(space::SM))
            .fill(a(ART.text_primary, veil::TRACK)),
        ART.accent,
    ))
}

fn live_badge() -> El {
    row()
        .pin(Some(space::SM), Some(space::SM), None, None)
        .items_center()
        .gap(space::XS)
        .px(space::SM - space::XS / 2.0)
        .py(space::LINE * 2.0)
        .radius(space::XS)
        .fill(c(ART.live))
        .child(
            el().size(space::XS + space::LINE, space::XS + space::LINE)
                .radius(PILL)
                .fill(c(ART.text_primary)),
        )
        .child(
            text(media_kind_badge(MediaKind::LiveTv))
                .font(font(TypeRole::Overline, 400.0))
                .color(c(ART.text_primary)),
        )
}

/// Badge and progress over a title's artwork.
fn item_poster(s: &DesktopState, item: &MediaItem, layout: TileLayout) -> El {
    let poster = art_box(&item_art(s, item), layout.art_w, layout.row_h);
    let progress = media_item_progress_pct(item);
    if item.media_kind() == MediaKind::LiveTv {
        poster.child(live_badge())
    } else if progress > 0 {
        poster.child(poster_progress(progress))
    } else {
        poster
    }
}

/// Tiles for one shelf in [`DesktopState::tile_order`]. A TV library shows one poster per series.
fn shelf_tiles(s: &DesktopState, shelf_idx: usize, layout: TileLayout) -> Vec<El> {
    let shows = s.shelf_shows(shelf_idx);
    let items = &s.shelves[shelf_idx].items;
    s.tile_order(shelf_idx)
        .into_iter()
        .filter_map(|tile_idx| {
            let target = FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            };
            let focused = s.focus_visible && s.focus == target;
            let (poster, title, subtitle, name) = if let Some(show) = shows.get(tile_idx) {
                (
                    art_box(&show_art(s, show), layout.art_w, layout.row_h),
                    show.title.clone(),
                    episodes(show),
                    format!("{}: {}", media_kind_badge(MediaKind::Tv), show.title),
                )
            } else {
                let item = items.get(tile_idx)?;
                let (title, subtitle) = media_headings(item);
                let badge = media_kind_badge(item.media_kind());
                (
                    item_poster(s, item, layout),
                    title,
                    subtitle,
                    format!("{badge}: {}", media_item_title(item)),
                )
            };
            // Keyboard focus swaps the hairline for a ring without touching the card's box.
            let edge = if focused {
                focus_ring(tokens::tile_radius()).key(format!("tile-focus-{shelf_idx}-{tile_idx}"))
            } else {
                tile_edge()
            };
            let poster = poster
                .key(format!("tile-art-{shelf_idx}-{tile_idx}"))
                .role("img")
                .label(format!("{title} artwork"))
                .child(edge);
            Some(
                tile(
                    format!("tile-{shelf_idx}-{tile_idx}"),
                    name,
                    poster,
                    &title,
                    &subtitle,
                    focused,
                    layout,
                )
                .on_press(move |state: &mut DesktopState| {
                    state.focus = target;
                    state.select_tile(shelf_idx, tile_idx);
                }),
            )
        })
        .collect()
}

pub(super) fn episodes(show: &Show) -> String {
    match show.leaf_count {
        0 => "TV series".into(),
        1 => "1 episode".into(),
        n => format!("{n} episodes"),
    }
}

/// Tile for a hub entry, which can be a title or a folder such as a show or season.
fn entry_tile(s: &DesktopState, key: String, entry: &Entry, layout: TileLayout) -> El {
    let (poster, title, subtitle) = match entry {
        Entry::Playable(item, _) => {
            let (title, subtitle) = media_headings(item);
            (item_poster(s, item, layout), title, subtitle)
        }
        Entry::Folder { key, title } => {
            let art = s
                .art
                .loaded(key, ArtSlot::Tile)
                .map_or(Art::Missing(&ICON_LAYERS), Art::Image);
            (
                art_box(&art, layout.art_w, layout.row_h),
                title.clone(),
                String::new(),
            )
        }
    };
    let open = entry.clone();
    tile(
        key,
        entry.title(),
        poster.child(tile_edge()),
        &title,
        &subtitle,
        false,
        layout,
    )
    .on_press(move |s: &mut DesktopState| s.open_entry(open.clone()))
}

/// Library view switcher in the header.
pub(super) fn pivot_tabs(s: &DesktopState) -> El {
    row()
        .key("library-tabs")
        .role("tablist")
        .label("Library views")
        .items_center()
        .gap(space::XS)
        .padding(space::XS)
        .radius(PILL)
        .fill(c(p().surface2))
        .children(LibraryPivot::ALL.into_iter().map(|pivot| {
            let active = s.library_pivot == pivot;
            let tab = row()
                .key(format!("library-pivot-{}", pivot.label().to_lowercase()))
                .role("tab")
                .label(pivot.label())
                .a11y_selected(active)
                .focusable(true)
                .on_press(move |s: &mut DesktopState| s.library_pivot = pivot)
                .h(space::XL + space::XS)
                .px(space::MD)
                .items_center()
                .radius(PILL)
                .hover_group()
                .child(
                    text(pivot.label())
                        .font(font(TypeRole::Caption, 200.0))
                        .color(c(if active {
                            p().text_primary
                        } else {
                            p().text_secondary
                        }))
                        .group_color(c(p().text_primary)),
                );
            if active {
                card_shadow(tab.fill(c(if s.light_mode {
                    p().canvas
                } else {
                    p().surface4
                })))
            } else {
                tab
            }
        }))
}

/// One library in the view picked in the header, or the Downloads page.
pub(super) fn library(s: &DesktopState, tab: LibraryTab, width: f32) -> El {
    let (toolbar, body) = match tab {
        LibraryTab::Downloads => (
            title_bar("Downloads", None),
            // The Downloads sheet already lists these rows; avoid duplicate keyed buttons under it.
            if matches!(s.panel, Panel::Downloads) {
                col()
            } else {
                downloads_list(
                    s,
                    col()
                        .w_full()
                        .max_w(super::ROOM_DRAWER_W * 2.0)
                        .gap(space::SM),
                )
            },
        ),
        LibraryTab::Catalog => match s.shelves.get(s.selection.0) {
            Some(shelf) if s.library_shelves().contains(&s.selection.0) => (
                library_toolbar(s, shelf),
                match s.library_pivot {
                    LibraryPivot::Library => library_grid(s, shelf, width),
                    LibraryPivot::Recommended => recommended(s, shelf, width),
                    LibraryPivot::Collections => collections(s, shelf, width),
                    LibraryPivot::Playlists => playlists(s, shelf, width),
                },
            ),
            _ => (
                title_bar("Library", None),
                note("No libraries on this server yet."),
            ),
        },
    };
    col()
        .key("multiplex-library")
        .role("region")
        .label("Library")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(space::SM)
        .child(toolbar)
        .child(
            col()
                .key("library-content")
                .scroll(rune::ScrollSpec::default())
                .w(width + LIFT * 2.0)
                .ml(-LIFT)
                .px(LIFT)
                .pt(LIFT)
                .pb(space::XL)
                .grow(1.0)
                .min_h(0.0)
                .child(body),
        )
}

fn title_bar(title: &str, count: Option<usize>) -> El {
    row()
        .w_full()
        .min_h(PILL_H)
        .pb(space::SM)
        .items_center()
        .gap(space::SM)
        .child(
            row()
                .grow(1.0)
                .min_w(0.0)
                .items_center()
                .gap(space::MD)
                .child(
                    text(title.to_owned())
                        .key("library-heading")
                        .role("heading")
                        .font(font(TypeRole::Title, 300.0))
                        .color(c(p().text_primary))
                        .truncate(),
                )
                .children(count.map(|count| {
                    text(item_count(count))
                        .key("library-count")
                        .font(font(TypeRole::Caption, 0.0))
                        .color(c(p().text_tertiary))
                })),
        )
}

fn library_toolbar(s: &DesktopState, shelf: &LibraryShelf) -> El {
    let grid = s.library_pivot == LibraryPivot::Library;
    let mut bar = title_bar(&shelf.title, grid.then(|| s.library_count(s.selection.0)));
    if let Some(pinned) = s.active_pin() {
        let label = if pinned { "Unpin" } else { "Pin" };
        let pin = action("library-pin", label, DesktopState::toggle_library_pin);
        bar = bar.child(if s.shelf_pin_pending(s.selection.0) {
            busy(pin)
        } else {
            pin.disabled(s.pending_pin.is_some())
        });
    }
    if grid && shelf.kind != MediaKind::LiveTv {
        let label = s.library_sort.label();
        bar = bar.child(
            action("library-sort", label, DesktopState::cycle_library_sort)
                .label(format!("Sort by: {label}"))
                .gap(space::XS)
                .child(icon(&ICON_CHEVRON_DOWN, space::LG).color(c(p().text_secondary))),
        );
    }
    bar
}

fn grid(key: String, label: String, tiles: Vec<El>) -> El {
    row()
        .key(key)
        .role("grid")
        .label(label)
        .w_full()
        .flex_wrap()
        .items_start()
        .gap(space::LG)
        .children(tiles)
}

fn library_grid(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let index = s.selection.0;
    let layout = TileLayout::new(s, shelf.kind, width);
    grid(
        format!("library-grid-{index}"),
        shelf.title.clone(),
        shelf_tiles(s, index, layout),
    )
}

/// Shape-matched stand-in while the server lists a view.
fn grid_skeleton(what: &str, shelf: &LibraryShelf, layout: TileLayout) -> El {
    row()
        .key("library-loading")
        .role("status")
        .label(format!("Loading {what} for {}", shelf.title))
        .w_full()
        .gap(space::LG)
        .children((0..layout.count).map(|_| {
            super::skeleton(
                el().size(layout.art_w, layout.row_h)
                    .radius(tokens::tile_radius()),
            )
        }))
}

fn recommended(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let layout = TileLayout::new(s, shelf.kind, width);
    let Some(hubs) = &s.section_browse.hubs else {
        return grid_skeleton("recommendations", shelf, layout);
    };
    if hubs.is_empty() {
        return note(format!("No recommendations for {} yet.", shelf.title));
    }
    col()
        .w_full()
        .gap(space::XL)
        .children(hubs.iter().enumerate().map(|(i, hub)| {
            let entries = hub.entries.iter().enumerate();
            rail(
                &format!("hub-{i}"),
                &hub.title,
                heading(&hub.title),
                entries
                    .map(|(j, entry)| entry_tile(s, format!("hub-{i}-{j}"), entry, layout))
                    .collect(),
                layout,
            )
        }))
}

/// Tile for a collection or playlist, from its own artwork.
fn list_tile(
    s: &DesktopState,
    key: String,
    rating_key: &str,
    title: &str,
    count: Option<usize>,
    missing: &'static rune::Icon,
    layout: TileLayout,
) -> El {
    let art = s
        .art
        .loaded(rating_key, ArtSlot::Tile)
        .map_or(Art::Missing(missing), Art::Image);
    tile(
        key,
        title.to_owned(),
        art_box(&art, layout.art_w, layout.row_h).child(tile_edge()),
        title,
        &count.map(item_count).unwrap_or_default(),
        false,
        layout,
    )
}

fn collections(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let layout = TileLayout::new(s, shelf.kind, width);
    let Some(lists) = &s.section_browse.collections else {
        return grid_skeleton("collections", shelf, layout);
    };
    if lists.is_empty() {
        return note(format!("No collections in {} yet.", shelf.title));
    }
    let tiles = lists.iter().map(|list| {
        let (key, title) = (list.rating_key.clone(), list.title.clone());
        list_tile(
            s,
            format!("collection-{key}"),
            &key,
            &title,
            list.child_count,
            &ICON_LAYERS,
            layout,
        )
        .on_press(move |s: &mut DesktopState| {
            s.library_command(LibraryCommand::Collection(key.clone(), title.clone()));
        })
    });
    grid(
        "library-collections".into(),
        format!("{} collections", shelf.title),
        tiles.collect(),
    )
}

fn playlists(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let layout = TileLayout::new(s, shelf.kind, width);
    let Some(lists) = &s.section_browse.playlists else {
        return grid_skeleton("playlists", shelf, layout);
    };
    if lists.is_empty() {
        return note(format!("No playlists for {} yet.", shelf.title));
    }
    let tiles = lists.iter().map(|list| {
        let open = list.clone();
        list_tile(
            s,
            format!("playlist-{}", list.rating_key),
            &list.rating_key,
            &list.title,
            list.leaf_count,
            &ICON_LIST,
            layout,
        )
        .on_press(move |s: &mut DesktopState| s.panel = Panel::Playlist(open.clone()))
    });
    grid(
        "library-playlists".into(),
        format!("{} playlists", shelf.title),
        tiles.collect(),
    )
}
