//! The search palette, over whatever is on screen.
use mpx_tokens::TypeRole;
use rune::{El, Icon, Key, Tx, col, el, icon, row, text, text_input};

use super::{
    a, blank, browse, c,
    controls::{Art, art_box, floating, icon_button},
    font,
    icons::*,
    kind_icon, pulsing, rows_past_window, spinner,
};
use crate::{
    artwork::{ArtSlot, ArtSource},
    metadata::{Kind, Metadata},
    state::{Action, DesktopState, Found, Group, Hit, Palette, Row},
    themes::Scheme,
    tokens::{self, palette as p, space, veil},
};

const FIELD: &str = "search-input";
const WIDTH: f32 = space::XL * 24.0;
const TOP: f32 = space::XL * 3.75;
const ROW_H: f32 = space::XL + space::MD;
const HIT_H: f32 = space::XL * 2.0 + space::XS;
const LIST_H: f32 = space::XL * 20.0;

pub(super) fn palette(s: &DesktopState, palette: &Palette) -> El {
    let rows = palette.rows();
    let selected = rows.get(palette.cursor).copied();
    let mut index = 0;
    let mut place = |row: Row, body: El| {
        let i = index;
        index += 1;
        let on = selected == Some(row);
        body.key(format!("search-row-{i}"))
            .role("option")
            .a11y_selected(on)
            .on_press(move |s: &mut DesktopState| s.choose_row(row))
            .on_pointer_move(move |s: &mut DesktopState, _| {
                if let Some(palette) = s.search_palette_mut() {
                    palette.cursor = i;
                }
            })
            .w_full()
            .items_center()
            .gap(space::MD)
            .px(space::SM)
            .radius(tokens::tile_radius())
            .fill(a(p().surface3, if on { 1.0 } else { 0.0 }))
    };
    let mut list = col()
        .key("search-results")
        .role("listbox")
        .label("Media and actions")
        .w_full()
        .max_h(LIST_H)
        .scroll(rune::ScrollSpec::default())
        .px(space::SM)
        .pb(space::SM);
    let recent = palette.recent_shown();
    if recent > 0 {
        list = list.child(recent_heading());
    }
    for (i, words) in palette.recent.iter().enumerate().take(recent) {
        // Typing goes on in the field.
        let row = place(Row::Recent(i), recent_row(i, words))
            .chain_on_press(|_: &mut DesktopState, tx: &mut Tx| tx.focus(FIELD, false));
        list = list.child(row);
    }
    let actions = palette.actions();
    if !actions.is_empty() {
        list = list.child(group_label("Actions"));
    }
    for action in actions {
        list = list.child(place(Row::Action(action), action_row(s, action)));
    }
    for group in Group::ALL {
        let hits = palette.group(group);
        if !hits.is_empty() {
            list = list.child(group_label(group.label()));
        }
        for i in hits {
            list = list.child(place(Row::Hit(i), hit_row(s, &palette.hits[i])));
        }
    }
    let input = text_input(&palette.edit, font(TypeRole::Caption, 0.0))
        .key(FIELD)
        .label("Search media and actions")
        .single_line()
        .autofocus()
        .placeholder("Search", c(p().text_secondary))
        .color(c(p().text_primary))
        .grow(1.0)
        .min_w(0.0)
        .on_edit_opt(|s: &mut DesktopState| s.search_palette_mut().map(|palette| &mut palette.edit))
        .on_input_change(|s: &mut DesktopState, _: &mut Tx| s.search_changed())
        // The field keeps focus while the arrows move through the results.
        .on_key_preview(|s: &mut DesktopState, ev, tx| {
            match ev.key {
                Key::Up | Key::Down => {
                    if let Some(palette) = s.search_palette_mut() {
                        palette.step(ev.key == Key::Down);
                        tx.scroll_into_view(format!("search-row-{}", palette.cursor));
                    }
                }
                Key::Enter => s.choose_cursor(),
                _ => return false,
            }
            true
        });
    let card = floating(
        col()
            .key("search-palette")
            .role("dialog")
            .label("Search and actions")
            .modal(true, DesktopState::dismiss_panel)
            .w(WIDTH)
            .clip_rounded(tokens::sheet_radius()),
        tokens::sheet_radius(),
    )
    .child(
        row()
            .w_full()
            .h(space::XL * 2.0)
            .items_center()
            .gap(space::SM)
            .px(space::LG + space::XS / 2.0)
            .child(icon(&ICON_SEARCH, space::LG).color(c(p().text_secondary)))
            .child(input),
    )
    .child(list)
    .children(status(s, palette, rows.is_empty()))
    .child(footer());
    row()
        .pin(Some(0.0), Some(TOP), Some(0.0), None)
        .justify_center()
        .child(card)
}

fn group_label(label: &str) -> El {
    text(label.to_owned())
        .role("heading")
        .px(space::SM)
        .pt(space::MD)
        .pb(space::SM)
        .font(font(TypeRole::Overline, 100.0))
        .color(c(p().text_secondary))
}

/// Has a button take searches off the list, and typing go on in the field after that.
fn forgets(button: El, index: Option<usize>) -> El {
    let forget = move |s: &mut DesktopState, tx: &mut Tx| {
        s.forget_search(index);
        tx.focus(FIELD, false);
    };
    button
        .on_press(forget)
        // Enter would otherwise open the row that is selected.
        .on_key_preview(move |s: &mut DesktopState, ev, tx| {
            let is_enter = ev.key == Key::Enter;
            if is_enter {
                forget(s, tx);
            }
            is_enter
        })
}

/// Heads the last searches, with a way to forget them all.
fn recent_heading() -> El {
    let clear = row()
        .key("search-clear-recent")
        .role("button")
        .label("Clear recent searches")
        .focusable(true)
        .hover_group()
        .px(space::SM)
        .pt(space::MD)
        .pb(space::SM)
        .child(
            text("Clear")
                .font(font(TypeRole::Overline, 100.0))
                .color(c(p().text_secondary))
                .group_color(c(p().text_primary)),
        );
    row()
        .w_full()
        .items_center()
        .justify_between()
        .child(group_label("Recent"))
        .child(forgets(clear, None))
}

fn recent_row(index: usize, words: &str) -> El {
    let forget = icon_button(
        format!("search-forget-{index}"),
        format!("Remove {words} from recent searches"),
        &ICON_CLOSE,
        |_| {},
    );
    let forget = forgets(forget, Some(index));
    let size = space::XL + space::XS;
    row()
        .label(format!("Search for {words}"))
        .h(ROW_H)
        .child(icon(&ICON_CLOCK, space::LG).color(c(p().text_secondary)))
        .child(
            text(words.to_owned())
                .grow(1.0)
                .min_w(0.0)
                .font(font(TypeRole::Caption, 0.0))
                .color(c(p().text_primary))
                .truncate(),
        )
        // As far from the end of the row as from its top.
        .child(forget.size(size, size).mr((ROW_H - size) / 2.0 - space::SM))
}

fn action_row(s: &DesktopState, action: Action) -> El {
    let glyph: &'static Icon = match action {
        Action::Home => &ICON_HOME,
        Action::Watchlist => &ICON_BOOKMARK,
        Action::Appearance | Action::Playback => &ICON_SETTINGS,
        Action::Scheme(Scheme::Light) => &ICON_SUN,
        Action::Scheme(Scheme::Dark) => &ICON_MOON,
        Action::Scheme(Scheme::System) => &ICON_MONITOR,
    };
    let current = matches!(action, Action::Scheme(scheme) if scheme == s.prefs.scheme);
    row()
        .label(action.label())
        .h(ROW_H)
        .child(icon(glyph, space::LG).color(c(p().text_secondary)))
        .child(
            text(action.label())
                .grow(1.0)
                .font(font(TypeRole::Caption, 0.0))
                .color(c(p().text_primary)),
        )
        .children(current.then(|| {
            icon(&ICON_CHECK, space::LG)
                .role("img")
                .label("Current mode")
                .color(c(p().text_secondary))
        }))
}

/// Series or artist, episode code, year and type.
fn describe(item: &Metadata) -> String {
    let kind = item.kind();
    let parent = match kind {
        Kind::Episode => item.grandparent_title.clone(),
        Kind::Track | Kind::Album => item
            .grandparent_title
            .clone()
            .or_else(|| item.parent_title.clone()),
        _ => None,
    };
    [
        parent,
        item.episode_code(),
        item.year.map(|year| year.to_string()),
        Some(kind.label().to_owned()),
    ]
    .into_iter()
    .flatten()
    .collect::<Vec<_>>()
    .join(" · ")
}

fn hit_row(s: &DesktopState, hit: &Hit) -> El {
    let size = space::XL + space::SM;
    let (title, detail, art) = match &hit.what {
        Found::Title(item) => {
            let (key, path) = item.poster();
            let kind = item.kind().media();
            let art = match path {
                Some(path) => browse::wanted(
                    s,
                    &format!("{}:{key}", hit.machine),
                    kind,
                    ArtSlot::Tile,
                    path,
                    ArtSource::Machine(hit.machine.clone()),
                ),
                None => Art::Missing(kind_icon(kind)),
            };
            (
                item.title.as_str(),
                describe(item),
                art_box(&art, size, size),
            )
        }
        Found::Person(person) => (
            person.name.as_str(),
            person.libraries.join(" · "),
            // A selected row has the fill of a face without a picture.
            browse::face(s, &person.name, person.thumb.as_deref(), size)
                .border(space::LINE, a(p().text_primary, veil::RAISED)),
        ),
    };
    row()
        .label(format!("{title}, {detail}, on {}", hit.server))
        .h(HIT_H)
        .child(art)
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .child(
                    text(title.to_owned())
                        .font(font(TypeRole::Caption, 100.0))
                        .color(c(p().text_primary))
                        .truncate(),
                )
                .child(small(detail)),
        )
        .child(small(hit.server.clone()).max_w(space::XL * 6.0))
}

fn small(line: String) -> El {
    text(line)
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_secondary))
        .truncate()
}

/// Where results will be once the server that is away is back.
fn waiting(s: &DesktopState) -> El {
    let goes_on = s.unreached().map_or_else(String::new, |gone| {
        format!("The search goes on once {} is back.", gone.server_name())
    });
    let rows = (0..rows_past_window(HIT_H + space::SM))
        .map(|_| blank(el().w_full().h(HIT_H).radius(tokens::tile_radius())));
    col()
        .key("search-waiting")
        .role("status")
        .label(goes_on.clone())
        .w_full()
        .max_h(LIST_H)
        .gap(space::SM)
        .px(space::LG)
        .child(small(goes_on))
        .child(
            el().w_full()
                .min_h(0.0)
                .shrink()
                .clip_rounded(0.0)
                .child(pulsing(s, col().w_full().gap(space::SM).children(rows))),
        )
}

fn status(s: &DesktopState, palette: &Palette, nothing: bool) -> Option<El> {
    let is_away = s.reaching().is_some_and(|reaching| reaching.has_card());
    if palette.searching && is_away {
        return Some(waiting(s));
    }
    if palette.searching {
        return Some(
            el().w_full()
                .py(space::MD)
                .center()
                .role("status")
                .label("Searching every server")
                .child(spinner(space::LG).color(c(p().text_secondary))),
        );
    }
    if palette.query().is_empty() {
        return None;
    }
    if palette.failed && s.awaited_server().is_some() {
        return Some(waiting(s));
    }
    let line = if palette.failed {
        "Your servers did not answer, so nothing was searched. Check your connection, then try again."
            .to_owned()
    } else if nothing {
        format!("No results for “{}”", palette.query())
    } else {
        return None;
    };
    Some(
        text(line)
            .key("search-status")
            .role("status")
            .w_full()
            .wrap()
            .align(rune::Align::Center)
            .px(space::LG)
            .py(space::XL)
            .font(font(TypeRole::Caption, 0.0))
            .color(c(p().text_secondary)),
    )
}

fn footer() -> El {
    let cap = |body: El| {
        el().min_w(space::LG + space::XS)
            .h(space::LG + space::XS)
            .px(space::XS)
            .center()
            .radius(space::XS)
            .fill(c(p().surface3))
            .child(body)
    };
    let arrow = |glyph| cap(icon(glyph, space::MD).color(c(p().text_primary)));
    let word = |word: &'static str, ink| {
        text(word)
            .font(font(TypeRole::Overline, 100.0))
            .color(c(ink))
    };
    let named = |name| cap(word(name, p().text_primary));
    let hint = |caps: Vec<El>, label| {
        row()
            .items_center()
            .gap(space::SM - space::XS / 2.0)
            .children(caps)
            .child(word(label, p().text_secondary))
    };
    row()
        .w_full()
        .h(space::XL + space::LG)
        .items_center()
        .gap(space::MD)
        .px(space::LG)
        .fill(a(p().surface3, veil::GLASS / 2.0))
        .child(hint(
            vec![arrow(&ICON_ARROW_UP), arrow(&ICON_ARROW_DOWN)],
            "Navigate",
        ))
        .child(hint(vec![named("Enter")], "Select"))
        .child(hint(vec![named("Esc")], "Close"))
}
