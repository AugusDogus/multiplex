//! Menus: what can be done with a title, the library's type, filter and sort, the account, and
//! the player's settings.
use mpx_core_rs::LibraryFilter;
use mpx_protocol::MediaItem;
use mpx_tokens::TypeRole;
use rune::{Align, El, Side, Tx, col, el, icon, row, text};

use super::{
    a, c,
    controls::{
        BUTTON_H, MENU_ROW_H, Tone, button, enabled, floating, icon_button, menu, menu_choice,
        menu_item, menu_label, menu_removal, menu_row, separator, sized_menu, switch,
    },
    detail, episode_code, font,
    icons::*,
    library, lobby, note,
    player::POSITION,
    sidebar::{AVATAR, portrait},
    spinner,
};
use crate::{
    in_window::Setting,
    live::{Command, LibraryCommand, QueueEnd},
    metadata::{Kind, Metadata},
    net::PinnedSource,
    playback_defaults::PlaybackSetting,
    prefs::CaptionSize,
    quality::{Quality, Speed},
    state::{AccountPane, DesktopState, Menu, Panel, PlayerPane, SettingsPage},
    tokens::{self, palette as p, space, veil},
};

const PLAYER_MENU_W: f32 = space::XL * 12.0;
const QUEUE_MENU_W: f32 = space::XL * 18.0;
const ROOM_MENU_W: f32 = space::XL * 14.0;
const USER_MENU_W: f32 = space::XL * 9.0 + space::SM;
/// Who is signed in, over the rows of the account menu.
const ACCOUNT_HEAD_H: f32 = AVATAR + space::SM * 2.0;
/// Rows a submenu shows before it scrolls.
const LIST_H: f32 = space::XL * 16.0;

pub(super) fn open_menu(s: &DesktopState, open: &Menu) -> Option<El> {
    Some(match open {
        Menu::Item { anchor, item } => item_menu(s, anchor, item),
        Menu::Library { anchor, source } => library_menu(s, anchor, source),
        Menu::User(pane) => user_menu(s, *pane),
        Menu::Type => type_menu(s),
        Menu::Filter(list) => filter_menu(s, list.as_deref())?,
        Menu::Sort => sort_menu(s)?,
        Menu::Playback(setting) => playback_menu(s, *setting),
        Menu::Player(pane) => player_menu(s, *pane),
        Menu::Room => room_menu(s),
    })
}

/// Everything that can be done with a title, wherever its menu was opened. An action that needs
/// the full item stays disabled until it arrives.
fn item_menu(s: &DesktopState, anchor: &str, listed: &Metadata) -> El {
    let view = s.item_view(&listed.rating_key);
    let item = view.map_or(listed, |view| &view.page.item);
    let kind = item.kind();
    let key = item.rating_key.clone();
    let video = matches!(
        kind,
        Kind::Movie | Kind::Show | Kind::Season | Kind::Episode
    );
    let target = s.play_target(&key).cloned();
    let action = |id: &str, glyph, label: &str, press: Box<dyn Fn(&mut DesktopState)>| {
        menu_item(format!("menu-{id}"), Some(glyph), label, press)
    };
    let mut rows = vec![];
    // The title's own page has buttons for this and for watched beside its menu.
    let on_page = anchor == "details-more";
    if !on_page && plays(kind) {
        let item = item.clone();
        rows.push(action(
            "play",
            &ICON_PLAY,
            "Play",
            Box::new(move |s| {
                s.panel = Panel::Closed;
                s.play_metadata(&item)
            }),
        ));
    }
    if video && !on_page {
        let room = item.clone();
        rows.push(action(
            "watch-together",
            &ICON_USERS,
            "Watch Together",
            Box::new(move |s| {
                s.panel = Panel::Closed;
                s.watch_together_later(&room)
            }),
        ));
    }
    // Without something like it playing there is no queue to join.
    if s.can_queue(item) {
        for (id, glyph, label, end) in [
            ("play-next", &ICON_LIST_START, "Play Next", QueueEnd::Next),
            (
                "add-to-queue",
                &ICON_LIST_END,
                "Add to Queue",
                QueueEnd::Last,
            ),
        ] {
            let key = key.clone();
            rows.push(action(
                id,
                glyph,
                label,
                Box::new(move |s| s.queue(&key, end)),
            ));
        }
    }
    if s.is_live() && kind != Kind::Playlist {
        let add = item.clone();
        rows.push(action(
            "add-to-playlist",
            &ICON_LIST_PLUS,
            "Add to Playlist",
            Box::new(move |s| s.add_to_playlist(&add)),
        ));
    }
    if let Some(discover) = s.discover_key(item) {
        let listed = s.is_on_watchlist(&discover);
        rows.push(action(
            "watchlist",
            if listed {
                &ICON_BOOKMARK_CHECK
            } else {
                &ICON_BOOKMARK
            },
            if listed {
                "Remove from Watchlist"
            } else {
                "Add to Watchlist"
            },
            Box::new(move |s| s.set_watchlist(discover.clone(), !listed)),
        ));
    }
    // One of the two: a title begun but not finished is still to be watched.
    if detail::is_markable(item) && !item.is_watched() && !on_page {
        let key = key.clone();
        rows.push(action(
            "mark-watched",
            &ICON_CHECK,
            "Mark Watched",
            Box::new(move |s| {
                s.panel = Panel::Closed;
                s.send(Command::Watched(key.clone(), true))
            }),
        ));
    }
    if detail::is_markable(item) && (item.is_watched() || (on_page && item.progress() > 0)) {
        let key = key.clone();
        rows.push(action(
            "mark-unwatched",
            &ICON_EYE_OFF,
            "Mark Unwatched",
            Box::new(move |s| {
                s.panel = Panel::Closed;
                s.send(Command::Watched(key.clone(), false))
            }),
        ));
    }
    if matches!(kind, Kind::Movie | Kind::Episode) {
        let saved = s.downloads.rows.iter().any(|row| row.key == key);
        let ready = target.is_some() && !saved && s.downloads.transfer.is_none();
        rows.push(enabled(
            action(
                "download",
                &ICON_DOWNLOAD,
                if saved { "Downloaded" } else { "Download" },
                Box::new(move |s| {
                    s.panel = Panel::Closed;
                    if let Some(item) = &target {
                        s.send(Command::Download(Box::new(item.clone())));
                    }
                }),
            ),
            ready,
        ));
    }
    let about = rows.len();
    if !on_page {
        let item = item.clone();
        rows.push(action(
            "details",
            &ICON_INFO,
            "Details",
            Box::new(move |s| {
                s.panel = Panel::Closed;
                s.open_metadata(&item)
            }),
        ));
    }
    // An episode leads to what it is part of, unless that is the page it is on.
    for (id, glyph, label, kind, parent) in [
        ("show", &ICON_TV, "Go to Show", Kind::Show, item.series()),
        (
            "season",
            &ICON_LAYERS,
            "Go to Season",
            Kind::Season,
            item.season(),
        ),
    ] {
        let parent = parent.filter(|(key, _)| !s.is_open_title(key));
        rows.extend(parent.map(|(key, title)| {
            let (key, title) = (key.to_owned(), title.to_owned());
            action(
                id,
                glyph,
                label,
                Box::new(move |s| s.open_parent(&key, kind, &title)),
            )
        }));
    }
    // What holds other titles has no file to tell of.
    if plays_itself(kind) {
        let info = key.clone();
        rows.push(action(
            "get-info",
            &ICON_FILE,
            "Get Info",
            Box::new(move |s| s.show_info(info.clone())),
        ));
    }
    if about > 0 && about < rows.len() {
        rows.insert(about, separator());
    }
    if s.in_continue_watching(item) {
        rows.push(separator());
        rows.push(menu_removal(
            "menu-remove-recent",
            &ICON_TRASH,
            "Remove from Continue Watching",
            move |s| {
                s.panel = Panel::Closed;
                s.library_command(LibraryCommand::RemoveRecent(key.clone()))
            },
        ));
    }
    menu(
        anchor,
        Side::Bottom,
        Align::End,
        &format!("Actions for {}", listed.title),
        rows,
    )
}

/// What a tile can start, as on Web.
pub(super) const fn plays(kind: Kind) -> bool {
    matches!(
        kind,
        Kind::Movie
            | Kind::Show
            | Kind::Season
            | Kind::Episode
            | Kind::Clip
            | Kind::Album
            | Kind::Track
    )
}

/// Whether a title is a file of its own, and not a list of others.
const fn plays_itself(kind: Kind) -> bool {
    matches!(
        kind,
        Kind::Movie | Kind::Episode | Kind::Clip | Kind::Track | Kind::Photo
    )
}

fn library_menu(s: &DesktopState, anchor: &str, source: &std::sync::Arc<PinnedSource>) -> El {
    let pinned = s.is_pinned(source);
    let (glyph, label) = if pinned {
        (&ICON_UNPIN, "Unpin")
    } else {
        (&ICON_PIN, "Pin")
    };
    let toggled = source.clone();
    // Beside its row, so it never covers the one below.
    menu(
        anchor,
        Side::Right,
        Align::Start,
        &format!("{} options", source.title),
        vec![menu_item("menu-pin", Some(glyph), label, move |s| {
            s.panel = Panel::Closed;
            s.toggle_pin(&toggled)
        })],
    )
}

/// Who is signed in, and what can be changed about that.
fn user_menu(s: &DesktopState, pane: AccountPane) -> El {
    let (back, rows) = match pane {
        AccountPane::Root => (None, account_rows(s)),
        AccountPane::Profiles => (Some("Switch Profile"), profile_rows(s)),
        AccountPane::Servers => (Some("Server"), server_rows(s)),
    };
    let back = back.map(|title| {
        menu_item("account-back", Some(&ICON_ARROW_LEFT), title, |s| {
            s.open_account(AccountPane::Root)
        })
        .label(format!("Back from {title}"))
    });
    // As high as the account itself, whatever list is in it.
    let lists = [s.account_lists.0, s.account_lists.1];
    let links = lists.into_iter().filter(|is_there| *is_there).count() + 2;
    let height = ACCOUNT_HEAD_H + separator_h() * 2.0 + links as f32 * MENU_ROW_H + space::XS * 2.0;
    sized_menu(
        // Over the sidebar, not over what is on the page.
        "user-menu",
        Side::Top,
        Align::Start,
        "Account",
        Some((USER_MENU_W, Some(height))),
        back,
        rows,
    )
}

fn small(line: impl Into<String>) -> El {
    text(line.into())
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_secondary))
        .truncate()
}

fn account_rows(s: &DesktopState) -> Vec<El> {
    let mut rows = vec![];
    let waits = s.reaching().and_then(|reaching| reaching.user.as_deref());
    let account = s.account.as_ref();
    if let Some(name) = account.map(|account| account.name()).or(waits) {
        let thumb = account.and_then(|account| account.thumb.as_deref());
        let plan = account.and_then(|account| account.pass());
        rows.push(
            row()
                .w_full()
                .items_center()
                .gap(space::SM)
                .px(space::XS)
                .h(ACCOUNT_HEAD_H)
                .child(portrait(s, name, thumb, AVATAR))
                .child(
                    col()
                        .grow(1.0)
                        .min_w(0.0)
                        .child(
                            text(name.to_owned())
                                .font(font(TypeRole::Caption, 100.0))
                                .color(c(p().text_primary))
                                .truncate(),
                        )
                        .children(plan.map(|plan| small(plan).key("account-plan"))),
                ),
        );
        rows.push(separator());
    }
    let list = |key: &'static str, glyph, label: &'static str, value: String, pane| {
        menu_row(key, format!("{label}, {value}"), move |s| {
            s.open_account(pane)
        })
        .child(icon(glyph, space::LG).color(c(p().text_secondary)))
        .child(
            text(label)
                .shrink_by(0.0)
                .font(font(TypeRole::Caption, 0.0))
                .color(c(p().text_primary)),
        )
        .child(
            row()
                .grow(1.0)
                .min_w(0.0)
                .justify_end()
                .child(small(value).shrink().min_w(0.0)),
        )
        .child(icon(&ICON_CHEVRON_RIGHT, space::LG).color(c(p().text_tertiary)))
    };
    let profiles = s.profiles.len();
    let (has_profiles, has_servers) = s.account_lists;
    if has_profiles {
        rows.push(list(
            "menu-profiles",
            &ICON_USERS,
            "Switch Profile",
            format!("{profiles} profiles"),
            AccountPane::Profiles,
        ));
    }
    if has_servers {
        rows.push(list(
            "menu-servers",
            &ICON_MONITOR,
            "Server",
            s.server_name.clone().unwrap_or_default(),
            AccountPane::Servers,
        ));
    }
    rows.push(menu_item(
        "menu-settings",
        Some(&ICON_SETTINGS),
        "Settings",
        |s| s.open_settings(SettingsPage::default()),
    ));
    rows.push(separator());
    rows.push(menu_item(
        "menu-log-out",
        Some(&ICON_LOG_OUT),
        "Sign Out",
        |s| s.panel = Panel::SignOut,
    ));
    rows
}

fn profile_rows(s: &DesktopState) -> Vec<El> {
    let current = s.current_profile();
    let rows = s.profiles.iter().map(|profile| {
        let chosen = profile.clone();
        let is_current = current == Some(profile.uuid.as_str());
        let entry = menu_choice(
            format!("profile-{}", profile.uuid),
            is_current,
            profile.title.clone(),
            move |s| {
                if is_current {
                    s.panel = Panel::Closed;
                } else {
                    s.switch_profile(chosen.clone())
                }
            },
        );
        entry.children(profile.protected.then(|| {
            icon(&ICON_LOCK, space::MD)
                .role("img")
                .label("Needs a PIN")
                .color(c(p().text_tertiary))
        }))
    });
    rows.collect()
}

fn server_rows(s: &DesktopState) -> Vec<El> {
    let rows =
        s.servers.iter().enumerate().map(|(i, server)| {
            let is_current = s.active_server == Some(i);
            let words = col()
                .grow(1.0)
                .min_w(0.0)
                .child(menu_label(server.name.clone()))
                .children((!server.about.is_empty()).then(|| small(server.about.clone())));
            let press = move |s: &mut DesktopState| {
                s.panel = Panel::Closed;
                if !is_current {
                    s.send(Command::Switch(i));
                }
            };
            menu_row(
                format!("account-server-{i}"),
                format!("{}, {}", server.name, server.about),
                press,
            )
            .role("menuitemradio")
            .checked(is_current)
            .gap(space::XS)
            .py(space::XS)
            .child(el().size(space::LG, space::LG).children(
                is_current.then(|| icon(&ICON_CHECK, space::LG).color(c(p().text_primary))),
            ))
            .child(words)
        });
    rows.collect()
}

fn type_menu(s: &DesktopState) -> El {
    let active = s.library.query.as_ref().map(|query| query.number());
    let rows = s.library.meta.grids().map(|(kind, number)| {
        menu_choice(
            format!("type-{number}"),
            active == Some(number),
            kind.title.clone(),
            move |s| s.choose_type(number),
        )
    });
    menu(
        "library-type",
        Side::Bottom,
        Align::Start,
        "Type",
        rows.collect(),
    )
}

/// The switches and lists a library can be filtered by, with the open list beside its row.
fn filter_menu(s: &DesktopState, open: Option<&str>) -> Option<El> {
    let query = s.library.query.as_ref()?;
    let active = s.library.active_type()?;
    let submenu = |key: Option<String>| {
        move |s: &mut DesktopState, on: bool, _: &mut Tx| {
            if on {
                s.panel = Panel::Menu(Menu::Filter(key.clone()));
            }
        }
    };
    let mut rows = vec![
        menu_choice(
            "filter-all",
            !query.is_filtered(),
            "All",
            DesktopState::clear_filters,
        )
        .on_hover_change(submenu(None)),
    ];
    rows.extend(active.switches().map(|filter| {
        let key = filter.key.clone();
        let id = filter.filter.clone();
        menu_choice(
            format!("filter-{key}"),
            query.value(&filter.filter) == Some("1"),
            filter.title.clone(),
            move |s| s.toggle_filter(&id, "1"),
        )
        .on_hover_change(submenu(None))
    }));
    let lists: Vec<_> = active.lists().collect();
    if !lists.is_empty() {
        rows.push(separator());
    }
    // How far down the open list's row is, so its values start beside it.
    let mut offset = 0.0;
    let row_h = space::XL + space::XS;
    let mut values = None;
    for (i, filter) in lists.into_iter().enumerate() {
        let is_open = open == Some(&*filter.key);
        if is_open {
            offset = (rows.len() - 1) as f32 * row_h + separator_h();
            values = Some(filter_values(s, filter, query.value(&filter.filter)));
        }
        let key = filter.key.clone();
        let chosen = query.value(&filter.filter).is_some();
        let entry = menu_item(format!("filter-list-{i}"), None, filter.title.clone(), {
            let key = key.clone();
            move |s| s.panel = Panel::Menu(Menu::Filter(Some(key.clone())))
        })
        .children(chosen.then(|| icon(&ICON_CHECK, space::MD).color(c(p().text_primary))))
        .child(icon(&ICON_CHEVRON_RIGHT, space::LG).color(c(p().text_secondary)))
        .on_hover_change(submenu(Some(key)));
        rows.push(if is_open {
            entry.fill(a(p().text_primary, veil::SOFT))
        } else {
            entry
        });
    }
    let main = surface("Filter", rows).min_w(space::XL * 6.0);
    Some(
        row()
            .key("menu")
            .role("menu")
            .label("Filter")
            .modal(true, DesktopState::dismiss_panel)
            .anchored("library-filter", Side::Bottom, Align::Start, space::XS)
            .items_start()
            .gap(space::XS)
            .child(main)
            .children(values.map(|list| list.mt(offset))),
    )
}

/// Height of a menu separator with its margins.
const fn separator_h() -> f32 {
    space::LINE + space::XS * 2.0
}

fn surface(label: &str, rows: Vec<El>) -> El {
    floating(
        col()
            .role("group")
            .label(label.to_owned())
            .padding(space::XS),
        tokens::tile_radius(),
    )
    .children(rows)
}

fn filter_values(s: &DesktopState, filter: &LibraryFilter, chosen: Option<&str>) -> El {
    let rows = match s.library.values(filter) {
        None => vec![
            el().w_full()
                .h(space::XL * 2.0)
                .center()
                .role("status")
                .label(format!("Loading {}", filter.title))
                .child(spinner(space::LG).color(c(p().text_secondary))),
        ],
        Some([]) => vec![note("Nothing to choose").padding(space::SM)],
        Some(values) => values
            .iter()
            .enumerate()
            .map(|(i, value)| {
                let (id, key) = (filter.filter.clone(), value.key.clone());
                menu_choice(
                    format!("filter-value-{i}"),
                    chosen == Some(&*value.key),
                    value.title.clone(),
                    move |s| s.toggle_filter(&id, &key),
                )
            })
            .collect(),
    };
    surface(&filter.title, rows)
        .key("filter-values")
        .min_w(space::XL * 6.0)
        .max_h(LIST_H)
        .scroll(rune::ScrollSpec::default())
}

fn sort_menu(s: &DesktopState) -> Option<El> {
    let query = s.library.query.as_ref()?;
    let active = s.library.active_type()?;
    let rows = active.sorts.iter().enumerate().map(|(i, sort)| {
        let on = query.sorts_by(sort);
        let chosen = sort.clone();
        menu_item(format!("sort-{i}"), None, sort.title.clone(), move |s| {
            s.choose_sort(&chosen)
        })
        .role("menuitemradio")
        .checked(on)
        .children(on.then(|| {
            icon(library::direction_icon(query.direction()), space::LG).color(c(p().text_primary))
        }))
    });
    Some(menu(
        "library-sort",
        Side::Bottom,
        Align::Start,
        "Sort",
        rows.collect(),
    ))
}

/// The choices of one setting on the Playback page.
fn playback_menu(s: &DesktopState, setting: PlaybackSetting) -> El {
    let choices = setting.choices(&s.prefs.playback);
    let rows = choices.into_iter().enumerate().map(|(i, choice)| {
        let result = choice.result;
        menu_choice(
            format!("{}-{i}", setting.key()),
            choice.selected,
            choice.label,
            move |s| s.change_playback(|playback| *playback = result.clone()),
        )
    });
    menu(
        setting.key(),
        Side::Bottom,
        Align::End,
        setting.label(),
        rows.collect(),
    )
}

/// One line of the player's settings: its name, its value now, and a way into its choices.
fn setting(label: &str, value: String, pane: Option<PlayerPane>) -> El {
    let base = row()
        .w_full()
        .h(BUTTON_H)
        .items_center()
        .gap(space::MD)
        .px(space::MD)
        .radius(space::SM - space::XS / 2.0)
        .child(
            text(label.to_owned())
                .font(font(TypeRole::Caption, 0.0))
                .color(c(p().text_primary)),
        )
        .child(
            row().grow(1.0).min_w(0.0).justify_end().child(
                text(value.clone())
                    .shrink()
                    .min_w(0.0)
                    .font(font(TypeRole::Overline, 0.0))
                    .color(c(p().text_secondary))
                    .truncate(),
            ),
        );
    match pane {
        Some(pane) => base
            .key(format!(
                "setting-{}",
                label.to_lowercase().replace(' ', "-")
            ))
            .role("menuitem")
            .label(format!("{label}, {value}"))
            .focusable(true)
            .hover(a(p().text_primary, veil::SOFT))
            .on_press(move |s: &mut DesktopState| s.panel = Panel::Menu(Menu::Player(pane)))
            .child(icon(&ICON_CHEVRON_RIGHT, space::LG).color(c(p().text_secondary))),
        None => base,
    }
}

/// `Normal`, `0.5×`, `1.25×`.
pub(super) fn speed_label(rate: f64) -> String {
    if rate == 1.0 {
        return "Normal".into();
    }
    format!("{rate}×")
}

/// Audio or subtitle tracks as the player numbers them.
struct Track {
    id: u64,
    label: String,
    selected: bool,
    setting: Setting,
}

/// Tracks of one kind. Two with the same name are told apart by number.
fn tracks(s: &DesktopState, kind: u8) -> Vec<Track> {
    let mut seen = std::collections::HashMap::new();
    let mut embedded = 0;
    let streams = s.cinema.details.streams.iter();
    streams
        .filter(|stream| stream.stream_type == kind)
        .map(|stream| {
            let mut label = stream.label();
            let copies = seen.entry(label.clone()).or_insert(0);
            *copies += 1;
            if *copies > 1 {
                label.push_str(&format!(" #{copies}"));
            }
            let (selected, setting) = if kind == 3 && stream.key.is_some() {
                (
                    s.cinema.external == Some(stream.id),
                    Setting::External(stream.id),
                )
            } else {
                let index = embedded;
                embedded += 1;
                if kind == 2 {
                    (s.cinema.audio == index, Setting::Audio(index))
                } else {
                    (
                        s.cinema.subtitle == Some(index),
                        Setting::Subtitle(Some(index)),
                    )
                }
            };
            Track {
                id: stream.id,
                label,
                selected,
                setting,
            }
        })
        .collect()
}

/// What the selected subtitle costs, in the words every Multiplex app uses. The server draws image
/// subtitles into the video, and makes any sound but AAC stereo with it. HDR is not named: this
/// window shows none.
fn subtitle_loss(s: &DesktopState, audio: &[Track], subtitles: &[Track]) -> Option<El> {
    let selected = |tracks: &[Track]| {
        let id = tracks.iter().find(|track| track.selected)?.id;
        s.cinema.details.streams.iter().find(|s| s.id == id)
    };
    let is_drawn = selected(subtitles).is_some_and(|stream| stream.bitmap());
    let is_surround = selected(audio).is_some_and(|stream| {
        let channels = stream.channels.as_deref().and_then(|n| n.parse().ok());
        channels.unwrap_or(0_u32) > 2 && stream.codec.as_deref() != Some("aac")
    });
    let is_original = s.quality() == Quality::Original && !s.is_offline();
    (is_original && !s.cinema.converted && is_drawn && is_surround).then(|| {
        text("Your server draws these into the picture, so you lose surround sound.")
            .key("subtitle-loss")
            .wrap()
            .px(space::MD)
            .pb(space::SM)
            .font(font(TypeRole::Overline, 0.0))
            .color(c(p().text_secondary))
    })
}

fn quality_label(s: &DesktopState, quality: Quality) -> String {
    let media = s.cinema.details.item.as_ref();
    match media.and_then(|item| item.media.first()) {
        Some(media) if quality == Quality::Original => media.quality_label(),
        _ => quality.label().into(),
    }
}

/// The player's settings, each with its current value. A room's clock sets everyone's speed, and
/// a downloaded file has only its own quality.
fn player_menu(s: &DesktopState, pane: PlayerPane) -> El {
    let configure = |setting: Setting| {
        move |s: &mut DesktopState| {
            s.send(Command::Configure(setting));
            s.panel = Panel::Menu(Menu::Player(PlayerPane::Root));
        }
    };
    let rate = s.player.as_ref().map_or(1.0, |(_, tel)| tel.playback_rate);
    let chosen = |tracks: Vec<Track>, none: &str| {
        let on = tracks.into_iter().find(|track| track.selected);
        on.map_or_else(|| none.to_owned(), |track| track.label)
    };
    let (audio, subtitles) = (tracks(s, 2), tracks(s, 3));
    let loss = subtitle_loss(s, &audio, &subtitles);
    let rows = match pane {
        PlayerPane::Root => {
            let video = s.video_settings_available();
            let mut rows = vec![];
            if video {
                rows.push(setting(
                    "Quality",
                    quality_label(s, s.quality()),
                    (!s.is_offline()).then_some(PlayerPane::Quality),
                ));
            }
            if !s.in_room() {
                rows.push(setting(
                    "Playback Speed",
                    speed_label(rate),
                    Some(PlayerPane::Speed),
                ));
            }
            if video {
                let choices = audio.len() > 1;
                rows.push(setting(
                    "Audio Stream",
                    chosen(audio, "Default"),
                    choices.then_some(PlayerPane::Audio),
                ));
                rows.push(setting(
                    "Subtitles",
                    chosen(subtitles, "None"),
                    Some(PlayerPane::Subtitles),
                ));
                rows.extend(loss);
            }
            if !s.is_offline() {
                let on = s.prefs.auto_play;
                rows.push(separator());
                rows.push(
                    row()
                        .key("setting-auto-play")
                        .role("switch")
                        .label("Auto Play")
                        .checked(on)
                        .focusable(true)
                        .on_press(move |s: &mut DesktopState| s.set_auto_play(!on))
                        .w_full()
                        .h(BUTTON_H)
                        .items_center()
                        .px(space::MD)
                        .radius(space::SM - space::XS / 2.0)
                        .hover(a(p().text_primary, veil::SOFT))
                        .child(menu_label("Auto Play"))
                        .child(switch(on)),
                );
            }
            rows
        }
        PlayerPane::Queue => s.cinema.queue.iter().enumerate().map(queue_row).collect(),
        PlayerPane::Quality => Quality::ALL
            .into_iter()
            .map(|quality| {
                menu_choice(
                    format!("quality-{}", quality.id()),
                    s.quality() == quality,
                    quality_label(s, quality),
                    configure(Setting::Quality(quality)),
                )
            })
            .collect(),
        PlayerPane::Speed => Speed::RATES
            .into_iter()
            .filter_map(|choice| Some((choice, Speed::new(choice)?)))
            .map(|(choice, speed)| {
                menu_choice(
                    format!("speed-{choice}"),
                    rate == choice,
                    speed_label(choice),
                    configure(Setting::Speed(speed)),
                )
            })
            .collect(),
        PlayerPane::Audio => audio
            .into_iter()
            .map(|track| {
                menu_choice(
                    format!("stream-{}", track.id),
                    track.selected,
                    track.label,
                    configure(track.setting),
                )
            })
            .collect(),
        PlayerPane::Subtitles => {
            let none = menu_choice(
                "sub-off",
                !subtitles.iter().any(|track| track.selected),
                "None",
                configure(Setting::Subtitle(None)),
            );
            let tracks = subtitles.into_iter().map(|track| {
                menu_choice(
                    format!("stream-{}", track.id),
                    track.selected,
                    track.label,
                    configure(track.setting),
                )
            });
            let sizes = CaptionSize::ALL.into_iter().map(|size| {
                menu_choice(
                    format!("caption-{}", size.label().to_lowercase().replace(' ', "-")),
                    s.prefs.caption_size == size,
                    size.label(),
                    move |s| s.set_caption_size(size),
                )
            });
            let heading = text("Subtitle Size")
                .px(space::MD)
                .py(space::XS)
                .font(font(TypeRole::Overline, 0.0))
                .color(c(p().text_secondary));
            loss.into_iter()
                .chain([none])
                .chain(tracks)
                .chain([separator(), heading])
                .chain(sizes)
                .collect()
        }
    };
    let title = match pane {
        PlayerPane::Root | PlayerPane::Queue => None,
        PlayerPane::Quality => Some("Quality"),
        PlayerPane::Speed => Some("Playback Speed"),
        PlayerPane::Audio => Some("Audio Stream"),
        PlayerPane::Subtitles => Some("Subtitles"),
    };
    let back = title.map(|title| {
        menu_item("settings-back", Some(&ICON_CHEVRON_LEFT), title, |s| {
            s.panel = Panel::Menu(Menu::Player(PlayerPane::Root))
        })
        .label(format!("Back from {title}"))
        .h(BUTTON_H)
    });
    let (label, width) = match pane {
        PlayerPane::Queue => ("Up Next", QUEUE_MENU_W),
        _ => ("Playback settings", PLAYER_MENU_W),
    };
    sized_menu(
        POSITION,
        Side::Top,
        Align::End,
        label,
        Some((width, None)),
        back,
        rows,
    )
}

/// A queued title. Pressing it plays it; its button takes it out.
fn queue_row((place, item): (usize, &MediaItem)) -> El {
    let title = up_next_line(&Metadata::from(item));
    let (play, remove) = (item.key().to_owned(), item.key().to_owned());
    row()
        .w_full()
        .items_center()
        .child(
            menu_item(format!("queue-{place}"), None, title.clone(), move |s| {
                s.panel = Panel::Closed;
                s.send(Command::PlayQueued(place, play.clone()));
            })
            .grow(1.0)
            .min_w(0.0),
        )
        .child(icon_button(
            format!("unqueue-{place}"),
            format!("Remove {title} from the queue"),
            &ICON_CLOSE,
            move |s| s.send(Command::Unqueue(place, remove.clone())),
        ))
}

/// A title as Up Next and the queue name it: an episode by its show and number.
pub(super) fn up_next_line(next: &Metadata) -> String {
    match (next.kind(), next.parent_index.zip(next.index)) {
        (Kind::Episode, Some((season, episode))) => format!(
            "{} · {} · {}",
            next.heading(),
            episode_code(season, episode),
            next.title
        ),
        _ => next.title.clone(),
    }
}

/// Who is in the room, over the video.
fn room_menu(s: &DesktopState) -> El {
    let status = s.room.sync_status();
    let header = row()
        .w_full()
        .items_center()
        .gap(space::SM)
        .px(space::SM)
        .py(space::SM)
        .child(
            text("Watch Together")
                .grow(1.0)
                .font(font(TypeRole::Caption, 200.0))
                .color(c(p().text_primary)),
        )
        .child(
            text(status)
                .key("room-sync-status")
                .font(font(TypeRole::Overline, 200.0))
                .color(c(super::sync_color(status))),
        );
    let seats = (0..s.room.participants.len()).map(|i| lobby::seat(s, i).w_full());
    let host = s.room.is_host();
    let footer = row()
        .w_full()
        .gap(space::SM)
        .px(space::XS)
        .pt(space::SM)
        .pb(space::XS)
        .children(host.then(|| {
            button(
                "room-invite",
                "Invite",
                Some(&ICON_INVITE),
                Tone::Secondary,
                DesktopState::invite_friends,
            )
        }))
        .child(lobby::copy_link(s))
        .child(el().grow(1.0))
        .child(button(
            "room-leave",
            "Leave",
            Some(&ICON_LOG_OUT),
            Tone::Secondary,
            |s| {
                s.panel = Panel::Closed;
                s.send(Command::Leave)
            },
        ));
    sized_menu(
        POSITION,
        Side::Top,
        Align::End,
        "Watch Together",
        Some((ROOM_MENU_W, None)),
        None,
        std::iter::once(header)
            .chain(seats)
            .chain([footer])
            .collect(),
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn speeds_read_as_on_web() {
        let labels: Vec<_> = Speed::RATES.into_iter().map(speed_label).collect();
        assert_eq!(
            labels,
            ["0.5×", "0.75×", "Normal", "1.25×", "1.5×", "1.75×", "2×"]
        );
    }
}
