//! One title's page: poster, full title, facts, actions and synopsis, laid out as on Web.
use std::f32::consts::FRAC_PI_2;

use mpx_protocol::{MediaItem, MediaKind};
use mpx_tokens::TypeRole;
use rune::{Align, El, Side, SurfaceFit, col, el, row, text};

use super::browse::{episodes, item_art, show_art};
use super::controls::{
    Art, BUTTON_H, Lead, Tone, art_box, busy, button, card_shadow, icon_button, menu_row,
    progress_bar, ringed,
};
use super::{
    ART, ICON_BOOKMARK, ICON_BOOKMARK_CHECK, ICON_CHECK, ICON_DOWNLOAD, ICON_EYE_OFF, ICON_LIST,
    ICON_MORE_HORIZONTAL, ICON_PLAY, ICON_TRASH, ICON_TV, ICON_USERS, PILL, a, c, clamp_words,
    episode_code, font, format_minutes, shade, tile_edge, time_left,
};
use crate::{
    artwork::ArtSlot,
    catalog::{PlaylistType, Show, resume_ms},
    live::{Command, LibraryCommand},
    state::{
        DesktopState, Panel, WatchState, media_item_progress_pct, media_item_subtitle,
        media_item_title,
    },
    tokens::{self, palette as p, space, veil},
};

const POSTER_W: f32 = space::XL * 8.75;
const MAX_W: f32 = space::XL * 48.0;
/// Synopsis measure.
const SUMMARY_W: f32 = space::XL * 32.0;
const TITLE_LINES: usize = 4;
/// Narrower cards put the poster above the text instead of beside it.
const SIDE_BY_SIDE_W: f32 = space::XL * 26.0;

/// What the page is about: a show, or one playable title.
#[derive(Clone, Copy)]
enum Subject<'a> {
    Show(&'a Show),
    Item(&'a MediaItem),
}

impl<'a> Subject<'a> {
    fn of(s: &'a DesktopState) -> Option<Self> {
        s.featured_show()
            .map(Self::Show)
            .or_else(|| s.featured_item().map(Self::Item))
    }

    fn key(self) -> &'a str {
        match self {
            Self::Show(show) => &show.key,
            Self::Item(item) => item.key(),
        }
    }

    fn title(self) -> String {
        match self {
            Self::Show(show) => show.title.clone(),
            // The series is on its own line, so an episode goes by its own name.
            Self::Item(MediaItem::Tv(ep)) => ep.title.clone(),
            Self::Item(item) => media_item_title(item),
        }
    }

    fn kind_label(self) -> &'static str {
        match self {
            Self::Show(_) => "Show",
            Self::Item(MediaItem::Movie(_)) => "Movie",
            Self::Item(MediaItem::Tv(_)) => "Episode",
            Self::Item(MediaItem::Music(_)) => "Track",
            Self::Item(MediaItem::Photo(_)) => "Photo",
            Self::Item(MediaItem::LiveTv(_)) => "Live TV",
        }
    }

    fn secondary(self, s: &DesktopState) -> Option<String> {
        match self {
            Self::Item(MediaItem::Tv(ep)) => Some(ep.series_title.clone()),
            Self::Item(MediaItem::Music(track)) => Some(track.artist_name.clone()),
            // Names what the channel is airing when the guide knows.
            Self::Item(MediaItem::LiveTv(_)) => Some(s.active_subtitle.clone()),
            _ => None,
        }
        .filter(|line| !line.is_empty())
    }

    fn facts(self) -> String {
        let runtime = |ms: u64| (ms > 0).then(|| format_minutes(ms));
        let facts: Vec<String> = match self {
            Self::Show(show) => vec![episodes(show)],
            Self::Item(MediaItem::Movie(m)) => [
                m.year.map(|y| y.to_string()),
                m.content_rating.clone(),
                runtime(m.duration_ms),
            ]
            .into_iter()
            .flatten()
            .collect(),
            Self::Item(MediaItem::Tv(ep)) => {
                std::iter::once(episode_code(ep.season_index, ep.episode_index))
                    .chain(runtime(ep.duration_ms))
                    .collect()
            }
            Self::Item(MediaItem::Music(track)) => std::iter::once(track.album_title.clone())
                .chain(runtime(track.duration_ms))
                .filter(|fact| !fact.is_empty())
                .collect(),
            Self::Item(item @ MediaItem::Photo(_)) => vec![media_item_subtitle(item)],
            Self::Item(MediaItem::LiveTv(_)) => vec![],
        };
        facts.join(" · ")
    }

    fn summary(self, s: &DesktopState) -> Option<String> {
        match self {
            Self::Show(show) => show.summary.clone(),
            Self::Item(MediaItem::Movie(m)) => m.summary.clone(),
            // The episode's own Continue Watching summary, or the series synopsis without one.
            Self::Item(MediaItem::Tv(ep)) => {
                s.synopses.get(&ep.rating_key).cloned().or_else(|| {
                    let (tab, index) = s.show_position(&ep.series_rating_key)?;
                    s.shelf_shows(tab).get(index)?.summary.clone()
                })
            }
            Self::Item(_) => None,
        }
        .filter(|summary| !summary.trim().is_empty())
    }

    fn watch_state(self, s: &DesktopState) -> Option<WatchState> {
        match self {
            Self::Show(show) => Some(s.show_watch_state(show)),
            Self::Item(item @ (MediaItem::Movie(_) | MediaItem::Tv(_))) => {
                Some(s.item_watch_state(item))
            }
            Self::Item(_) => None,
        }
    }
}

pub(super) fn page(s: &DesktopState, width: f32) -> El {
    let page = col()
        .key("multiplex-detail")
        .role("region")
        .label(format!("Details for {}", s.active_title))
        .scroll(rune::ScrollSpec::default())
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .pb(space::XL);
    let Some(subject) = Subject::of(s) else {
        return page;
    };
    let card_w = width.min(MAX_W);
    let pad = space::XL + space::SM;
    let beside = card_w >= SIDE_BY_SIDE_W;
    let copy_w = card_w - pad * 2.0 - if beside { POSTER_W + pad } else { 0.0 };
    page.child(
        el().w_full().center().child(
            el().key("detail-card")
                .w(card_w)
                .radius(space::LG)
                .clip_rounded(space::LG)
                .fill(c(p().surface1))
                .border(space::LINE, a(p().text_primary, veil::FAINT))
                .children(atmosphere(s, subject))
                .child(
                    if beside { row() } else { col() }
                        .w_full()
                        .padding(pad)
                        .gap(pad)
                        .items_start()
                        .child(poster(s, subject))
                        .child(copy(s, subject, copy_w)),
                ),
        ),
    )
}

/// The title's own artwork, blurred far enough back that text over it always reads.
fn atmosphere(s: &DesktopState, subject: Subject<'_>) -> Vec<El> {
    let key = subject.key();
    let Some(pixels) = s
        .art
        .loaded(key, ArtSlot::Backdrop)
        .or_else(|| s.art.loaded(key, ArtSlot::Tile))
    else {
        return vec![];
    };
    let full = || el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0));
    vec![
        full()
            .key("detail-backdrop")
            .pixels_fit(&pixels, SurfaceFit::Fill)
            .blur(space::XL)
            .opacity(veil::TRACK),
        full().linear_gradient(
            FRAC_PI_2,
            [
                (0.0, a(p().surface1, veil::SCRIM)),
                (1.0, a(p().surface1, veil::GLASS)),
            ],
        ),
    ]
}

fn poster(s: &DesktopState, subject: Subject<'_>) -> El {
    let (art, progress, left) = match subject {
        Subject::Show(show) => (show_art(s, show), 0, None),
        Subject::Item(item) => (
            item_art(s, item),
            if item.media_kind() == MediaKind::LiveTv {
                0
            } else {
                media_item_progress_pct(item)
            },
            time_left(item),
        ),
    };
    let kind = match subject {
        Subject::Show(_) => MediaKind::Tv,
        Subject::Item(item) => item.media_kind(),
    };
    let aspect = crate::artwork::Artwork::tile_aspect(kind);
    let h = POSTER_W * aspect.h as f32 / aspect.w as f32;
    let label = match art {
        Art::Image(_) => format!("{} poster", subject.title()),
        Art::Missing(_) => format!("{} has no poster", subject.title()),
    };
    let mut image = art_box(&art, POSTER_W, h)
        .key("detail-poster")
        .role("img")
        .label(label);
    if progress > 0 {
        image = image.child(progress_bar(
            progress,
            el().pin(Some(space::SM), None, Some(space::SM), Some(space::SM))
                .fill(a(ART.canvas, veil::GLASS)),
            ART.accent,
        ));
    }
    col()
        .w(POSTER_W)
        .gap(space::SM)
        .child(card_shadow(image.child(tile_edge())))
        .children(left.map(|left| {
            el().w_full()
                .py(space::SM)
                .center()
                .radius(tokens::tile_radius())
                .fill(c(p().surface2))
                .child(
                    text(left)
                        .font(font(TypeRole::Caption, 200.0))
                        .color(c(p().text_primary)),
                )
        }))
}

fn badge(label: &str, filled: bool) -> El {
    el().px(space::SM)
        .py(space::XS / 2.0)
        .radius(space::XS + space::XS / 2.0)
        .fill(a(p().surface3, if filled { 1.0 } else { 0.0 }))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(
            text(label.to_owned())
                .font(font(TypeRole::Overline, 200.0))
                .color(c(p().text_primary))
                .truncate(),
        )
}

fn copy(s: &DesktopState, subject: Subject<'_>, width: f32) -> El {
    let title_style = font(TypeRole::Display, 300.0);
    let shelf = s
        .shelves
        .get(s.selection.0)
        .filter(|shelf| shelf.shelf_id != "recent");
    let facts = subject.facts();
    let line = |line: String, role| {
        text(line)
            .wrap()
            .font(font(role, 0.0))
            .color(c(p().text_secondary))
    };
    let mut copy = col()
        .w(width)
        .gap(space::SM)
        .child(
            row()
                .flex_wrap()
                .gap(space::SM)
                .child(badge(subject.kind_label(), true))
                .children(shelf.map(|shelf| badge(&shelf.title, false)))
                .children(s.server_name.as_deref().map(|name| badge(name, false))),
        )
        .child(
            text(clamp_words(
                &subject.title(),
                title_style,
                width,
                TITLE_LINES,
            ))
            .key("detail-title")
            .role("heading")
            .label(subject.title())
            .wrap()
            .max_lines(TITLE_LINES)
            .font(title_style)
            .color(c(p().text_primary)),
        )
        .children(
            subject
                .secondary(s)
                .map(|secondary| line(secondary, TypeRole::Body)),
        );
    if !facts.is_empty() {
        copy = copy.child(line(facts, TypeRole::Caption).key("detail-facts"));
    }
    copy.child(actions(s, subject))
        .children(subject.summary(s).map(|summary| {
            line(summary, TypeRole::Caption)
                .key("detail-synopsis")
                .max_w(SUMMARY_W)
                .mt(space::SM)
        }))
}

fn actions(s: &DesktopState, subject: Subject<'_>) -> El {
    let mut actions = row()
        .key("detail-actions")
        .role("group")
        .label("Actions")
        .w_full()
        .flex_wrap()
        .items_center()
        .gap(space::SM)
        .pt(space::SM);
    let (label, glyph, lists_episodes) = match subject {
        Subject::Show(show) => match s.resume_episode(show) {
            Some(MediaItem::Tv(ep)) => (
                format!("Resume {}", episode_code(ep.season_index, ep.episode_index)),
                &ICON_PLAY,
                false,
            ),
            _ => ("Episodes".into(), &ICON_TV, true),
        },
        Subject::Item(item) if resume_ms(item) > 0 => ("Resume".into(), &ICON_PLAY, false),
        Subject::Item(MediaItem::Photo(_)) => ("Open photo".into(), &ICON_PLAY, false),
        Subject::Item(_) => ("Play".into(), &ICON_PLAY, false),
    };
    actions = actions.child(ringed(
        button(
            "detail-play",
            label,
            Some(glyph),
            Tone::Primary,
            DesktopState::play_selected,
        ),
        s.focus_visible,
    ));
    let video = matches!(
        subject,
        Subject::Item(MediaItem::Movie(_) | MediaItem::Tv(_))
    );
    if video {
        let together = button(
            "detail-together",
            "Watch Together",
            Some(&ICON_USERS),
            Tone::Secondary,
            DesktopState::watch_together,
        );
        actions = actions
            .child(if s.is_creating_room() {
                busy(together)
            } else {
                together
            })
            .child(button(
                "download",
                "Download",
                Some(&ICON_DOWNLOAD),
                Tone::Secondary,
                |s| {
                    if let Some(item) = s.featured_item() {
                        s.send(Command::Download(Box::new(item.clone())));
                    }
                },
            ));
    }
    let in_series = match subject {
        Subject::Show(_) => !lists_episodes,
        Subject::Item(MediaItem::Tv(ep)) => !ep.series_rating_key.is_empty(),
        Subject::Item(_) => false,
    };
    if in_series {
        actions = actions.child(button(
            "episodes",
            "Episodes",
            Some(&ICON_TV),
            Tone::Secondary,
            DesktopState::open_episodes,
        ));
    }
    if !more_rows(s, subject).is_empty() {
        actions = actions.child(
            icon_button(
                "detail-more",
                format!("More options for {}", subject.title()),
                &ICON_MORE_HORIZONTAL,
                |s| s.panel = Panel::TitleActions,
            )
            .size(BUTTON_H, BUTTON_H)
            .fill(c(p().surface2))
            .border(space::LINE, a(p().text_primary, veil::SOFT))
            .radius(PILL),
        );
    }
    actions
}

/// Less common actions for the open title. Each closes the menu.
fn more_rows(s: &DesktopState, subject: Subject<'_>) -> Vec<El> {
    let row =
        |key: &'static str, glyph, label: &'static str, press: Box<dyn Fn(&mut DesktopState)>| {
            menu_row(key, Lead::Icon(glyph), label, move |s| {
                s.panel = Panel::Closed;
                press(s);
            })
        };
    let mut rows = vec![];
    if let Subject::Item(item) = subject
        && let Some(kind) = PlaylistType::for_item(item)
    {
        let key = item.key().to_owned();
        rows.push(row(
            "add-playlist",
            &ICON_LIST,
            "Add to Playlist",
            Box::new(move |s| s.library_command(LibraryCommand::ChoosePlaylist(key.clone(), kind))),
        ));
    }
    if let Some(key) = s.discover_key() {
        let listed = s.watchlist.iter().any(|entry| entry.rating_key == key);
        let key = key.to_owned();
        rows.push(row(
            "toggle-watchlist",
            if listed {
                &ICON_BOOKMARK_CHECK
            } else {
                &ICON_BOOKMARK
            },
            if listed {
                "In Watchlist"
            } else {
                "Add to Watchlist"
            },
            Box::new(move |s| {
                s.library_command(LibraryCommand::SetWatchlist(key.clone(), !listed));
            }),
        ));
    }
    if let Some(state) = subject.watch_state(s) {
        let mark = |watched: bool| -> Box<dyn Fn(&mut DesktopState)> {
            let key = subject.key().to_owned();
            Box::new(move |s| s.send(Command::Watched(key.clone(), watched)))
        };
        if state.can_mark_watched() {
            rows.push(row("mark-watched", &ICON_CHECK, "Mark Watched", mark(true)));
        }
        if state.can_mark_unwatched() {
            rows.push(row(
                "mark-unwatched",
                &ICON_EYE_OFF,
                "Mark Unwatched",
                mark(false),
            ));
        }
    }
    if let Subject::Item(item) = subject
        && s.in_continue_watching(item)
    {
        let key = item.key().to_owned();
        rows.push(row(
            "remove-recent",
            &ICON_TRASH,
            "Remove from Continue Watching",
            Box::new(move |s| s.library_command(LibraryCommand::RemoveRecent(key.clone()))),
        ));
    }
    rows
}

/// Overflow menu under the More button. Attached at the root, so no scroll area clips it.
pub(super) fn more_menu(s: &DesktopState) -> Option<El> {
    let rows = more_rows(s, Subject::of(s)?);
    Some(
        col()
            .key("title-actions")
            .role("menu")
            .label("More options")
            .modal(true, |s: &mut DesktopState| s.panel = Panel::Closed)
            .anchored("detail-more", Side::Bottom, Align::Start, space::SM)
            .w(space::XL * 12.0)
            .padding(space::XS + space::XS / 2.0)
            .radius(space::MD)
            .fill(c(p().surface1))
            .border(space::LINE, a(p().text_primary, veil::RAISED))
            .shadow(space::SM, space::XL, shade(veil::GLASS))
            .children(rows),
    )
}
