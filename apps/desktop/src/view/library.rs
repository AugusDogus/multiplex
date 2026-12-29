//! One library: its five views, the grid's type, filter and sort menus, and playlists.
use mpx_core_rs::Direction;
use mpx_protocol::LibraryShelf;
use mpx_tokens::TypeRole;
use rune::{El, Icon, col, el, icon, row, text};

use super::{
    ART, PILL, PRESS_SCALE, a,
    browse::{self, Context, INSET, listing, rail, scroller, tile, title_tile},
    c,
    controls::{
        Art, CONTROL_H, Tone, art_box, button, card_shadow, enabled, field, floating, icon_button,
    },
    failure, font, heading,
    icons::*,
    instant, item_count, kind_icon, note, skeleton,
};
use crate::{
    artwork::{ArtSlot, ArtSource},
    catalog::Playlist,
    metadata::Metadata,
    state::{DesktopState, LibraryPivot, Load, Menu, Page, Panel},
    tokens::{self, palette as p, space, veil, with_palette},
};

const CATEGORY_COLUMNS: usize = 3;
/// Playlists are managed in a narrower column, as on Web.
const PLAYLIST_W: f32 = space::XL * 42.0 + space::LG;

const fn pivot_icon(pivot: LibraryPivot) -> &'static Icon {
    match pivot {
        LibraryPivot::Recommended => &ICON_SPARKLES,
        LibraryPivot::Library => &ICON_LIBRARY,
        LibraryPivot::Collections => &ICON_LAYERS,
        LibraryPivot::Playlists => &ICON_PLAYLIST,
        LibraryPivot::Categories => &ICON_GRID,
    }
}

/// Library view switcher in the header.
pub(super) fn tabs(s: &DesktopState) -> El {
    row()
        .key("library-tabs")
        .role("tablist")
        .label("Library views")
        .items_center()
        .gap(space::XS)
        .padding(space::XS)
        .radius(PILL)
        .fill(c(p().surface3))
        .children(LibraryPivot::ALL.into_iter().map(|pivot| {
            let active = s.library_pivot == pivot;
            let ink = c(if active {
                p().text_primary
            } else {
                p().text_secondary
            });
            let tab = row()
                .key(format!("library-pivot-{}", pivot.label().to_lowercase()))
                .role("tab")
                .label(pivot.label())
                .a11y_selected(active)
                .focusable(true)
                .on_press(move |s: &mut DesktopState| s.library_pivot = pivot)
                .h(CONTROL_H)
                .px(space::LG)
                .items_center()
                .gap(space::SM)
                .radius(PILL)
                .hover_group()
                .child(
                    icon(pivot_icon(pivot), space::LG)
                        .color(ink)
                        .group_color(c(p().text_primary)),
                )
                .child(
                    text(pivot.label())
                        .font(font(TypeRole::Caption, 100.0))
                        .color(ink)
                        .group_color(c(p().text_primary)),
                );
            instant(if active {
                card_shadow(tab.fill(c(p().canvas)))
            } else {
                tab
            })
        }))
}

pub(super) fn page(s: &DesktopState, width: f32) -> El {
    let Some(shelf) = s.shelves.get(s.selection.0) else {
        return scroller(note("No libraries on this server yet.").px(INSET));
    };
    if let Some(why) = s.library.failure(s.library_pivot) {
        let why = format!("{} could not be shown. {why}", shelf.title);
        return scroller(el().w_full().px(INSET).child(failure(
            &why,
            "retry-library",
            DesktopState::retry_library,
        )));
    }
    let body = match s.library_pivot {
        LibraryPivot::Recommended => recommended(s, shelf, width),
        LibraryPivot::Library => {
            return col()
                .key("multiplex-library")
                .role("region")
                .label("Library")
                .w_full()
                .grow(1.0)
                .min_h(0.0)
                .child(toolbar(s))
                .child(scroller(grid(s, shelf, width)).pt(space::SM));
        }
        LibraryPivot::Collections => collections(s, shelf, width),
        LibraryPivot::Playlists => playlists(s, shelf, width),
        LibraryPivot::Categories => categories(s, shelf, width),
    };
    el().key("multiplex-library")
        .role("region")
        .label("Library")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .child(scroller(body).h_full())
}

/// Type, filter, sort, then how many titles match.
fn toolbar(s: &DesktopState) -> El {
    let view = &s.library;
    let trigger = |key: &'static str, lead: Option<El>, label: String, open: bool| {
        row()
            .key(key)
            .role("button")
            .label(label.clone())
            .focusable(true)
            .h(space::XL + space::XS)
            .items_center()
            .gap(space::XS)
            .px(space::SM)
            .radius(space::SM - space::XS / 2.0)
            .fill(a(p().surface3, if open { 1.0 } else { 0.0 }))
            .hover_fill(c(p().surface3))
            .children(lead.map(|lead| lead.color(c(p().text_secondary))))
            .child(
                text(label)
                    .font(font(TypeRole::Caption, 100.0))
                    .color(c(p().text_primary)),
            )
    };
    let open = |wanted: fn(&Menu) -> bool| matches!(&s.panel, Panel::Menu(menu) if wanted(menu));
    let chevron = || icon(&ICON_CHEVRON_DOWN, space::LG).color(c(p().text_secondary));
    let mut bar = row()
        .key("library-toolbar")
        .w_full()
        .items_center()
        .gap(space::XS)
        // The words, not the padding around them, start where the posters do.
        .pl(INSET - space::SM)
        .pr(INSET)
        .pt(space::LG)
        .pb(space::SM);
    if let (Some(active), Some(query)) = (view.active_type(), &view.query) {
        if view.meta.grids().count() > 1 {
            bar = bar.child(
                trigger(
                    "library-type",
                    None,
                    active.title.clone(),
                    open(|m| matches!(m, Menu::Type)),
                )
                .on_press(|s: &mut DesktopState| s.panel = Panel::Menu(Menu::Type))
                .child(chevron()),
            );
        }
        if !active.filters.is_empty() {
            let label = if query.is_filtered() {
                "Filtered"
            } else {
                "All"
            };
            bar = bar.child(
                trigger(
                    "library-filter",
                    None,
                    label.into(),
                    open(|m| matches!(m, Menu::Filter(_))),
                )
                .on_press(DesktopState::open_filter_menu)
                .child(chevron()),
            );
        }
        if !active.sorts.is_empty() {
            let title = view.active_sort().map_or("Title", |sort| &sort.title);
            let arrow = icon(direction_icon(query.direction()), space::LG);
            bar = bar.child(
                trigger(
                    "library-sort",
                    Some(arrow),
                    format!("By {title}"),
                    open(|m| matches!(m, Menu::Sort)),
                )
                .on_press(|s: &mut DesktopState| s.panel = Panel::Menu(Menu::Sort)),
            );
        }
    }
    bar.children(s.library_count().filter(|n| *n > 0).map(|count| {
        text(count.to_string())
            .key("library-count")
            .label(item_count(count))
            .pl(space::XS)
            .font(font(TypeRole::Caption, 0.0))
            .color(c(p().text_secondary))
    }))
}

pub(super) const fn direction_icon(direction: Direction) -> &'static Icon {
    match direction {
        Direction::Asc => &ICON_ARROW_UP,
        Direction::Desc => &ICON_ARROW_DOWN,
    }
}

fn grid(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let filtered = s.library.query.as_ref().is_some_and(|q| q.is_filtered());
    if filtered && s.library.grid.is_empty() {
        return row()
            .px(INSET)
            .items_center()
            .gap(space::MD)
            .child(note(format!("Nothing in {} matches.", shelf.title)))
            .child(button(
                "library-clear",
                "Show all",
                None,
                Tone::Secondary,
                DesktopState::clear_filters,
            ));
    }
    listing(s, &shelf.title, &s.library.grid, width, |s, i| {
        let item = s.library.grid.items.get(i);
        item.map_or_else(el, |item| title_tile(s, (0, i), item, Context::Browse))
    })
}

fn recommended(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let Some(hubs) = &s.library.hubs else {
        return browse::grid_skeleton("recommendations", shelf.kind, width);
    };
    if hubs.is_empty() {
        return note(format!("No recommendations for {} yet.", shelf.title)).px(INSET);
    }
    col()
        .w_full()
        .gap(space::XL + space::LG)
        .children(hubs.iter().enumerate().map(|(row, hub)| {
            let tiles = hub.items.iter().enumerate();
            let tiles = tiles.map(|(i, item)| title_tile(s, (row, i), item, Context::Browse));
            let room = (width, INSET);
            let long = browse::overflows(hub.items.len(), browse::POSTER_W, room);
            let more = hub.path.is_some() && (hub.more || long);
            let title = browse::opens(&format!("hub-open-{row}"), &hub.title, more, move |s| {
                let hub = s.library.hubs.as_ref().and_then(|hubs| hubs.get(row));
                if let Some(hub) = hub.cloned() {
                    s.open_hub(&hub);
                }
            });
            rail(
                s,
                &format!("hub-{row}"),
                &hub.title,
                title,
                tiles.collect(),
                browse::POSTER_W,
                room,
            )
        }))
}

fn collections(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let Some(lists) = &s.library.collections else {
        return browse::grid_skeleton("collections", shelf.kind, width);
    };
    if lists.is_empty() {
        return note(format!("No collections in {} yet.", shelf.title)).px(INSET);
    }
    let label = format!("{} collections", shelf.title);
    browse::poster_grid(s, &label, lists.len(), shelf.kind, width, |s, i| {
        let list = s.library.collections.as_ref().and_then(|l| l.get(i));
        list.map_or_else(el, |list| {
            let item = Metadata::from(list);
            title_tile(s, (0, i), &item, Context::Plain)
                .key(format!("collection-{}", list.rating_key))
        })
    })
}

fn playlists(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let Some(lists) = &s.library.playlists else {
        return browse::grid_skeleton("playlists", shelf.kind, width);
    };
    if lists.is_empty() {
        return note(format!("No playlists for {} yet.", shelf.title)).px(INSET);
    }
    let label = format!("{} playlists", shelf.title);
    browse::poster_grid(s, &label, lists.len(), shelf.kind, width, |s, i| {
        let list = s.library.playlists.as_ref().and_then(|l| l.get(i));
        list.map_or_else(el, |list| playlist_tile(s, list))
    })
}

fn playlist_tile(s: &DesktopState, playlist: &Playlist) -> El {
    let kind = playlist.playlist_type.kind();
    let (w, h) = browse::poster_size(kind);
    let art = match &playlist.composite {
        Some(path) => browse::wanted(
            s,
            &playlist.rating_key,
            kind,
            ArtSlot::Tile,
            path,
            ArtSource::Server,
        ),
        None => Art::Missing(&ICON_PLAYLIST),
    };
    let key = format!("playlist-{}", playlist.rating_key);
    let (open, delete) = (playlist.clone(), playlist.clone());
    let remove = with_palette(ART, || {
        floating(
            icon_button(
                format!("{key}-delete"),
                format!("Delete {}", playlist.title),
                &ICON_TRASH,
                move |s| s.panel = Panel::ConfirmDelete(delete.clone()),
            )
            .size(space::XL + space::XS, space::XL + space::XS)
            .pin(None, Some(space::SM), Some(space::SM), None)
            .group_opacity(0.0, 1.0)
            .group_focus_within(key.clone()),
            PILL,
        )
    });
    tile(
        key,
        format!("Playlist: {}", playlist.title),
        art_box(&art, w, h).child(remove),
        w,
        &playlist.title,
        &[item_count(playlist.leaf_count.unwrap_or_default())],
    )
    .on_press(move |s: &mut DesktopState| s.open_playlist(open.clone()))
}

/// Genre tiles that open the Library view filtered to that genre.
fn categories(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let gap = space::LG;
    let columns = CATEGORY_COLUMNS as f32;
    let w = ((width - INSET * 2.0 - gap * (columns - 1.0)) / columns).floor();
    let h = (w * 9.0 / 16.0).round();
    let tiles = |tiles: Vec<El>| {
        row()
            .w_full()
            .px(INSET)
            .flex_wrap()
            .gap(gap)
            .children(tiles)
    };
    let Some(categories) = &s.library.categories else {
        let blank = || skeleton(el().size(w, h).radius(tokens::tile_radius()));
        return tiles((0..CATEGORY_COLUMNS * 2).map(|_| blank()).collect())
            .role("status")
            .label(format!("Loading categories for {}", shelf.title));
    };
    if categories.is_empty() {
        return note(format!("No categories in {}.", shelf.title)).px(INSET);
    }
    tiles(
        categories
            .iter()
            .enumerate()
            .map(|(i, category)| {
                let art = match &category.thumb {
                    Some(path) => browse::wanted(
                        s,
                        &format!("category:{}", category.key),
                        shelf.kind,
                        ArtSlot::Episode,
                        path,
                        ArtSource::Server,
                    ),
                    None => Art::Missing(kind_icon(shelf.kind)),
                };
                let open = category.clone();
                art_box(&art, w, h)
                    .key(format!("category-{i}"))
                    .role("button")
                    .label(category.title.clone())
                    .focusable(true)
                    .on_press(move |s: &mut DesktopState| s.open_category(&open))
                    .hover_group()
                    .press_scale(PRESS_SCALE)
                    .child(
                        el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
                            .center()
                            .px(space::MD)
                            .fill(a(ART.canvas, veil::GLASS * 0.75))
                            .group_fill(a(ART.canvas, veil::GLASS / 2.0))
                            .child(
                                text(category.title.clone())
                                    .font(font(TypeRole::Body, 200.0))
                                    .color(c(ART.text_primary))
                                    .truncate(),
                            ),
                    )
            })
            .collect(),
    )
}

/// One playlist: rename or delete it, and reorder or open what is in it.
pub(super) fn playlist_page(s: &DesktopState, width: f32) -> El {
    let Some(Page::Playlist {
        playlist,
        rename,
        list,
    }) = s.page()
    else {
        return el();
    };
    let delete = playlist.clone();
    let editable = !playlist.smart;
    let renamed = rename.text.trim();
    let count = if list.load == Load::Ready {
        list.total
    } else {
        playlist.leaf_count.unwrap_or(list.items.len())
    };
    let panel = |e: El| {
        e.w_full()
            .padding(space::XL)
            .radius(space::MD)
            .border(space::LINE, a(p().text_primary, veil::SOFT))
    };
    let header = panel(col().gap(space::LG))
        .child(
            row()
                .w_full()
                .items_start()
                .gap(space::LG)
                .child(
                    col()
                        .grow(1.0)
                        .min_w(0.0)
                        .gap(space::XS)
                        .child(heading(playlist.title.clone()))
                        .child(note(if playlist.smart {
                            format!("{} · Smart playlist", item_count(count))
                        } else {
                            item_count(count)
                        })),
                )
                .child(button(
                    "delete-playlist",
                    "Delete playlist",
                    Some(&ICON_TRASH),
                    Tone::Secondary,
                    move |s| s.panel = Panel::ConfirmDelete(delete.clone()),
                )),
        )
        .children(editable.then(|| {
            row()
                .w_full()
                .max_w(space::XL * 24.0)
                .gap(space::SM)
                .child(
                    field(
                        "rename-playlist-field",
                        "New playlist name",
                        rename,
                        &playlist.title,
                    )
                    .on_edit_opt(|s: &mut DesktopState| s.playlist_name())
                    .on_submit(|s: &mut DesktopState, _: &mut rune::Tx| s.rename_playlist()),
                )
                .child(enabled(
                    button(
                        "rename-playlist",
                        "Rename",
                        Some(&ICON_PENCIL),
                        Tone::Secondary,
                        DesktopState::rename_playlist,
                    ),
                    !renamed.is_empty() && renamed != playlist.title,
                ))
        }));
    let rows = match &list.load {
        _ if !list.items.is_empty() => col().w_full().gap(space::SM).children(
            list.items
                .iter()
                .enumerate()
                .map(|(i, item)| playlist_row(s, i, item, list.items.len(), editable)),
        ),
        Load::Loading => col()
            .w_full()
            .gap(space::SM)
            .role("status")
            .label(format!("Loading {}", playlist.title))
            .children((0..3).map(|_| {
                skeleton(
                    el().w_full()
                        .h(space::XL * 3.0)
                        .radius(tokens::tile_radius()),
                )
            })),
        Load::Ready => note("This playlist is empty. Add a title from its More menu."),
        Load::Failed(error) => note(error.clone()),
    };
    scroller(
        el().w_full().px(INSET).child(
            col()
                .w(width.min(PLAYLIST_W))
                .gap(space::XL)
                .child(header)
                .child(rows),
        ),
    )
}

fn playlist_row(
    s: &DesktopState,
    index: usize,
    item: &Metadata,
    count: usize,
    editable: bool,
) -> El {
    let art = browse::item_art(s, item, ArtSlot::Tile);
    let detail = item
        .grandparent_title
        .clone()
        .or_else(|| item.parent_title.clone())
        .unwrap_or_else(|| item.kind().label().into());
    let movable = editable && item.playlist_item_id.is_some();
    let step = |name: &str, glyph, up: bool, on: bool| {
        enabled(
            icon_button(
                format!("playlist-{name}-{index}"),
                format!("Move {} {name}", item.title),
                glyph,
                move |s| s.move_playlist_item(index, up),
            ),
            on,
        )
    };
    let open = item.clone();
    let w = space::XL + space::LG;
    row()
        .key(format!("playlist-item-{index}"))
        .role("button")
        .label(item.title.clone())
        .focusable(true)
        .on_press(move |s: &mut DesktopState| s.open_metadata(&open))
        .w_full()
        .items_center()
        .gap(space::MD)
        .padding(space::MD)
        .radius(tokens::tile_radius())
        .fill(c(p().surface1))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .hover_fill(c(p().surface2))
        .child(art_box(&art, w, w * 1.4))
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .child(
                    text(item.title.clone())
                        .font(font(TypeRole::Body, 100.0))
                        .color(c(p().text_primary))
                        .truncate(),
                )
                .child(
                    text(detail)
                        .font(font(TypeRole::Overline, 0.0))
                        .color(c(p().text_secondary))
                        .truncate(),
                ),
        )
        .children(movable.then(|| step("up", &ICON_ARROW_UP, true, index > 0)))
        .children(movable.then(|| step("down", &ICON_ARROW_DOWN, false, index + 1 < count)))
}
