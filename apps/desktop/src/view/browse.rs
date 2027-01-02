//! Home rows, poster grids and the tiles in them.
use std::f32::consts::PI;

use mpx_protocol::MediaKind;
use mpx_tokens::TypeRole;
use rune::{El, Pixels, ScrollPos, Tx, col, el, icon, row, text};

use super::{
    ART, MIN_PAGE_W, PILL, PRESS_SCALE, a, blank_line, blank_line_h, blank_tile, c,
    controls::{
        Art, art_box, card_shadow, enabled, floating, icon_button, progress_bar, square_button,
    },
    failure, focus_ring, font, heading,
    icons::*,
    initials, kind_icon, note, rows_past_window, server_skeleton, spinner, whole_page_failure,
};
use crate::{
    artwork::{ArtRequest, ArtSlot, ArtSource, Artwork, discover_key},
    metadata::{Kind, Metadata},
    state::{DesktopState, FocusTarget, HomeRow, Listing, Load, spot},
    tokens::{self, palette as p, space, veil, with_palette},
};

/// Poster width, as on Web. Rows show more of them as the window grows.
pub(super) const POSTER_W: f32 = space::XL * 6.0 + space::LG;
pub(super) const GAP: f32 = space::LG;
/// Space beside a row's first tile, inside the page's own margin.
pub(super) const INSET: f32 = space::XL + space::SM;
/// Space between the rows of Home and of a library's recommendations.
pub(super) const RAIL_GAP: f32 = space::XL + space::LG;
const RAIL_TITLE_H: f32 = space::XL + space::SM;
/// From the top of one row of Home to the next, or a little less: a name can have two lines under it.
pub(crate) const HOME_ROW_H: f32 =
    RAIL_TITLE_H + space::LG * 2.0 + POSTER_W * 1.5 + CAPTION_H + RAIL_GAP;
/// Space between the rows of a grid.
const ROW_GAP: f32 = space::LG + space::XS;
/// Title and one caption line under a poster.
const CAPTION_H: f32 = space::XL * 2.0;
const PLAY_DISC: f32 = space::XL * 2.0;
/// Faces shown on a room poster before the rest collapse into a count.
const ROOM_FACES: usize = 3;

pub(super) fn home(s: &DesktopState, width: f32) -> El {
    let rows = s.home_rows();
    let page = col()
        .key(spot::HOME)
        .role("region")
        .label("Library Shelves")
        .scroll(rune::ScrollSpec::default())
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .pt(space::LG)
        .gap(RAIL_GAP)
        .on_scroll_offset_state(|s: &mut DesktopState, at: ScrollPos, tx: &mut Tx| {
            s.home_scroll.set(at.offset[1]);
            s.page_scrolled(at.offset[1]);
            tx.live_only();
        });
    if rows.is_empty() && (s.awaited_server().is_some() || s.is_arriving()) {
        return page.child(rails_skeleton(s, "Home", MediaKind::Movie, width, RAIL_GAP));
    }
    if rows.is_empty() {
        let server = s.server_name.as_deref().unwrap_or("This server");
        return page.px(INSET).child(note(format!(
            "{server} has nothing to show on Home yet. Open a library from the sidebar."
        )));
    }
    page.children(
        rows.into_iter()
            .enumerate()
            .map(|(i, row)| home_row(s, i, row, width)),
    )
    // Zero-height end marker: the gap before it leaves room after the last row without
    // insetting the scroll viewport from the window's bottom edge.
    .child(el().key("shelves-end").w_full().h(0.0))
}

fn home_row(s: &DesktopState, index: usize, shown: HomeRow, width: f32) -> El {
    let tiles = |context| -> Vec<El> {
        s.row_items(shown)
            .iter()
            .enumerate()
            .map(|(i, item)| title_tile(s, (index, i), item, context))
            .collect()
    };
    let room = (width, INSET);
    let plain =
        |key: &str, title: &str, tiles| rail(s, key, title, heading(title), tiles, POSTER_W, room);
    match shown {
        // As high as it was with cards, for as long as the viewer may be looking at it.
        HomeRow::WatchTogether if s.rooms().is_empty() => col()
            .key("home-watch-together")
            .w_full()
            .px(INSET)
            .pb(space::LG)
            .gap(space::LG)
            .child(
                row()
                    .h(RAIL_TITLE_H)
                    .items_center()
                    .child(heading("Watch Together")),
            )
            .child(
                blank_poster(POSTER_W, poster_h(MediaKind::Movie, POSTER_W))
                    .opacity(0.0)
                    .inert(),
            )
            .child(note("Nobody is watching together any more.").pin(
                Some(INSET),
                Some(RAIL_TITLE_H + space::LG),
                None,
                None,
            )),
        HomeRow::WatchTogether => {
            let cards = s.rooms().iter().enumerate();
            let cards = cards.map(|(i, room)| room_card(s, (index, i), room));
            plain("home-watch-together", "Watch Together", cards.collect())
        }
        HomeRow::ContinueWatching => {
            plain("shelf-recent", "Continue Watching", tiles(Context::Browse))
        }
        HomeRow::Hub(i) => {
            let hub = &s.hubs[i];
            let has_page = hub.path.is_some();
            let title = opens(&format!("hub-open-{i}"), &hub.title, has_page, move |s| {
                if let Some(hub) = s.hubs.get(i).cloned() {
                    s.open_hub(&hub);
                }
            });
            rail(
                s,
                &format!("hub-{i}"),
                &hub.title,
                title,
                tiles(Context::Browse),
                POSTER_W,
                room,
            )
        }
        HomeRow::Shelf(i) => {
            let shelf = &s.shelves[i];
            plain(
                &format!("shelf-{}", shelf.shelf_id),
                &shelf.title,
                tiles(Context::Browse),
            )
        }
    }
}

/// A row's title, which opens the whole list when it has a page of its own.
pub(super) fn opens(
    key: &str,
    title: &str,
    has_page: bool,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    if !has_page {
        return heading(title);
    }
    row().child(
        row()
            .key(key.to_owned())
            .role("link")
            .label(format!("Open {title}"))
            .focusable(true)
            .on_press(press)
            .hover_group()
            .items_center()
            .gap(space::XS)
            .min_w(0.0)
            .child(heading(title))
            .child(
                icon(&ICON_CHEVRON_RIGHT, space::LG + space::XS)
                    .color(c(p().text_secondary))
                    .group_color(c(p().text_primary)),
            ),
    )
}

/// Whether tiles `tile_w` wide run past the end of a row, given the page's width and its inset.
pub(super) fn overflows(tiles: usize, tile_w: f32, (width, inset): (f32, f32)) -> bool {
    tiles as f32 * (tile_w + GAP) - GAP > width - inset * 2.0
}

/// Titled horizontal row of tiles that runs to the page's edge, starting `inset` from it. Its
/// arrows appear only when there is more than fits.
pub(super) fn rail(
    s: &DesktopState,
    key: &str,
    label: &str,
    title: El,
    tiles: Vec<El>,
    tile_w: f32,
    (width, inset): (f32, f32),
) -> El {
    let row_key = format!("{key}-row");
    let ends = s.rail_ends.get(&row_key).copied().unwrap_or_default();
    let watched = row_key.clone();
    let step = f64::from((width * 0.8).max(MIN_PAGE_W));
    let arrow = |name: &str, label: &str, glyph, step: f64| {
        let target = row_key.clone();
        square_button(format!("{key}-{name}"), label, glyph, |_| {}).chain_on_press(
            move |_: &mut DesktopState, tx: &mut Tx| {
                tx.scroll_by_f64(target.clone(), Some(step), None);
            },
        )
    };
    let mut top = row()
        .w_full()
        .h(RAIL_TITLE_H)
        .px(inset)
        .items_center()
        .gap(space::XS)
        .child(el().grow(1.0).min_w(0.0).child(title));
    if overflows(tiles.len(), tile_w, (width, inset)) {
        top = top
            .child(enabled(
                arrow("back", "Scroll left", &ICON_CHEVRON_LEFT, -step),
                !ends.start,
            ))
            .child(enabled(
                arrow("next", "Scroll right", &ICON_CHEVRON_RIGHT, step),
                !ends.end,
            ));
    }
    col()
        .key(key.to_owned())
        .role("group")
        .label(label.to_owned())
        .w_full()
        .gap(space::LG)
        .child(top)
        .child(
            row()
                .key(row_key)
                .w_full()
                .px(inset)
                .pb(space::LG)
                .items_start()
                .gap(GAP)
                .scroll_x()
                .on_scroll_offset_state(move |s: &mut DesktopState, at: ScrollPos, tx: &mut Tx| {
                    // Redraws only when an arrow changes, not on every step of a scroll.
                    if !s.rail_scrolled(&watched, at.offset[0], at.max[0]) {
                        tx.live_only();
                    }
                })
                .children(tiles),
        )
}

/// Where a tile is, which decides whether it can be played straight from its poster.
#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Context {
    Browse,
    /// On the page of what it is part of, which already names that.
    Child,
    /// A season on its show's page, which says how many episodes it has.
    Season,
    /// Tiles whose artwork opens a list, such as collections.
    Plain,
}

/// Image for a tile, asked for as it is drawn.
pub(super) fn item_art(s: &DesktopState, item: &Metadata, slot: ArtSlot) -> Art {
    let kind = item.kind().media();
    let (key, path) = match slot {
        ArtSlot::Tile => item.poster(),
        ArtSlot::Backdrop => (&*item.rating_key, item.backdrop()),
        ArtSlot::Episode | ArtSlot::Avatar => (&*item.rating_key, item.thumb.as_deref()),
    };
    if !s.is_live() {
        return Art::Image(s.art.by_key(key, kind, slot));
    }
    let Some(path) = path else {
        return Art::Missing(match item.kind() {
            Kind::Collection => &ICON_LAYERS,
            Kind::Playlist => &ICON_PLAYLIST,
            _ => kind_icon(kind),
        });
    };
    wanted(s, key, kind, slot, path, ArtSource::Server)
}

pub(super) fn wanted(
    s: &DesktopState,
    key: &str,
    kind: MediaKind,
    slot: ArtSlot,
    path: &str,
    source: ArtSource,
) -> Art {
    let request = ArtRequest {
        key: key.into(),
        kind,
        slot,
        path: path.into(),
        source,
    };
    s.art.want(request).map_or(Art::Loading, Art::Image)
}

/// A person's picture. Plex accounts and cast link to public image hosts.
pub(super) fn person_art(s: &DesktopState, thumb: Option<&str>) -> Option<Pixels> {
    let thumb = thumb.filter(|_| s.is_live())?;
    match wanted(
        s,
        thumb,
        MediaKind::Movie,
        ArtSlot::Avatar,
        thumb,
        ArtSource::Public,
    ) {
        Art::Image(pixels) => Some(pixels),
        Art::Missing(_) | Art::Loading => None,
    }
}

pub(super) fn poster_h(kind: MediaKind, w: f32) -> f32 {
    let aspect = Artwork::tile_aspect(kind);
    (w * aspect.h as f32 / aspect.w as f32).round()
}

fn is_focused(s: &DesktopState, (row, index): (usize, usize)) -> bool {
    s.focus_visible
        && s.focus
            == FocusTarget::ShelfTile {
                shelf_idx: row,
                tile_idx: index,
            }
}

/// Darkens the bottom of a poster so what sits on it stays legible over bright art.
pub(super) fn bottom_scrim(height: f32) -> El {
    el().pin(Some(0.0), None, Some(0.0), Some(0.0))
        .h(height)
        .linear_gradient(
            PI,
            [(0.0, a(ART.canvas, 0.0)), (1.0, a(ART.canvas, veil::GLASS))],
        )
}

/// Progress near the bottom of a poster, as far from its sides as from its edge.
pub(super) fn poster_progress(percent: u8) -> Vec<El> {
    if percent == 0 {
        return vec![];
    }
    let inset = Some(space::SM);
    vec![
        bottom_scrim(space::XL * 2.0).key("progress-scrim"),
        progress_bar(
            percent,
            el().key("progress")
                .pin(inset, None, inset, inset)
                .radius(PILL)
                .clip_rounded(space::XS / 2.0)
                .fill(a(ART.text_primary, veil::TRACK)),
            ART.accent,
        ),
    ]
}

/// Progress along the bottom edge of artwork.
pub(super) fn edge_progress(percent: u8) -> Vec<El> {
    if percent == 0 {
        return vec![];
    }
    vec![
        bottom_scrim(space::XL * 2.0).key("progress-scrim"),
        progress_bar(
            percent,
            el().key("progress")
                .pin(Some(0.0), None, Some(0.0), Some(0.0))
                .fill(a(ART.canvas, veil::TRACK)),
            ART.accent,
        ),
    ]
}

/// Round play button over artwork, shown while its tile is hovered. It turns while its title starts.
pub(super) fn play_disc(
    key: String,
    label: String,
    is_starting: bool,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    el().key(key)
        .role("button")
        .label(label)
        .focusable(true)
        .on_press(press)
        .size(PLAY_DISC, PLAY_DISC)
        .radius(PILL)
        .center()
        .fill(c(ART.accent))
        .press_scale(PRESS_SCALE)
        .child(
            if is_starting {
                spinner(space::XL)
            } else {
                icon(&ICON_PLAY, space::XL)
            }
            .color(c(ART.on_accent)),
        )
}

/// Dims artwork under its hover controls.
pub(super) fn hover_layer(group: &str) -> El {
    el().key(format!("{group}-hover"))
        .pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .center()
        .fill(a(ART.canvas, veil::GLASS))
        .group_opacity(0.0, 1.0)
        .group_focus_within(group)
}

/// Poster for one title in a row: it opens the title's page, plays it, or lists what else can be
/// done.
pub(super) fn title_tile(
    s: &DesktopState,
    place: (usize, usize),
    item: &Metadata,
    context: Context,
) -> El {
    sized_tile(s, place, item, context, POSTER_W)
}

/// [`title_tile`] as wide as the column of a grid.
pub(super) fn sized_tile(
    s: &DesktopState,
    place: (usize, usize),
    item: &Metadata,
    context: Context,
    w: f32,
) -> El {
    let key = format!("tile-{}-{}", place.0, place.1);
    let kind = item.kind();
    let h = poster_h(kind.media(), w);
    let playable = context != Context::Plain && (item.is_playable() || super::menus::plays(kind));
    let anchor = format!("{key}-more");
    let mut poster = art_box(&item_art(s, item, ArtSlot::Tile), w, h)
        .key(format!("tile-art-{}-{}", place.0, place.1))
        .role("img")
        .label(format!("{} artwork", item.heading()))
        .children(poster_progress(match kind {
            // Shows and seasons keep their progress for their own page, as on Web.
            Kind::Show | Kind::Season => 0,
            _ => item.progress(),
        }));
    if playable {
        let target = item.clone();
        poster = poster.child(hover_layer(&key).child(play_disc(
            format!("{key}-play"),
            format!("Play {}", item.heading()),
            s.is_starting(&item.rating_key),
            move |s| s.play_metadata(&target),
        )));
    }
    if context != Context::Plain && kind != Kind::Collection {
        let together = matches!(
            kind,
            Kind::Movie | Kind::Show | Kind::Season | Kind::Episode
        );
        if together {
            let target = item.clone();
            let size = space::XL + space::XS;
            poster = poster.child(with_palette(ART, || {
                floating(
                    icon_button(
                        format!("{key}-together"),
                        format!("Watch Together {}", item.heading()),
                        &ICON_USERS,
                        move |s| s.watch_together_later(&target),
                    )
                    .size(size, size)
                    .pin(
                        None,
                        Some(space::SM),
                        Some(space::SM + size + space::XS),
                        None,
                    )
                    .group_opacity(0.0, 1.0)
                    .group_focus_within(key.clone()),
                    PILL,
                )
            }));
        }
        let (id, target) = (anchor.clone(), item.clone());
        poster = poster.child(with_palette(ART, || {
            floating(
                icon_button(
                    anchor.clone(),
                    format!("More actions for {}", item.heading()),
                    &ICON_MORE_HORIZONTAL,
                    move |s| s.open_item_menu(id.clone(), target.clone()),
                )
                .size(space::XL + space::XS, space::XL + space::XS)
                .pin(None, Some(space::SM), Some(space::SM), None)
                .group_opacity(0.0, 1.0)
                .group_focus_within(key.clone()),
                PILL,
            )
        }));
    }
    if let (Context::Season, Some(count)) = (context, item.leaf_count.filter(|n| *n > 0)) {
        poster = poster.child(episode_count(count));
    }
    if is_focused(s, place) {
        poster = poster.child(
            focus_ring(tokens::tile_radius()).key(format!("tile-focus-{}-{}", place.0, place.1)),
        );
    }
    let captions = match context {
        Context::Child => vec![],
        Context::Season => crate::metadata::count(item.leaf_count, "episode")
            .into_iter()
            .collect(),
        Context::Browse | Context::Plain => item.captions(),
    };
    let label = format!(
        "{}: {}",
        kind.label(),
        std::iter::once(item.heading().to_owned())
            .chain(captions.iter().cloned())
            .collect::<Vec<_>>()
            .join(", ")
    );
    let (open, hover, menu) = (item.clone(), item.clone(), item.clone());
    let menu_anchor = anchor;
    let tile = tile(key, label, poster, w, item.heading(), &captions)
        .on_press(move |s: &mut DesktopState| s.open_metadata(&open))
        .on_hover_change(move |s: &mut DesktopState, on, _: &mut Tx| {
            // The next step is almost always this title's page, so have it ready.
            if on {
                s.prefetch_item(&hover);
            }
        });
    if context != Context::Plain {
        tile.on_secondary_press(move |s: &mut DesktopState, _, _: &mut Tx| {
            s.open_item_menu(menu_anchor.clone(), menu.clone())
        })
    } else {
        tile
    }
}

/// How many episodes a season has, in the corner that its menu takes under the pointer.
fn episode_count(count: u64) -> El {
    el().pin(None, Some(space::SM), Some(space::SM), None)
        .min_w(space::LG + space::XS)
        .px(space::XS)
        .radius(space::XS)
        .center()
        .fill(c(ART.accent))
        .group_opacity(1.0, 0.0)
        .child(
            text(count.to_string())
                .font(font(TypeRole::Overline, 200.0))
                .color(c(ART.on_accent)),
        )
}

/// Poster over a title and its caption lines. The whole tile is one button.
pub(super) fn tile(
    key: String,
    label: String,
    poster: El,
    width: f32,
    title: &str,
    captions: &[String],
) -> El {
    col()
        .key(key)
        .role("button")
        .label(label)
        .focusable(true)
        .hover_group()
        .w(width)
        .gap(space::SM)
        .child(card_shadow(poster))
        .child(
            col()
                .w_full()
                .gap(space::LINE)
                .child(
                    text(title.to_owned())
                        .font(font(TypeRole::Caption, 100.0))
                        .color(c(p().text_primary))
                        .mb(space::LINE * 2.0)
                        .truncate(),
                )
                .children(captions.iter().map(|line| caption(line))),
        )
}

/// Height of a title and one caption line under a poster, with the space above them. A grid counts on
/// it for the rows it has not built yet.
fn words_h() -> f32 {
    let title = blank_line_h(font(TypeRole::Caption, 100.0));
    let caption = blank_line_h(font(TypeRole::Overline, 0.0));
    space::SM + title + space::LINE * 3.0 + caption
}

fn caption(line: &str) -> El {
    text(line.to_owned())
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_secondary))
        .truncate()
}

/// A Watchlist title. One this server has is an ordinary tile; the rest show Discover's poster.
fn watchlist_tile(s: &DesktopState, place: (usize, usize), w: f32) -> El {
    let entry = &s.watchlist[place.1];
    if let Some(item) = s.watchlist_metadata(entry) {
        return sized_tile(s, place, &item, Context::Browse, w);
    }
    let item = Metadata::from(entry);
    let kind = item.kind().media();
    let h = poster_h(kind, w);
    let art = match &entry.thumb {
        Some(thumb) => wanted(
            s,
            &discover_key(&entry.rating_key),
            kind,
            ArtSlot::Tile,
            thumb,
            ArtSource::Public,
        ),
        None => Art::Missing(kind_icon(kind)),
    };
    let mut poster = art_box(&art, w, h);
    if is_focused(s, place) {
        poster = poster.child(focus_ring(tokens::tile_radius()));
    }
    let index = place.1;
    tile(
        format!("tile-{}-{}", place.0, place.1),
        format!("{}: {}", item.kind().label(), entry.title),
        poster,
        w,
        &entry.title,
        &item.captions(),
    )
    .on_press(move |s: &mut DesktopState| s.open_watchlist_item(index))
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
pub(super) fn faces(s: &DesktopState, users: &[crate::net::User], limit: usize) -> El {
    let shown = if users.len() > limit + 1 {
        limit
    } else {
        users.len()
    };
    let size = space::XL + space::SM;
    let ring = size + space::XS;
    let seat = |face: El, i: usize| {
        el().size(ring, ring)
            .radius(PILL)
            .center()
            .fill(c(ART.canvas))
            .ml(if i == 0 { 0.0 } else { -space::MD })
            .child(face)
    };
    let mut faces = row()
        .items_center()
        .children(users[..shown].iter().enumerate().map(|(i, user)| {
            let thumb = user.thumb.as_deref().or_else(|| s.face_of(user.id));
            // One letter stays whole under the next face.
            let first_name = user.name().split_whitespace().next().unwrap_or_default();
            seat(face(s, first_name, thumb, size), i)
        }));
    if users.len() > shown {
        let more = format!("+{}", users.len() - shown);
        faces = faces.child(seat(face(s, &more, None, size), shown));
    }
    faces
}

/// Round picture of a person, or their initials.
pub(super) fn face(s: &DesktopState, name: &str, thumb: Option<&str>, size: f32) -> El {
    let base = el().size(size, size).radius(PILL).clip_rounded(size / 2.0);
    match person_art(s, thumb) {
        Some(pixels) => base.pixels_fit(&pixels, rune::SurfaceFit::Fill),
        None => {
            let label = if name.starts_with('+') {
                name.to_owned()
            } else {
                initials(name)
            };
            base.fill(c(p().surface3)).center().child(
                text(label)
                    .font(font(TypeRole::Overline, 100.0))
                    .color(c(p().text_primary)),
            )
        }
    }
}

/// The poster of a room, whose place is empty until it is here.
pub(super) fn room_art(s: &DesktopState, room: &crate::net::Room) -> Art {
    match s.room_poster(room) {
        Some(poster) => Art::Image(poster),
        None if s.is_room_here(room) => Art::Loading,
        None => Art::Missing(&ICON_FILM),
    }
}

fn room_card(s: &DesktopState, place: (usize, usize), room: &crate::net::Room) -> El {
    let title = if room.title.is_empty() {
        "Watch Together"
    } else {
        room.title.as_str()
    };
    let joining = s.is_joining(room);
    let people = format_room_participants(&room.users);
    let (w, h) = (POSTER_W, poster_h(MediaKind::Movie, POSTER_W));
    let key = format!("home-room-{}", place.1);

    let badge = row()
        .pin(Some(space::SM), Some(space::SM), None, None)
        .items_center()
        .gap(space::XS)
        .px(space::SM)
        .py(space::XS)
        .radius(PILL)
        .fill(a(ART.canvas, veil::GLASS))
        .child(icon(&ICON_USERS, space::MD).color(c(ART.text_primary)))
        .child(
            text("Together")
                .font(font(TypeRole::Overline, 100.0))
                .color(c(ART.text_primary)),
        );
    // Play on hover, a spinner from the press until the lobby opens.
    let cue = if joining {
        el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
            .center()
            .fill(a(ART.canvas, veil::GLASS))
            .child(spinner(space::XL).color(c(ART.text_primary)))
    } else {
        hover_layer(&key).child(
            el().size(PLAY_DISC, PLAY_DISC)
                .radius(PILL)
                .center()
                .fill(c(ART.accent))
                .child(icon(&ICON_PLAY, space::XL).color(c(ART.on_accent))),
        )
    };
    let mut poster = with_palette(ART, || {
        art_box(&room_art(s, room), w, h)
            .role("img")
            .label(format!("{title} poster"))
            .child(bottom_scrim(space::XL * 3.0))
            .child(cue)
            .child(badge)
            .child(
                row()
                    .pin(Some(space::XS), None, None, Some(space::XS))
                    .child(faces(s, &room.users, ROOM_FACES)),
            )
    });
    if is_focused(s, place) {
        poster = poster.child(focus_ring(tokens::tile_radius()));
    }
    let label = if joining {
        format!("Joining {title}")
    } else {
        format!("Open Watch Together room for {title}, {people}")
    };
    let index = place.1;
    tile(key, label, poster, w, title, &[people])
        .on_press(move |state: &mut DesktopState| state.open_home_room(index))
}

/// Columns of a poster grid on a page `width` points wide, as far apart as on the shelves, and how
/// wide each is. Together they fill the page, as on Web.
pub(super) fn columns(width: f32) -> (usize, f32) {
    let track = width - INSET * 2.0;
    let across = (((track + GAP) / (POSTER_W + GAP)).floor() as usize).max(1);
    let gaps = GAP * (across - 1) as f32;
    (across, ((track - gaps) / across as f32).floor())
}

/// Every poster of a list, building only the rows in view. `build` draws the tile at an index.
pub(super) fn poster_grid(
    s: &DesktopState,
    label: &str,
    count: usize,
    kind: MediaKind,
    width: f32,
    build: fn(&DesktopState, usize, f32) -> El,
) -> El {
    let (across, w) = columns(width);
    s.grid_columns.set(across);
    let tile_h = poster_h(kind, w) + words_h();
    s.grid_pitch.set(tile_h + ROW_GAP);
    let palette = p();
    col()
        .key("poster-grid")
        .role("grid")
        .label(label.to_owned())
        .w(width - INSET * 2.0)
        .ml(INSET)
        .gaps(ROW_GAP, GAP)
        .virtual_grid_cols(across)
        .virtual_grid(
            count,
            (w, tile_h),
            |_: &DesktopState, i| format!("cell-{i}").into(),
            // Rows are built after the page, once its palette is no longer set.
            move |s: &DesktopState, i| // The grid names each cell, so the tile inside keeps its own key.
                with_palette(palette, || row().child(build(s, i, w))),
        )
}

/// A [`tile`] that is not here yet.
fn blank_poster(w: f32, h: f32) -> El {
    col()
        .w(w)
        .shrink_by(0.0)
        .gap(space::SM)
        .child(blank_tile(w, h))
        .child(
            col()
                .gap(space::LINE)
                .child(blank_line(font(TypeRole::Caption, 100.0), w * 0.8).mb(space::LINE * 2.0))
                .child(blank_line(font(TypeRole::Overline, 0.0), w * 0.45)),
        )
}

/// Rows of `across` tiles, `w` by `h` each with its words, down past the bottom of the window.
pub(super) fn tiles_skeleton(
    s: &DesktopState,
    what: &str,
    (across, w, h): (usize, f32, f32),
    (row_gap, gap): (f32, f32),
) -> El {
    let rows = (0..rows_past_window(h + row_gap)).map(|_| {
        row()
            .items_start()
            .gap(gap)
            .children((0..across).map(|_| blank_poster(w, h)))
    });
    let grid = col().key("grid-loading").w_full().gap(row_gap);
    server_skeleton(s, what, grid.children(rows))
}

/// [`poster_grid`] before its titles are here.
pub(super) fn grid_skeleton(s: &DesktopState, what: &str, kind: MediaKind, width: f32) -> El {
    let (across, w) = columns(width);
    let tile = (across, w, poster_h(kind, w));
    tiles_skeleton(s, what, tile, (ROW_GAP, GAP)).px(INSET)
}

/// Rows like those of [`rail`] before their titles are here, past the right edge and the bottom.
pub(super) fn rails_skeleton(
    s: &DesktopState,
    what: &str,
    kind: MediaKind,
    width: f32,
    gap: f32,
) -> El {
    /// Names of rows are not all as long.
    const NAMES: [f32; 3] = [space::XL * 7.0, space::XL * 5.0, space::XL * 6.0];
    let h = poster_h(kind, POSTER_W);
    let across = ((width - INSET) / (POSTER_W + GAP)).ceil() as usize;
    let pitch = RAIL_TITLE_H + h + space::LG * 2.0 + gap;
    let rails = (0..rows_past_window(pitch)).map(|i| {
        let name = blank_line(font(TypeRole::Title, 200.0), NAMES[i % NAMES.len()]);
        col()
            .gap(space::LG)
            .child(row().h(RAIL_TITLE_H).items_center().child(name))
            .child(
                row()
                    .pb(space::LG)
                    .items_start()
                    .gap(GAP)
                    .children((0..across).map(|_| blank_poster(POSTER_W, h))),
            )
    });
    let rows = col().key("rails-loading").w_full().pl(INSET).gap(gap);
    server_skeleton(s, what, rows.children(rails))
}

/// Scrolling page body for a grid.
pub(super) fn scroller(body: El) -> El {
    col()
        .key(spot::PAGE)
        .on_scroll_offset_state(|s: &mut DesktopState, at: ScrollPos, tx: &mut Tx| {
            s.page_scrolled(at.offset[1]);
            tx.live_only();
        })
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .scroll(rune::ScrollSpec::default())
        .pt(space::LG)
        .pb(space::XL)
        .child(body)
}

/// A list's grid, its placeholder, or why it is empty. `kind` is what it likely holds.
pub(super) fn listing(
    s: &DesktopState,
    what: &str,
    list: &Listing,
    kind: MediaKind,
    width: f32,
    build: fn(&DesktopState, usize, f32) -> El,
) -> El {
    let first = list.items.first();
    let kind = first.map_or(kind, |item| item.kind().media());
    match &list.load {
        _ if !list.items.is_empty() => poster_grid(s, what, list.items.len(), kind, width, build),
        Load::Loading => grid_skeleton(s, what, kind, width),
        Load::Ready => note(format!("Nothing in {what} yet.")).px(INSET),
        Load::Failed(_) if s.awaited_server().is_some() => grid_skeleton(s, what, kind, width),
        Load::Failed(error) => {
            row()
                .px(INSET)
                .child(failure(error, "retry-list", DesktopState::read_again))
        }
    }
}

/// Everything in one hub, collection or person's list. Only a collection has a header.
pub(super) fn titles(
    s: &DesktopState,
    title: &str,
    collection: Option<&Metadata>,
    list: &Listing,
    width: f32,
) -> El {
    // A list is mostly opened from the library it is in.
    let shelf = s.shelves.get(s.selection.0);
    let kind = shelf.map_or(MediaKind::Movie, |shelf| shelf.kind);
    let grid = listing(s, title, list, kind, width, |s, i, w| {
        match s.page() {
            Some(crate::state::Page::Titles { list, .. }) => list.items.get(i),
            _ => None,
        }
        .map_or_else(el, |item| sized_tile(s, (0, i), item, Context::Browse, w))
    });
    let Some(collection) = collection else {
        return match &list.load {
            Load::Failed(why) if list.items.is_empty() && s.awaited_server().is_none() => {
                whole_page_failure(why, "retry-list", DesktopState::read_again)
            }
            _ => scroller(grid),
        };
    };
    let header = super::detail::list_hero(s, collection, list, None, vec![], width - INSET * 2.0);
    scroller(
        col()
            .w_full()
            .gap(space::XL)
            .child(el().w_full().px(INSET).child(header))
            .child(grid),
    )
}

pub(super) fn watchlist(s: &DesktopState, width: f32) -> El {
    if s.watchlist.is_empty() && s.watchlist_unread {
        return scroller(grid_skeleton(s, "your Watchlist", MediaKind::Movie, width));
    }
    if let Some(why) = s
        .watchlist_failure
        .as_ref()
        .filter(|_| s.watchlist.is_empty())
    {
        let why = format!("Your Watchlist could not be read. {why}");
        return whole_page_failure(&why, "retry-watchlist", DesktopState::retry_watchlist);
    }
    if s.watchlist.is_empty() {
        return scroller(
            note("Your Watchlist is empty. Add a title from its More menu.").px(INSET),
        );
    }
    scroller(poster_grid(
        s,
        "Watchlist",
        s.watchlist.len(),
        MediaKind::Movie,
        width,
        |s, i, w| {
            if i < s.watchlist.len() {
                watchlist_tile(s, (0, i), w)
            } else {
                el()
            }
        },
    ))
}
