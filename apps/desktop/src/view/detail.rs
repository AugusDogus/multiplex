//! One title's page: artwork, facts and actions, then its streams, seasons or episodes, and cast.
use mpx_tokens::TypeRole;
use rune::{El, TextStyle, Tx, col, el, icon, row, text};

use super::{
    ART, PILL, a, backdrop, blank, blank_line, blank_line_h,
    browse::{
        Context, INSET, POSTER_W, edge_progress, face, hover_layer, item_art, play_disc, poster_h,
        rail, rails_skeleton, scroller, tile, tiles_skeleton, title_tile,
    },
    c, clamp_words,
    controls::{
        Art, BUTTON_H, Tone, art_box, badge, busy, button, card_shadow, enabled, floating,
        icon_button, ringed, square_button,
    },
    failure, font, heading,
    icons::*,
    item_count, note, pulsing, rows_past_window, server_skeleton, tight,
};
use crate::{
    artwork::ArtSlot,
    live::Command,
    metadata::{Kind, Metadata, count},
    play_list,
    state::{DesktopState, FocusTarget, ItemView, Listing, Load, Menu, Panel, PlaysLater},
    tokens::{self, palette as p, space, veil, with_palette},
};

const HERO_POSTER_W: f32 = space::XL * 9.0 + space::XS;
const PAD: f32 = space::XL + space::SM;
/// Widest line of text beside the poster.
const TEXT_W: f32 = space::XL * 32.0;
/// Narrower pages put the poster above the text instead of beside it.
const SIDE_BY_SIDE_W: f32 = space::XL * 26.0;
const TITLE_LINES: usize = 4;
const SECTION_GAP: f32 = space::XL + space::SM;
const EPISODE_GAP: f32 = space::LG + space::XS;
const EPISODE_W: f32 = space::XL * 12.0;
/// As wide as the face, so that the first one starts where everything else on the page does.
const CAST_W: f32 = space::XL * 4.0;
const FACE: f32 = CAST_W;

/// The series an episode belongs to, for the trail back to it.
pub(super) fn series_key(item: &Metadata) -> Option<&str> {
    match item.kind() {
        Kind::Episode => item.grandparent_rating_key.as_deref(),
        Kind::Season => item.parent_rating_key.as_deref(),
        _ => None,
    }
}

pub(super) fn series_title(s: &DesktopState, item: &Metadata) -> Option<String> {
    let named = item.series().map(|(_, title)| title);
    named
        .or_else(|| s.series_title(series_key(item)?))
        .map(str::to_owned)
}

pub(super) fn page(s: &DesktopState, width: f32) -> El {
    let Some(view) = s.open_item() else {
        return el();
    };
    let item = &view.page.item;
    let column = width - INSET * 2.0;
    let inset = |section: El| el().w_full().px(INSET).child(section);
    let mut sections = vec![inset(hero(s, view, column))];
    if let Load::Failed(error) = &view.load
        && s.awaited_server().is_none()
    {
        sections.push(inset(failure(
            error,
            "retry-item",
            DesktopState::retry_item,
        )));
    }
    sections.extend(streams(item).map(inset));
    // Rows of tiles run to the page's edge, so they take its width and inset themselves.
    let runs = matches!(item.kind(), Kind::Show | Kind::Artist);
    let inside = children(s, view, if runs { width } else { column });
    sections.extend(inside.map(|section| if runs { section } else { inset(section) }));
    if !item.roles.is_empty() {
        sections.push(cast(s, item, width));
    }
    scroller(
        col()
            .key("item-page")
            .role("region")
            .label(format!("{} details", item.title))
            .w_full()
            .gap(SECTION_GAP)
            .children(sections),
    )
}

/// Covers keep the shape they were made in: square for music, wide for photos and home videos.
fn hero_h(kind: Kind) -> f32 {
    let ratio = match kind {
        // Plex draws a playlist from four of its titles, which makes a square.
        Kind::Artist | Kind::Album | Kind::Track | Kind::Playlist => 1.0,
        Kind::Photo | Kind::PhotoAlbum => 3.0 / 4.0,
        Kind::Clip => 9.0 / 16.0,
        _ => 3.0 / 2.0,
    };
    (HERO_POSTER_W * ratio).round()
}

/// Title sizes above the body scale, as on Web's own item page.
fn title_style() -> TextStyle {
    let base = font(TypeRole::Display, 0.0);
    tight(TextStyle::new((base.size * 1.2).round(), 700.0))
}

/// Width of the text beside or below the poster, on a page `width` wide.
fn hero_text_w(width: f32) -> f32 {
    if width >= SIDE_BY_SIDE_W {
        (width - PAD * 2.0 - HERO_POSTER_W - space::XL).min(TEXT_W)
    } else {
        width - PAD * 2.0
    }
}

/// What heads a page: `item`'s art behind its cover, `words` and `actions` beside that.
fn hero_frame(
    s: &DesktopState,
    item: &Metadata,
    under_cover: Option<El>,
    words: El,
    actions: El,
    width: f32,
) -> El {
    let mut hero = el()
        .key("item-hero")
        .w_full()
        .radius(space::LG)
        .clip_rounded(space::LG);
    // A playlist has no art of its own, and its cover would be stretched over the page.
    if item.kind() != Kind::Playlist
        && let Art::Image(pixels) = item_art(s, item, ArtSlot::Backdrop)
    {
        hero = hero.children(backdrop(&pixels, (0.9, 0.4)));
    }
    let poster = card_shadow(
        art_box(
            &item_art(s, item, ArtSlot::Tile),
            HERO_POSTER_W,
            hero_h(item.kind()),
        )
        .radius(space::MD)
        .clip_rounded(space::MD)
        .role("img")
        .label(format!("{} poster", item.title)),
    );
    let body = if width >= SIDE_BY_SIDE_W {
        row()
    } else {
        col()
    };
    hero.child(
        body.key("item-hero-body")
            .w_full()
            .items_start()
            .gap(space::XL)
            .padding(PAD)
            .child(col().gap(space::MD).child(poster).children(under_cover))
            .child(
                col()
                    .w(hero_text_w(width))
                    .gap(space::LG + space::XS)
                    .child(words)
                    .child(actions)
                    .children(item.summary.as_ref().map(|summary| {
                        text(summary.clone())
                            .key("item-summary")
                            .wrap()
                            .font(relaxed(TypeRole::Body, 1.5))
                            .color(c(p().text_secondary))
                    })),
            ),
    )
}

fn hero(s: &DesktopState, view: &ItemView, width: f32) -> El {
    let item = &view.page.item;
    let left = item.time_left().map(|left| {
        text(left)
            .key("time-left")
            .w(HERO_POSTER_W)
            .py(space::SM)
            .radius(tokens::tile_radius())
            .fill(c(p().surface3))
            .align(rune::Align::Center)
            .font(font(TypeRole::Caption, 100.0))
            .color(c(p().text_primary))
    });
    let words = titles(s, view, hero_text_w(width));
    hero_frame(s, item, left, words, actions(s, view), width)
}

/// Heads a collection or a playlist: its cover, how much is in it, Play, and Shuffle for songs.
/// `remark` ends the line that counts, and `more` follows the buttons.
pub(super) fn list_hero(
    s: &DesktopState,
    about: &Metadata,
    list: &Listing,
    remark: Option<&str>,
    more: Vec<El>,
    width: f32,
) -> El {
    let badges = row()
        .flex_wrap()
        .items_center()
        .gap(space::SM)
        .child(badge(about.kind().label(), true))
        .children(s.server_name.clone().map(|name| badge(name, false)));
    let is_known = list.is_settled() || !list.items.is_empty();
    let facts: Vec<_> = is_known
        .then(|| play_list::size(&list.items, list.total))
        .flatten()
        .into_iter()
        .chain(play_list::length(&list.items).filter(|_| list.is_settled()))
        .chain(remark.map(str::to_owned))
        .collect();
    let words = col()
        .w_full()
        .gap(space::SM)
        .child(badges)
        .child(hero_title(&about.title, hero_text_w(width)))
        .child(note(facts.join(" · ")).key("list-facts"));

    let first = play_list::first(&list.items);
    let mut bar = row().items_center().flex_wrap().gap(space::SM);
    if first.is_some() || !list.is_settled() {
        let label = if first.is_some_and(|item| item.resume_ms() > 0) {
            "Resume"
        } else {
            "Play"
        };
        let play = button(
            "list-play",
            label,
            Some(&ICON_PLAY),
            Tone::Primary,
            DesktopState::play_list,
        );
        let play = play.h(BUTTON_H);
        bar = bar.child(if s.plays_later(&PlaysLater::List) {
            busy(play)
        } else {
            play
        });
    }
    if play_list::songs(&list.items).len() > 1 {
        let shuffle = button(
            "list-shuffle",
            "Shuffle",
            Some(&ICON_SHUFFLE),
            Tone::Secondary,
            DesktopState::shuffle_list,
        );
        let shuffle = shuffle.h(BUTTON_H);
        bar = bar.child(if s.plays_later(&PlaysLater::Shuffled) {
            busy(shuffle)
        } else {
            shuffle
        });
    }
    hero_frame(s, about, None, words, bar.children(more), width)
}

fn hero_title(title: &str, width: f32) -> El {
    text(clamp_words(title, title_style(), width, TITLE_LINES))
        .key("item-title")
        .role("heading")
        .label(title.to_owned())
        .wrap()
        .max_lines(TITLE_LINES)
        .font(title_style())
        .color(c(p().text_primary))
}

/// Prose, with its lines further apart than a label's.
fn relaxed(role: TypeRole, spacing: f32) -> TextStyle {
    let style = font(role, 0.0);
    style.lh((style.size * spacing).round())
}

fn titles(s: &DesktopState, view: &ItemView, width: f32) -> El {
    let item = &view.page.item;
    let kind = item.kind();
    // A line that the server names later has its place from the start, and keeps it without one.
    let later = |is_due: bool, style: TextStyle, w: f32| {
        (is_due && view.is_early).then(|| match view.load {
            Load::Loading => pulsing(s, blank_line(style, w)),
            _ => row().h(blank_line_h(style)),
        })
    };
    // Of a series hardly any server names them. One that does has them there the next time.
    let has_directors = !view.is_early || matches!(kind, Kind::Movie | Kind::Episode);
    let directors = item.directors().filter(|_| has_directors);
    let library = item.library_section_title.clone().or_else(|| {
        let shelf = s.item_library(item).and_then(|i| s.shelves.get(i));
        shelf.map(|shelf| shelf.title.clone())
    });
    let badges = row()
        .flex_wrap()
        .items_center()
        .gap(space::SM)
        .child(badge(kind.label(), true))
        .children(library.map(|name| badge(name, false)))
        .children(s.server_name.clone().map(|name| badge(name, false)));

    // An episode and a season are led by their series, which the title leads to.
    let title = match kind {
        Kind::Season => series_title(s, item).unwrap_or_else(|| item.title.clone()),
        _ => item.heading().to_owned(),
    };
    let series = series_key(item)
        .filter(|_| title != item.title)
        .map(|key| (key.to_owned(), title.clone()));
    let second = match kind {
        Kind::Episode | Kind::Season => (title != item.title).then(|| item.title.clone()),
        Kind::Album | Kind::Track => item
            .grandparent_title
            .clone()
            .or_else(|| item.parent_title.clone()),
        _ => None,
    };
    let muted =
        |line: String, style: TextStyle| text(line).wrap().font(style).color(c(p().text_secondary));
    let facts = item
        .facts()
        .into_iter()
        .chain(item.episode_code())
        .collect::<Vec<_>>();
    let caption = font(TypeRole::Caption, 0.0);
    col()
        .w_full()
        .gap(space::SM)
        .child(badges)
        .child({
            let heading = hero_title(&title, width);
            match series {
                Some((key, name)) => heading
                    .focusable(true)
                    .help(format!("Open {name}"))
                    .on_press(move |s: &mut DesktopState| s.open_parent(&key, Kind::Show, &name)),
                None => heading,
            }
        })
        .children(second.map(|line| muted(line, font(TypeRole::Title, 0.0)).key("item-subtitle")))
        .children(
            directors
                .map(|names| muted(format!("Directed by {names}"), font(TypeRole::Body, 0.0)))
                .or_else(|| later(has_directors, font(TypeRole::Body, 0.0), space::XL * 8.0)),
        )
        .children(if facts.is_empty() {
            let is_due = matches!(kind, Kind::Movie | Kind::Show | Kind::Episode);
            later(is_due, caption, space::XL * 5.0)
        } else {
            let facts = facts.into_iter().map(|fact| muted(fact, caption));
            let line = row().key("item-facts").flex_wrap().gap(space::SM);
            Some(line.children(facts))
        })
        .children(
            item.genres()
                .map(|genres| muted(genres, caption))
                .or_else(|| {
                    let is_due = matches!(kind, Kind::Movie | Kind::Show);
                    later(is_due, caption, space::XL * 6.0)
                }),
        )
        .children(
            item.score()
                .map(|score| {
                    row()
                        .role("img")
                        .label(format!("Rated {score}"))
                        .items_center()
                        .gap(space::SM)
                        .child(icon(&ICON_STAR, space::LG).color(c(p().text_primary)))
                        .child(
                            text(score)
                                .font(font(TypeRole::Caption, 100.0))
                                .color(c(p().text_primary)),
                        )
                })
                .or_else(|| {
                    let is_due = matches!(kind, Kind::Movie | Kind::Show | Kind::Episode);
                    later(is_due, caption, space::XL * 2.0)
                }),
        )
}

/// Whether a title can be marked watched.
pub(super) fn is_markable(item: &Metadata) -> bool {
    matches!(
        item.kind(),
        Kind::Movie | Kind::Show | Kind::Season | Kind::Episode
    )
}

fn actions(s: &DesktopState, view: &ItemView) -> El {
    let item = &view.page.item;
    let target = view.page.target.as_deref();
    let mut bar = row().items_center().flex_wrap().gap(space::SM);
    let plays = target.is_some()
        || matches!(
            item.kind(),
            Kind::Movie
                | Kind::Show
                | Kind::Season
                | Kind::Episode
                | Kind::Artist
                | Kind::Track
                | Kind::Album
        );
    if plays {
        let label = if target.is_some_and(|t| Metadata::from(t).resume_ms() > 0) {
            "Resume"
        } else {
            "Play"
        };
        let ring = s.focus_visible && s.focus == FocusTarget::HeroCta;
        let play = button(
            "details-play",
            label,
            Some(&ICON_PLAY),
            Tone::Primary,
            DesktopState::play_selected,
        )
        .h(BUTTON_H);
        // An artist's songs are asked for when they are to play. What else is not known yet is waited
        // for after the press.
        let is_ready =
            target.is_some() || item.kind() == Kind::Artist || view.load == Load::Loading;
        let is_starting = target.is_some_and(|t| s.is_starting(t.key()))
            || s.plays_later(&PlaysLater::Title(item.rating_key.clone()));
        let play = if is_starting || (item.kind() == Kind::Artist && s.is_finding_songs()) {
            busy(play)
        } else {
            enabled(ringed(play, ring), is_ready)
        };
        bar = bar.child(play);
    }
    if is_markable(item) {
        let room = item.clone();
        let together = button(
            "details-watch-together",
            "Watch Together",
            Some(&ICON_USERS),
            Tone::Secondary,
            move |s| s.watch_together_later(&room),
        )
        .h(BUTTON_H);
        bar = bar.child(if s.is_opening_together(&item.rating_key) {
            busy(together)
        } else {
            enabled(together, target.is_some() || view.load == Load::Loading)
        });
        let watched = item.is_watched();
        let key = item.rating_key.clone();
        let label = if watched {
            "Mark Unwatched"
        } else {
            "Mark Watched"
        };
        let mark = square_button("details-watched", label, &ICON_CHECK, move |s| {
            s.send(Command::Watched(key.clone(), !watched))
        })
        .size(BUTTON_H, BUTTON_H)
        .a11y_selected(watched);
        bar = bar.child(if watched {
            mark.fill(c(p().surface4))
        } else {
            mark
        });
    }
    if item.kind() != Kind::Photo
        && let Some(link) = s.share_link(&item.rating_key)
    {
        let shared = s.shared_key.as_ref() == Some(&item.rating_key);
        let key = item.rating_key.clone();
        let (label, glyph) = if shared {
            ("Copied", &ICON_CHECK)
        } else {
            ("Share", &ICON_SHARE)
        };
        bar = bar.child(
            button(
                "details-share",
                label,
                Some(glyph),
                Tone::Secondary,
                move |s| s.shared_key = Some(key.clone()),
            )
            .h(BUTTON_H)
            .chain_on_press(move |_: &mut DesktopState, tx: &mut Tx| tx.copy(link.clone())),
        );
    }
    let menu = item.clone();
    let open =
        matches!(&s.panel, Panel::Menu(Menu::Item { anchor, .. }) if anchor == "details-more");
    let more = square_button(
        "details-more",
        "More actions",
        &ICON_MORE_HORIZONTAL,
        move |s| s.open_item_menu("details-more".into(), menu.clone()),
    )
    .size(BUTTON_H, BUTTON_H);
    bar.child(if open {
        more.fill(c(p().surface3))
    } else {
        more
    })
}

/// The chosen video, audio and subtitle streams.
fn streams(item: &Metadata) -> Option<El> {
    let rows = item.technical_rows();
    (!rows.is_empty()).then(|| {
        row()
            .key("item-streams")
            .role("group")
            .label("Media details")
            .w_full()
            .padding(space::LG)
            .gap(space::LG)
            .radius(space::MD)
            .fill(c(p().surface1))
            .border(space::LINE, a(p().text_primary, veil::SOFT))
            .children(rows.into_iter().map(|(label, value)| {
                col()
                    .grow(1.0)
                    .flex_basis(0.0)
                    .min_w(0.0)
                    .gap(space::XS)
                    .child(note(label))
                    .child(
                        text(value)
                            .font(font(TypeRole::Caption, 100.0))
                            .color(c(p().text_primary))
                            .truncate(),
                    )
            }))
    })
}

fn section(title: &str, body: El) -> El {
    col()
        .w_full()
        .gap(space::LG)
        .child(heading(title))
        .child(body)
}

/// Seasons as posters, episodes as stills, and anything else as a list of its parts.
fn children(s: &DesktopState, view: &ItemView, width: f32) -> Option<El> {
    let item = &view.page.item;
    let kind = item.kind();
    let children = &view.page.children;
    if children.is_empty() {
        let is_waiting = s.awaited_server().is_some() && view.load != Load::Ready;
        return (kind.has_children() && (is_waiting || view.load == Load::Loading))
            .then(|| placeholder(s, kind, width));
    }
    let tiles = |context| -> Vec<El> {
        children
            .iter()
            .enumerate()
            .map(|(i, child)| title_tile(s, (0, i), child, context))
            .collect()
    };
    Some(match kind {
        Kind::Season => section(
            &count(Some(children.len() as u64), "episode").unwrap_or_default(),
            episodes(s, children, width),
        ),
        Kind::Show => rail(
            s,
            "seasons",
            "Seasons",
            heading("Seasons"),
            tiles(Context::Season),
            POSTER_W,
            (width, INSET),
        ),
        Kind::Album => section(
            &play_list::size(children, children.len())
                .or_else(|| play_list::length(children))
                .unwrap_or_default(),
            tracks(children),
        ),
        Kind::Artist => rail(
            s,
            "albums",
            "Albums",
            heading(count(Some(children.len() as u64), "album").unwrap_or_default()),
            tiles(Context::Child),
            POSTER_W,
            (width, INSET),
        ),
        _ => section(
            &item_count(children.len()),
            row()
                .w_full()
                .flex_wrap()
                .gap(space::LG)
                .children(tiles(Context::Child)),
        ),
    })
}

fn placeholder(s: &DesktopState, kind: Kind, width: f32) -> El {
    const WHAT: &str = "what is inside";
    let titled = |body: El| {
        let name = pulsing(s, blank_line(font(TypeRole::Title, 200.0), space::XL * 5.0));
        col().w_full().gap(space::LG).child(name).child(body)
    };
    match kind {
        Kind::Show | Kind::Artist => rails_skeleton(s, WHAT, kind.media(), width, SECTION_GAP),
        Kind::Season => {
            let (across, w) = episode_width(width);
            let still = (across, w, (w * 9.0 / 16.0).round());
            titled(tiles_skeleton(s, WHAT, still, (space::XL, EPISODE_GAP)))
        }
        Kind::Album => {
            let songs = (0..rows_past_window(BUTTON_H + space::XS))
                .map(|_| blank(el().w_full().h(BUTTON_H).radius(tokens::tile_radius())));
            let songs = col().w_full().gap(space::XS).children(songs);
            titled(server_skeleton(s, WHAT, songs))
        }
        _ => {
            let (w, gap) = (POSTER_W, space::LG);
            let across = ((width + gap) / (w + gap)).floor().max(1.0) as usize;
            let tile = (across, w, poster_h(kind.media(), w));
            titled(tiles_skeleton(s, WHAT, tile, (gap, gap)))
        }
    }
}

fn episode_width(width: f32) -> (usize, f32) {
    let across = ((width / EPISODE_W).floor() as usize).clamp(1, 3);
    let gaps = EPISODE_GAP * (across - 1) as f32;
    (across, ((width - gaps) / across as f32).floor())
}

fn episodes(s: &DesktopState, list: &[Metadata], width: f32) -> El {
    let (across, w) = episode_width(width);
    s.grid_columns.set(across);
    let rows = list.chunks(across).enumerate().map(|(r, chunk)| {
        let cards = chunk.iter().enumerate();
        row()
            .w_full()
            .items_start()
            .gap(EPISODE_GAP)
            .children(cards.map(|(i, item)| episode(s, r * across + i, item, w)))
    });
    col()
        .key("episodes")
        .role("grid")
        .label("Episodes")
        .w_full()
        .gap(space::XL)
        .children(rows)
}

fn episode(s: &DesktopState, index: usize, item: &Metadata, w: f32) -> El {
    let key = format!("tile-0-{index}");
    let h = (w * 9.0 / 16.0).round();
    let still = item_art(s, item, ArtSlot::Episode);
    let play = item.clone();
    let mut art = art_box(&still, w, h)
        .role("img")
        .label(format!("{} still", item.title))
        .children(edge_progress(item.progress()))
        .child(hover_layer(&key).child(play_disc(
            format!("{key}-play"),
            format!("Play {}", item.title),
            s.is_starting(&item.rating_key),
            move |s| s.play_metadata(&play),
        )));
    if item.is_watched() && item.resume_ms() == 0 {
        art = art.child(with_palette(ART, || {
            floating(
                el().key("watched")
                    .size(space::XL, space::XL)
                    .pin(Some(space::SM), Some(space::SM), None, None)
                    .center()
                    .role("img")
                    .label("Watched"),
                PILL,
            )
            .child(icon(&ICON_CHECK, space::MD).color(c(ART.text_primary)))
        }));
    }
    let anchor = format!("{key}-more");
    let (id, target) = (anchor.clone(), item.clone());
    art = art.child(with_palette(ART, || {
        floating(
            icon_button(
                anchor.clone(),
                format!("More actions for {}", item.title),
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
    if s.focus_visible
        && s.focus
            == (FocusTarget::ShelfTile {
                shelf_idx: 0,
                tile_idx: index,
            })
    {
        art = art.child(super::focus_ring(tokens::tile_radius()));
    }
    let (open, hover, menu) = (item.clone(), item.clone(), item.clone());
    let line = item.episode_line();
    tile(
        key,
        format!("Episode: {}, {line}", item.title),
        art,
        w,
        &item.title,
        &[line],
    )
    .children(item.summary.as_ref().map(|summary| {
        text(summary.clone())
            .wrap()
            .max_lines(3)
            .font(relaxed(TypeRole::Caption, 1.7))
            .color(c(p().text_secondary))
    }))
    .on_press(move |s: &mut DesktopState| s.open_metadata(&open))
    .on_hover_change(move |s: &mut DesktopState, on, _: &mut Tx| {
        if on {
            s.prefetch_item(&hover);
        }
    })
    .on_secondary_press(move |s: &mut DesktopState, _, _: &mut Tx| {
        s.open_item_menu(anchor.clone(), menu.clone())
    })
}

fn tracks(list: &[Metadata]) -> El {
    let songs: std::rc::Rc<[Metadata]> = list.into();
    col()
        .w_full()
        .gap(space::XS)
        .children(list.iter().enumerate().map(|(i, track)| {
            let album = songs.clone();
            let number = track.index.map(|n| n.to_string()).unwrap_or_default();
            row()
                .key(format!("track-{i}"))
                .role("button")
                .label(format!("Play {}", track.title))
                .focusable(true)
                .on_press(move |s: &mut DesktopState| s.play_songs(&album, i))
                .w_full()
                .h(BUTTON_H)
                .px(space::MD)
                .items_center()
                .gap(space::LG)
                .radius(tokens::tile_radius())
                .hover(c(p().surface2))
                .child(note(number).w(space::XL))
                .child(
                    text(track.title.clone())
                        .grow(1.0)
                        .min_w(0.0)
                        .font(font(TypeRole::Caption, 0.0))
                        .color(c(p().text_primary))
                        .truncate(),
                )
                .children(track.duration.map(|ms| note(super::format_mmss(ms))))
        }))
}

fn cast(s: &DesktopState, item: &Metadata, width: f32) -> El {
    let people = item.roles.iter().enumerate().map(|(i, person)| {
        let line = |line: &str, style: TextStyle, ink| {
            text(line.to_owned())
                .max_w(CAST_W)
                .align(rune::Align::Center)
                .truncate()
                .font(style)
                .color(c(ink))
        };
        let card = col()
            .key(format!("cast-{i}"))
            .role("group")
            .label(match &person.role {
                Some(role) => format!("{} as {role}", person.tag),
                None => person.tag.clone(),
            })
            .w(CAST_W)
            .items_center()
            .gap(space::SM)
            .child(face(s, &person.tag, person.thumb.as_deref(), FACE))
            .child(line(
                &person.tag,
                font(TypeRole::Caption, 100.0),
                p().text_primary,
            ))
            .children(
                person
                    .role
                    .as_deref()
                    .map(|role| line(role, font(TypeRole::Overline, 0.0), p().text_secondary)),
            );
        // Leads to what else they are in, if the server numbers its cast.
        match person.person() {
            Some(number) => {
                let (name, thumb) = (person.tag.clone(), person.thumb.clone());
                card.role("button")
                    .focusable(true)
                    .press_scale(super::PRESS_SCALE)
                    .on_press(move |s: &mut DesktopState| {
                        s.open_cast(name.clone(), thumb.clone(), number)
                    })
            }
            None => card,
        }
    });
    rail(
        s,
        "cast",
        "Cast & Crew",
        heading("Cast & Crew"),
        people.collect(),
        CAST_W,
        (width, INSET),
    )
}
