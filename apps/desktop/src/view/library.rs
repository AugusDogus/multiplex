//! One library: its five views, the grid's type, filter and sort menus, and playlists.
use mpx_core_rs::Direction;
use mpx_protocol::LibraryShelf;
use mpx_tokens::TypeRole;
use rune::{El, Icon, col, el, icon, row, text};

use super::{
    ART, PILL, PRESS_SCALE, a, blank, blank_line, blank_tile,
    browse::{self, Context, INSET, listing, rail, scroller, sized_tile, tile, title_tile},
    c,
    controls::{
        Art, BUTTON_H, CONTROL_H, Tone, art_box, button, card_shadow, enabled, field, floating,
        icon_button, progress_bar,
    },
    font,
    icons::*,
    instant, item_count, kind_icon, note, pulsing, rows_past_window, server_skeleton, spinner,
    whole_page_failure,
};
use crate::{
    artwork::{ArtSlot, ArtSource},
    catalog::{Playlist, PlaylistType},
    metadata::{Kind, Metadata, runtime},
    state::{Choice, DesktopState, LibraryPivot, Load, Menu, Page, Panel},
    tokens::{self, palette as p, space, veil, with_palette},
};

const CATEGORY_COLUMNS: usize = 3;
/// Pictures in the rows of a playlist: a poster as high as a still is.
const ROW_ART_H: f32 = space::XL * 2.0 + space::MD;
const STILL_W: f32 = ROW_ART_H * 16.0 / 9.0;
/// Pictures in the rows of a playlist of songs.
const COVER_W: f32 = space::XL + space::LG;
/// Height of what opens the type, filter and sort menus.
const TRIGGER_H: f32 = space::XL + space::XS;
/// Playlists are managed in a narrower column, as on Web.
const PLAYLIST_W: f32 = space::XL * 42.0 + space::LG;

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
                .radius(PILL)
                .hover_group()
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
    if let Some(why) = s.library.failure(s.library_pivot)
        && s.awaited_server().is_none()
    {
        let why = format!("{} could not be shown. {why}", shelf.title);
        return whole_page_failure(&why, "retry-library", DesktopState::retry_library);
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
            .h(TRIGGER_H)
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
    // A spinner takes the place of the icon, which is as large.
    let mark = |choice: Choice, glyph: El| {
        let waits = view.waits_for() == Some(choice);
        if waits { spinner(space::LG) } else { glyph }.color(c(p().text_secondary))
    };
    let chevron = |choice| mark(choice, icon(&ICON_CHEVRON_DOWN, space::LG));
    let mut bar = row()
        .key("library-toolbar")
        .w_full()
        // As high before the server has said what there is to choose.
        .min_h(space::LG + TRIGGER_H + space::SM)
        .items_center()
        .gap(space::XS)
        // The words, not the padding around them, start where the posters do.
        .pl(if view.query.is_some() {
            INSET - space::SM
        } else {
            INSET - space::XS
        })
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
                .child(chevron(Choice::Type)),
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
                .child(chevron(Choice::Filter)),
            );
        }
        if !active.sorts.is_empty() {
            let title = view.active_sort().map_or("Title", |sort| &sort.title);
            let arrow = icon(direction_icon(query.direction()), space::LG);
            let arrow = mark(Choice::Sort, arrow);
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
    if view.query.is_none() && view.grid.load == Load::Loading {
        let word = |w| blank_line(font(TypeRole::Caption, 100.0), w);
        let words = [space::XL * 2.0, space::XL * 3.0, space::XL * 2.0].map(word);
        let pills = row().gap(space::LG).pl(space::XS).children(words);
        bar = bar.child(pulsing(s, pills));
    }
    bar.children(s.library_count().filter(|n| *n > 0).map(|count| {
        text(item_count(count))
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
    listing(
        s,
        &shelf.title,
        &s.library.grid,
        shelf.kind,
        width,
        |s, i, w| {
            let item = s.library.grid.items.get(i);
            item.map_or_else(el, |item| sized_tile(s, (0, i), item, Context::Browse, w))
        },
    )
}

fn recommended(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let Some(hubs) = &s.library.hubs else {
        let gap = browse::RAIL_GAP;
        return browse::rails_skeleton(s, "recommendations", shelf.kind, width, gap);
    };
    if hubs.is_empty() {
        return note(format!("No recommendations for {} yet.", shelf.title)).px(INSET);
    }
    col()
        .w_full()
        .gap(browse::RAIL_GAP)
        .children(hubs.iter().enumerate().map(|(row, hub)| {
            let tiles = hub.items.iter().enumerate();
            let tiles = tiles.map(|(i, item)| title_tile(s, (row, i), item, Context::Browse));
            let room = (width, INSET);
            let has_page = hub.path.is_some();
            let title = browse::opens(&format!("hub-open-{row}"), &hub.title, has_page, move |s| {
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
        return browse::grid_skeleton(s, "collections", shelf.kind, width);
    };
    if lists.is_empty() {
        return note(format!("No collections in {} yet.", shelf.title)).px(INSET);
    }
    let label = format!("{} collections", shelf.title);
    browse::poster_grid(s, &label, lists.len(), shelf.kind, width, |s, i, w| {
        let list = s.library.collections.as_ref().and_then(|l| l.get(i));
        list.map_or_else(el, |list| {
            let item = Metadata::from(list);
            sized_tile(s, (0, i), &item, Context::Plain, w)
                .key(format!("collection-{}", list.rating_key))
        })
    })
}

fn playlists(s: &DesktopState, shelf: &LibraryShelf, width: f32) -> El {
    let Some(lists) = &s.library.playlists else {
        return browse::grid_skeleton(s, "playlists", shelf.kind, width);
    };
    if lists.is_empty() {
        return note(format!("No playlists for {} yet.", shelf.title)).px(INSET);
    }
    let label = format!("{} playlists", shelf.title);
    browse::poster_grid(s, &label, lists.len(), shelf.kind, width, |s, i, w| {
        let list = s.library.playlists.as_ref().and_then(|l| l.get(i));
        list.map_or_else(el, |list| playlist_tile(s, list, w))
    })
}

fn playlist_tile(s: &DesktopState, playlist: &Playlist, w: f32) -> El {
    let kind = playlist.playlist_type.kind();
    let h = browse::poster_h(kind, w);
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
        let count = CATEGORY_COLUMNS * rows_past_window(h + gap);
        let blanks = tiles((0..count).map(|_| blank_tile(w, h)).collect());
        return server_skeleton(s, &format!("categories for {}", shelf.title), blanks);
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

/// One playlist: rename or delete it, and reorder, take out or open what is in it.
pub(super) fn playlist_page(s: &DesktopState, width: f32) -> El {
    let Some(Page::Playlist {
        playlist,
        rename,
        list,
        landing,
    }) = s.page()
    else {
        return el();
    };
    let delete = playlist.clone();
    let editable = !playlist.smart;
    let renamed = rename.text.trim();
    let delete = button(
        "delete-playlist",
        "Delete playlist",
        Some(&ICON_TRASH),
        Tone::Secondary,
        move |s| s.panel = Panel::ConfirmDelete(delete.clone()),
    )
    .h(BUTTON_H);
    let column = width.min(PLAYLIST_W);
    let header = col()
        .w_full()
        .gap(space::LG)
        .child(super::detail::list_hero(
            s,
            &Metadata::from(playlist),
            list,
            playlist.smart.then_some("Smart playlist"),
            vec![delete],
            column,
        ))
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
    let is_waiting = s.awaited_server().is_some() && matches!(list.load, Load::Failed(_));
    let rows = match &list.load {
        _ if !list.items.is_empty() && playlist.playlist_type == PlaylistType::Video => {
            videos(s, &list.items, editable, *landing, column)
        }
        _ if !list.items.is_empty() => col().w_full().gap(space::SM).children(
            list.items
                .iter()
                .enumerate()
                .map(|(i, item)| playlist_row(s, i, item, list.items.len(), editable)),
        ),
        _ if is_waiting || list.load == Load::Loading => {
            let is_video = playlist.playlist_type == PlaylistType::Video;
            let art_h = if is_video { ROW_ART_H } else { COVER_W * 1.4 };
            let row_h = art_h + space::MD * 2.0;
            let rows = (0..rows_past_window(row_h + space::SM))
                .map(|_| blank(el().w_full().h(row_h).radius(tokens::tile_radius())));
            let list = col().key("playlist-loading").w_full().gap(space::SM);
            // The space between two films is half in the row of each.
            let list = list.py(if is_video { space::XS } else { 0.0 });
            server_skeleton(s, &playlist.title, list.children(rows))
        }
        Load::Ready | Load::Loading => {
            note("This playlist is empty. Add a title from its More menu.")
        }
        Load::Failed(error) => note(error.clone()),
    };
    scroller(
        el().w_full()
            .px(INSET)
            .child(col().w(column).gap(space::XL).child(header).child(rows)),
    )
}

/// A row of a playlist on its way to another place, by its number in the playlist.
struct Dragged(String);

/// What can be done with a row of a playlist.
#[derive(Clone, Copy, PartialEq, Eq)]
enum Hold {
    /// The list orders itself.
    Fixed,
    Movable,
    /// The copy that follows the pointer.
    Held,
}

/// The films and episodes of a playlist. One that can be changed has its rows dragged into another
/// order.
fn videos(
    s: &DesktopState,
    items: &[Metadata],
    editable: bool,
    landing: Option<usize>,
    width: f32,
) -> El {
    // Stills are wider than posters, and the titles beside them stay in line.
    let art_w = if items.iter().any(|item| item.kind() == Kind::Episode) {
        STILL_W
    } else {
        ROW_ART_H * 2.0 / 3.0
    };
    let last = items.len();
    col()
        .w_full()
        .children(items.iter().enumerate().map(|(i, item)| {
            let line = |gap: usize, top: Option<f32>, bottom: Option<f32>| {
                (landing == Some(gap)).then(|| {
                    el().key("playlist-landing")
                        .pin(Some(0.0), top, Some(0.0), bottom)
                        .h(space::LINE * 2.0)
                        .inert()
                        .fill(c(p().accent))
                })
            };
            let hold = if editable { Hold::Movable } else { Hold::Fixed };
            let slot = el()
                .key(format!("playlist-slot-{i}"))
                .w_full()
                .py(space::XS)
                .child(video_row(s, i, item, (art_w, width), hold))
                // The gap between two rows belongs to both, and its line lies in the middle.
                .children(line(i, Some(-space::LINE), None))
                .children(
                    (i + 1 == last)
                        .then(|| line(last, None, Some(-space::LINE)))
                        .flatten(),
                );
            if !editable {
                return slot;
            }
            let gap = move |at: rune::PointerEvent| if at.y > at.h / 2.0 { i + 1 } else { i };
            slot.on_payload_hover(move |s: &mut DesktopState, hover, _| {
                s.show_landing(hover.point().map(gap));
            })
            .on_payload_drop_as(
                move |s: &mut DesktopState, row: &Dragged, at, _: &mut rune::Tx| {
                    s.land_playlist_item(&row.0, gap(at));
                },
            )
        }))
}

/// One film or episode: its place, a picture, what it is, how long, and how far it was watched.
fn video_row(
    s: &DesktopState,
    index: usize,
    item: &Metadata,
    (art_w, width): (f32, f32),
    hold: Hold,
) -> El {
    let is_episode = item.kind() == Kind::Episode;
    let (slot, w) = if is_episode {
        (ArtSlot::Episode, STILL_W)
    } else {
        (ArtSlot::Tile, ROW_ART_H * 2.0 / 3.0)
    };
    let mut art = art_box(&browse::item_art(s, item, slot), w, ROW_ART_H);
    if item.progress() > 0 {
        art = art.child(progress_bar(
            item.progress(),
            row()
                .pin(Some(0.0), None, Some(0.0), Some(0.0))
                .fill(a(ART.canvas, veil::TRACK)),
            ART.accent,
        ));
    }
    let detail = if is_episode {
        let parts = [item.grandparent_title.clone(), item.episode_code()];
        parts.into_iter().flatten().collect::<Vec<_>>().join(" · ")
    } else {
        item.captions().join(" · ")
    };
    let seen = item
        .time_left()
        .or_else(|| item.is_watched().then(|| "Watched".to_owned()));
    let length = item.duration.and_then(runtime);
    let small = |line: String| {
        text(line)
            .font(font(TypeRole::Overline, 0.0))
            .color(c(p().text_secondary))
            .truncate()
    };
    let label = [Some(item.title.clone()), Some(detail.clone())]
        .into_iter()
        .chain([length.clone(), seen.clone()])
        .flatten()
        .collect::<Vec<_>>()
        .join(", ");
    let id = item
        .playlist_item_id
        .clone()
        .filter(|_| hold == Hold::Movable);
    let is_movable = id.is_some();
    let handle = id.map(|id| {
        let (palette, held) = (p(), item.clone());
        icon_button(
            format!("playlist-move-{index}"),
            format!("Move {}", item.title),
            &ICON_GRIP,
            |_| {},
        )
        .help("Drag to another place, or press the arrow keys")
        .cursor(rune::Cursor::Grab)
        .on_drag_payload(move |_: &DesktopState| Some(rune::DragPayload::new(Dragged(id.clone()))))
        // The whole row follows the pointer. It is drawn after the page, once its palette is no
        // longer set.
        .drag_ghost_offset(
            -(space::MD + space::LINE),
            -(ROW_ART_H - CONTROL_H) / 2.0 - space::MD - space::LINE,
        )
        .drag_preview(move |s: &DesktopState| {
            with_palette(palette, || {
                video_row(s, index, &held, (art_w, width), Hold::Held).w(width)
            })
        })
        .on_key(move |s: &mut DesktopState, event, _| {
            let up = match event.key {
                rune::Key::Up => true,
                rune::Key::Down => false,
                _ => return false,
            };
            s.step_playlist_item(index, up);
            true
        })
    });
    let remove = is_movable.then(|| {
        icon_button(
            format!("playlist-remove-{index}"),
            format!("Remove {} from this playlist", item.title),
            &ICON_CLOSE,
            move |s| s.remove_playlist_item(index),
        )
    });
    let open = item.clone();
    row()
        .key(format!("playlist-item-{index}"))
        .role("button")
        .label(label)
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
        .children(handle)
        .children((hold == Hold::Held).then(|| {
            el().size(CONTROL_H, CONTROL_H)
                .center()
                .child(icon(&ICON_GRIP, space::LG).color(c(p().text_secondary)))
        }))
        .child(
            row()
                .w(space::XL + space::XS)
                .justify_center()
                .child(note((index + 1).to_string())),
        )
        .child(row().w(art_w).justify_center().child(art))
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
                .child(small(detail)),
        )
        .child(
            col()
                .shrink_by(0.0)
                .items_end()
                .children(length.map(note))
                .children(seen.map(small)),
        )
        .children(remove)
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
                move |s| s.step_playlist_item(index, up),
            ),
            on,
        )
    };
    let open = item.clone();
    let w = COVER_W;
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
