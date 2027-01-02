//! Dialogs over the page: inviting friends, playlists, Get Info, a profile's PIN and themes.
use std::collections::BTreeSet;

use mpx_tokens::TypeRole;
use rune::{El, FileDialogOptions, TextEdit, Tx, col, el, icon, row, text, text_input};

use super::{
    PILL, a, blank, browse, c,
    controls::{
        DIALOG_W, Dialog, Tone, art_box, badge, busy, button, dialog, enabled, field, separator,
    },
    downloads, font,
    icons::*,
    item_count, note, settings, skeleton, spinner,
};
use crate::{
    artwork::{ArtSlot, ArtSource, discover_key},
    catalog::{Playlist, WatchlistItem},
    live::LibraryCommand,
    metadata::{InfoRow, MediaFile, MediaVersion, Metadata, StreamInfo, tracks_line},
    net::{Profile, User},
    reach::{Picked, Reaching},
    state::{AddTheme, DesktopState, InviteTo, Load, Panel, ThemeSearch},
    themes::{Theme, open_vsx::Extension},
    tokens::{self, palette as p, space, veil},
};

const INFO_W: f32 = space::XL * 28.0;
const THEME_W: f32 = space::XL * 24.0;
const FRIEND_FACE: f32 = space::XL + space::MD;
/// Rows of a list in a dialog before it scrolls.
const LIST_H: f32 = space::XL * 12.0;
const INFO_COLUMNS: usize = 3;
/// A line that unfolds the tracks of one kind, and the box of the picture's track above it.
const INFO_FOLD_H: f32 = space::XL + space::LG + space::XS;
const INFO_TRACK_H: f32 = space::XL * 4.0;

/// The lists of tracks that are unfolded.
type Folds = BTreeSet<&'static str>;

pub(super) fn dialog_of(s: &DesktopState) -> Option<El> {
    Some(match &s.panel {
        Panel::Closed | Panel::Menu(_) | Panel::Search(_) => return None,
        Panel::Downloads => dialog(Dialog {
            label: "Downloads".into(),
            title: "Downloads".into(),
            description: None,
            width: downloads::DIALOG_W,
            body: vec![downloads::list(s, downloads::DIALOG_W - space::XL * 2.0)],
            footer: vec![],
        }),
        Panel::Servers => servers(s.unreached()?),
        Panel::Profiles => profiles(s),
        Panel::ProfilePin { profile, pin } => profile_pin(s, profile, pin),
        Panel::JoinRoom(edit) => join_room(edit),
        Panel::AddToPlaylist {
            key,
            title,
            name,
            lists,
            ..
        } => add_to_playlist(key, title, name, lists.as_deref()),
        Panel::ConfirmDelete(playlist) => confirm_delete(playlist),
        Panel::Watchlist(item) => watchlist(s, item),
        Panel::Friends {
            users,
            selected,
            to,
        } => friends(s, users.as_deref(), selected, to),
        Panel::Info(key, open) => info(s, key, open)?,
        Panel::SignOut => sign_out(s),
        Panel::AddTheme(state) => add_theme(state),
        Panel::RemoveTheme(theme) => remove_theme(theme),
    })
}

fn cancel() -> El {
    button(
        "dialog-cancel",
        "Cancel",
        None,
        Tone::Secondary,
        DesktopState::dismiss_panel,
    )
}

fn waiting(what: &str) -> El {
    el().w_full()
        .py(space::XL)
        .center()
        .role("status")
        .label(what.to_owned())
        .child(spinner(space::LG + space::XS).color(c(p().text_secondary)))
}

fn alert(message: &str) -> El {
    row()
        .role("alert")
        .label(message.to_owned())
        .w_full()
        .items_start()
        .gap(space::SM)
        .child(icon(&ICON_ALERT, space::LG).color(c(p().warning)))
        .child(note(message).shrink().min_w(0.0))
}

fn friends(
    s: &DesktopState,
    users: Option<&[User]>,
    selected: &BTreeSet<u64>,
    to: &InviteTo,
) -> El {
    let (title, description, empty) = match to {
        InviteTo::NewRoom(item) => (
            "Watch Together",
            format!(
                "Choose who can join the synchronized session for {}.",
                Metadata::from(&**item).heading()
            ),
            "No friends or accounts with library access yet.",
        ),
        InviteTo::OpenRoom => (
            "Invite friends",
            "Add more people to this Watch Together session.".into(),
            "Everyone you can invite is already in this session.",
        ),
    };
    let picked: Vec<User> = users
        .unwrap_or_default()
        .iter()
        .filter(|user| selected.contains(&user.id))
        .cloned()
        .collect();
    // One height with or without a selection, so choosing the first friend moves nothing.
    let summary = row()
        .key("friends-summary")
        .role("status")
        .w_full()
        .h(space::XL * 2.0)
        .items_center()
        .gap(space::MD)
        .px(space::MD)
        .radius(tokens::tile_radius())
        .fill(a(p().surface3, veil::GLASS / 1.5));
    let summary = if picked.is_empty() {
        summary.child(note("Select friends below to invite them."))
    } else {
        let count = match picked.len() {
            1 => "1 friend selected".to_owned(),
            n => format!("{n} friends selected"),
        };
        summary
            .child(browse::faces(s, &picked, 4))
            .child(strong(count).grow(1.0))
            .child(button(
                "friends-clear",
                "Clear",
                None,
                Tone::Quiet,
                DesktopState::clear_friends,
            ))
    };
    let list = match users {
        None => waiting("Loading friends"),
        Some([]) => note(empty).py(space::XL),
        Some(users) => col()
            .key("friends-list")
            .role("group")
            .label("Friends")
            .w_full()
            .max_h(LIST_H)
            .scroll(rune::ScrollSpec::default())
            .gap(space::XS)
            .children(
                users
                    .iter()
                    .map(|user| friend(s, user, selected.contains(&user.id))),
            ),
    };
    let confirm = match (to, picked.len()) {
        (InviteTo::NewRoom(_), _) => "Create room".to_owned(),
        (InviteTo::OpenRoom, 0) => "Invite".into(),
        (InviteTo::OpenRoom, n) => format!("Invite {n}"),
    };
    let send = button(
        "friends-confirm",
        confirm,
        None,
        Tone::Primary,
        DesktopState::invite_selected,
    )
    .min_w(space::XL * 5.0 + space::SM);
    let ready = matches!(to, InviteTo::NewRoom(_)) || !picked.is_empty();
    dialog(Dialog {
        label: title.into(),
        title: title.into(),
        description: Some(description),
        width: DIALOG_W,
        body: vec![summary, note("Plex friends"), list],
        footer: vec![
            cancel(),
            if s.is_creating_room() {
                busy(send)
            } else {
                enabled(send, ready)
            },
        ],
    })
}

fn strong(line: impl Into<String>) -> El {
    text(line.into())
        .font(font(TypeRole::Caption, 100.0))
        .color(c(p().text_primary))
        .truncate()
}

fn small(line: impl Into<String>) -> El {
    text(line.into())
        .font(font(TypeRole::Overline, 0.0))
        .color(c(p().text_secondary))
        .truncate()
}

fn friend(s: &DesktopState, user: &User, chosen: bool) -> El {
    let id = user.id;
    let name = user.name();
    let username = user.username.as_deref().filter(|other| *other != name);
    let mark = el()
        .size(space::LG + space::XS, space::LG + space::XS)
        .radius(PILL)
        .center();
    row()
        .key(format!("friend-{id}"))
        .role("checkbox")
        .label(name.to_owned())
        .checked(chosen)
        .focusable(true)
        .on_press(move |s: &mut DesktopState| s.toggle_friend(id))
        .w_full()
        .items_center()
        .gap(space::MD)
        .px(space::SM + space::LINE * 2.0)
        .py(space::SM)
        .radius(tokens::tile_radius())
        .fill(a(p().surface3, if chosen { 1.0 } else { 0.0 }))
        .hover_fill(c(p().surface3))
        .child(browse::face(s, name, user.thumb.as_deref(), FRIEND_FACE))
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .child(strong(name))
                .children(username.map(small)),
        )
        .child(if chosen {
            mark.fill(c(p().accent))
                .child(icon(&ICON_CHECK, space::MD).color(c(p().on_accent)))
        } else {
            mark.border(space::LINE, a(p().text_secondary, veil::GLASS))
        })
}

fn add_to_playlist(key: &str, title: &str, name: &TextEdit, lists: Option<&[Playlist]>) -> El {
    let create = row()
        .w_full()
        .gap(space::SM)
        .child(
            field(
                "playlist-name",
                "New playlist name",
                name,
                "New playlist name",
            )
            .autofocus()
            .on_edit_opt(|s: &mut DesktopState| match &mut s.panel {
                Panel::AddToPlaylist { name, .. } => Some(name),
                _ => None,
            })
            .on_submit(|s: &mut DesktopState, _: &mut Tx| s.create_playlist()),
        )
        .child(enabled(
            button(
                "playlist-create",
                "Create",
                Some(&ICON_PLUS),
                Tone::Primary,
                DesktopState::create_playlist,
            ),
            !name.text.trim().is_empty(),
        ));
    let body = match lists {
        None => waiting("Loading playlists"),
        Some([]) => note("No playlists yet. Name one above to create it."),
        Some(lists) => col()
            .key("playlist-choices")
            .w_full()
            .max_h(LIST_H)
            .scroll(rune::ScrollSpec::default())
            .children(lists.iter().filter(|list| !list.smart).map(|list| {
                let (item, playlist) = (key.to_owned(), list.rating_key.clone());
                row()
                    .key(format!("add-to-{}", list.rating_key))
                    .role("button")
                    .label(format!("Add to {}", list.title))
                    .focusable(true)
                    .on_press(move |s: &mut DesktopState| {
                        s.panel = Panel::Closed;
                        s.library_command(LibraryCommand::AddToPlaylist(
                            playlist.clone(),
                            item.clone(),
                        ))
                    })
                    .w_full()
                    .h(space::XL * 2.0 - space::LINE * 2.0)
                    .items_center()
                    .gap(space::SM)
                    .px(space::MD)
                    .radius(tokens::tile_radius())
                    .hover(c(p().surface3))
                    .child(icon(&ICON_PLAYLIST, space::LG).color(c(p().text_secondary)))
                    .child(
                        text(list.title.clone())
                            .grow(1.0)
                            .min_w(0.0)
                            .font(font(TypeRole::Caption, 0.0))
                            .color(c(p().text_primary))
                            .truncate(),
                    )
                    .child(small(item_count(list.leaf_count.unwrap_or_default())))
            })),
    };
    dialog(Dialog {
        label: "Add to Playlist".into(),
        title: "Add to Playlist".into(),
        description: Some(title.to_owned()),
        width: DIALOG_W,
        body: vec![create, body],
        footer: vec![],
    })
}

/// Choose Server, while the wanted one does not answer.
fn servers(reaching: &Reaching) -> El {
    let choices = reaching.failure.as_ref().map(|f| f.servers.as_slice());
    let choices = choices.unwrap_or_default();
    let opening = matches!(reaching.picked, Some(Picked::Opening(_)));
    let rows = choices.iter().map(|server| {
        let id = server.machine_id.clone();
        let state = match &reaching.picked {
            Some(Picked::Failed(failed)) if *failed == id => {
                "That server is not reachable from here either."
            }
            _ if server.reachable => "Reachable",
            _ => "Not reachable",
        };
        let row = button(
            format!("server-{id}"),
            format!("{}. {state}", server.name),
            Some(&ICON_MONITOR),
            Tone::Secondary,
            move |s| s.open_other_server(id.clone()),
        )
        .w_full()
        .justify_start();
        if matches!(&reaching.picked, Some(Picked::Opening(id)) if *id == server.machine_id) {
            busy(row)
        } else {
            enabled(row, !opening)
        }
    });
    dialog(Dialog {
        label: "Choose Server".into(),
        title: "Choose Server".into(),
        description: Some(
            if !reaching.may_have_servers() {
                reaching.why()
            } else if choices.is_empty() {
                "plex.tv lists your servers, and it has not answered yet."
            } else {
                "The next start opens the one you choose, too."
            }
            .into(),
        ),
        width: DIALOG_W,
        body: vec![col().w_full().gap(space::SM).children(rows)],
        footer: vec![cancel()],
    })
}

/// Switch Profile, while the server does not answer: the tiles of the Account settings.
fn profiles(s: &DesktopState) -> El {
    let tiles = s.profiles().iter();
    dialog(Dialog {
        label: "Switch Profile".into(),
        title: "Switch Profile".into(),
        description: None,
        width: DIALOG_W,
        body: vec![
            col()
                .w_full()
                .gap(space::SM)
                .children(tiles.map(|profile| settings::profile_tile(s, profile).w_full())),
        ],
        footer: vec![cancel()],
    })
}

/// Asks before signing out. Only what would be a surprise is said.
fn sign_out(s: &DesktopState) -> El {
    let lost = s.has_unsent_places().then_some(
        "Where you stopped while your server was away is not saved there yet, and will be lost.",
    );
    let stays = (!s.downloads.rows.is_empty())
        .then_some("Your downloads stay on this computer for when you sign in again.");
    dialog(Dialog {
        label: "Sign out".into(),
        title: "Sign out of Multiplex?".into(),
        description: lost.or(stays).map(Into::into),
        width: DIALOG_W,
        body: vec![],
        footer: vec![
            cancel().autofocus(),
            button(
                "confirm-sign-out",
                "Sign Out",
                None,
                Tone::Primary,
                DesktopState::sign_out,
            ),
        ],
    })
}

fn confirm_delete(playlist: &Playlist) -> El {
    let key = playlist.rating_key.clone();
    dialog(Dialog {
        label: "Delete playlist".into(),
        title: format!("Delete {}?", playlist.title),
        description: Some(
            "This removes the playlist from Plex for everyone who can see it. The titles in it stay in your library."
                .into(),
        ),
        width: DIALOG_W,
        body: vec![],
        footer: vec![
            cancel().autofocus(),
            button(
                "confirm-delete",
                "Delete playlist",
                Some(&ICON_TRASH),
                Tone::Primary,
                move |s| s.delete_playlist(key.clone()),
            ),
        ],
    })
}

/// A Watchlist title this server does not have.
fn watchlist(s: &DesktopState, item: &WatchlistItem) -> El {
    let w = space::XL * 5.0;
    let known = Metadata::from(item);
    let kind = known.kind().media();
    let art = match &item.thumb {
        Some(thumb) => browse::wanted(
            s,
            &discover_key(&item.rating_key),
            kind,
            ArtSlot::Tile,
            thumb,
            ArtSource::Public,
        ),
        None => super::controls::Art::Missing(super::kind_icon(kind)),
    };
    let key = item.rating_key.clone();
    let server = s.server_name.as_deref().unwrap_or("This server");
    dialog(Dialog {
        label: item.title.clone(),
        title: item.title.clone(),
        description: Some(known.captions().join(" · ")),
        width: DIALOG_W,
        body: vec![
            row()
                .w_full()
                .items_start()
                .gap(space::LG)
                .child(art_box(&art, w, w * 1.5))
                .child(
                    note(format!(
                        "{server} doesn't have this title. It stays on your Watchlist, ready when it arrives."
                    ))
                    .grow(1.0)
                    .min_w(0.0),
                ),
        ],
        footer: vec![button(
            "watchlist-remove",
            "Remove from Watchlist",
            Some(&ICON_BOOKMARK_CHECK),
            Tone::Secondary,
            move |s| s.set_watchlist(key.clone(), false),
        )],
    })
}

fn join_room(edit: &TextEdit) -> El {
    dialog(Dialog {
        label: "Join with a link".into(),
        title: "Join with a link".into(),
        description: Some("Paste the room link that the host sent you.".into()),
        width: DIALOG_W,
        body: vec![
            row().w_full().child(
                field(
                    "join-room-field",
                    "Room link",
                    edit,
                    "https://multiplex.gg/room/",
                )
                .autofocus()
                .on_edit_opt(|s: &mut DesktopState| match &mut s.panel {
                    Panel::JoinRoom(edit) => Some(edit),
                    _ => None,
                })
                .on_submit(|s: &mut DesktopState, _: &mut Tx| s.submit_room()),
            ),
        ],
        footer: vec![
            cancel(),
            enabled(
                button(
                    "join-room-submit",
                    "Join",
                    None,
                    Tone::Primary,
                    DesktopState::submit_room,
                ),
                !edit.text.trim().is_empty(),
            ),
        ],
    })
}

fn profile_pin(s: &DesktopState, profile: &Profile, pin: &TextEdit) -> El {
    let cell = |i: usize| {
        let filled = i < pin.text.len();
        let dot = el().size(space::MD, space::MD).radius(PILL);
        el().size(space::XL * 2.0, space::XL * 2.0 + space::SM)
            .radius(tokens::tile_radius())
            .center()
            .fill(a(p().text_primary, veil::FAINT / 2.0))
            .border(
                space::LINE,
                // The next digit's cell, since the field's own caret is hidden.
                a(
                    p().text_primary,
                    if i == pin.text.len() {
                        veil::GLASS
                    } else {
                        veil::RAISED
                    },
                ),
            )
            .children(filled.then(|| dot.fill(c(p().text_primary))))
    };
    // The field sits over the cells and takes the keys. It is drawn clear rather than hidden,
    // since a hidden field cannot hold focus.
    let clear = a(p().text_primary, 0.0);
    let input = text_input(pin, font(TypeRole::Caption, 0.0))
        .key("profile-pin")
        .label("PIN")
        .single_line()
        .secure()
        .autofocus()
        .color(clear)
        .caret_color(clear)
        .pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
        .on_edit_opt(|s: &mut DesktopState| match &mut s.panel {
            Panel::ProfilePin { pin, .. } => Some(pin),
            _ => None,
        })
        .on_input_change(|s: &mut DesktopState, _: &mut Tx| s.pin_changed());
    dialog(Dialog {
        label: format!("PIN for {}", profile.title),
        title: "Enter the PIN".into(),
        // Under the title, where a long name can wrap.
        description: Some(format!(
            "{} is a protected Plex Home profile.",
            profile.title
        )),
        width: space::XL * 14.0,
        body: vec![
            row().w_full().justify_center().child(browse::face(
                s,
                &profile.title,
                profile.thumb.as_deref(),
                space::XL * 3.0,
            )),
            el().w_full()
                .child(
                    row()
                        .w_full()
                        .justify_center()
                        .gap(space::SM)
                        .children((0..crate::state::PIN_LENGTH).map(cell)),
                )
                .child(input),
        ],
        footer: vec![],
    })
}

/// Labelled values in columns.
fn info_rows(rows: &[InfoRow]) -> El {
    col()
        .w_full()
        .gap(space::SM)
        .children(rows.chunks(INFO_COLUMNS).map(|line| {
            let blanks = (line.len()..INFO_COLUMNS).map(|_| el().grow(1.0).flex_basis(0.0));
            row()
                .w_full()
                .gap(space::MD)
                .children(line.iter().map(|(label, value)| {
                    col()
                        .grow(1.0)
                        .flex_basis(0.0)
                        .min_w(0.0)
                        .child(small(*label))
                        .child(strong(value.clone()))
                }))
                .children(blanks)
        }))
}

/// A box in Get Info, as every track has one.
fn info_box() -> El {
    col()
        .w_full()
        .radius(tokens::tile_radius())
        .fill(c(p().surface1))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
}

/// One track by itself.
fn info_track(stream: &StreamInfo) -> El {
    info_box()
        .role("group")
        .label(format!("{} stream, {}", stream.kind, stream.title))
        .padding(space::MD)
        .gap(space::SM)
        .child(
            row()
                .items_center()
                .gap(space::SM)
                .child(badge(stream.kind, true))
                .child(strong(stream.title.clone()).shrink().min_w(0.0)),
        )
        .child(info_rows(&stream.rows))
}

/// Every track of one kind behind one line. A single one needs no line.
fn info_tracks(name: &'static str, tracks: &[&StreamInfo], index: usize, is_open: bool) -> El {
    let (Some(first), true) = (tracks.first(), tracks.len() > 1) else {
        return el().children(tracks.first().map(|track| info_track(track)));
    };
    let (kind, line) = (first.kind, tracks_line(tracks));
    let chevron = if is_open {
        &ICON_CHEVRON_UP
    } else {
        &ICON_CHEVRON_DOWN
    };
    let head = row()
        .key(format!("info-{}-{index}", kind.to_lowercase()))
        .role("button")
        .label(format!("{name}, {line}"))
        .a11y_selected(is_open)
        .focusable(true)
        .on_press(move |s: &mut DesktopState| s.fold_info(kind))
        .w_full()
        .h(INFO_FOLD_H)
        .items_center()
        .gap(space::MD)
        .px(space::MD)
        .radius(tokens::tile_radius())
        .hover(a(p().text_primary, veil::FAINT / 2.0))
        .child(strong(name).grow(1.0))
        .child(note(line))
        .child(icon(chevron, space::LG).color(c(p().text_secondary)));
    let listed = tracks.iter().filter(|_| is_open).flat_map(|track| {
        [
            separator().my(0.0),
            col()
                .role("group")
                .label(format!("{kind} stream, {}", track.title))
                .w_full()
                .padding(space::MD)
                .gap(space::SM)
                .child(strong(track.title.clone()))
                .child(info_rows(&track.rows)),
        ]
    });
    info_box().child(head).children(listed)
}

/// The place of the tracks until the server has named them, so that nothing grows then.
fn blank_tracks() -> El {
    let blanks = [INFO_TRACK_H, INFO_FOLD_H, INFO_FOLD_H];
    let blanks = blanks.map(|h| blank(el().w_full().h(h).radius(tokens::tile_radius())));
    skeleton(
        col()
            .role("status")
            .label("Loading the tracks")
            .w_full()
            .gap(space::LG)
            .children(blanks),
    )
}

fn info_file((index, file): (usize, &MediaFile), open: &Folds, is_coming: bool) -> Vec<El> {
    let mut parts = vec![];
    parts.extend(file.file.as_ref().map(|path| {
        row()
            .w_full()
            .items_start()
            .gap(space::SM)
            .child(icon(&ICON_FILE, space::LG).color(c(p().text_secondary)))
            .child(note(path.clone()).grow(1.0).min_w(0.0))
    }));
    if !file.rows.is_empty() {
        parts.push(info_rows(&file.rows));
    }
    if file.streams.is_empty() && is_coming {
        parts.push(blank_tracks());
    }
    let of = |kind| {
        file.streams
            .iter()
            .filter(move |stream| stream.kind == kind)
    };
    parts.extend(
        file.streams
            .iter()
            .filter(|stream| !matches!(stream.kind, "Audio" | "Subtitle"))
            .map(info_track),
    );
    for (name, kind) in [("Audio", "Audio"), ("Subtitles", "Subtitle")] {
        let tracks: Vec<_> = of(kind).collect();
        if !tracks.is_empty() {
            parts.push(info_tracks(name, &tracks, index, open.contains(kind)));
        }
    }
    parts
}

fn info_version(version: &MediaVersion, open: &Folds, is_coming: bool) -> Vec<El> {
    let mut parts = vec![strong(version.label.clone()).role("heading")];
    parts.push(info_rows(&version.rows));
    let files = version.files.iter().enumerate();
    parts.extend(files.flat_map(|file| info_file(file, open, is_coming)));
    parts
}

fn info(s: &DesktopState, key: &str, open: &Folds) -> Option<El> {
    let view = s.item_view(key)?;
    let (page, is_coming) = (&view.page, view.load == Load::Loading);
    let xml = s.is_live().then(|| {
        let view = button(
            "view-xml",
            "View XML",
            Some(&ICON_EXTERNAL),
            Tone::Secondary,
            DesktopState::view_xml,
        );
        if s.info_xml.is_wanted() {
            busy(view)
        } else {
            view
        }
    });
    let versions = page.item.media_info();
    let body = match &view.load {
        _ if !versions.is_empty() => versions
            .iter()
            .flat_map(|version| info_version(version, open, is_coming))
            .collect(),
        Load::Loading => vec![blank_tracks()],
        Load::Ready => vec![note("The server names no file for this title.")],
        Load::Failed(why) => vec![alert(why)],
    };
    Some(dialog(Dialog {
        label: "Get Info".into(),
        title: "Get Info".into(),
        description: Some(page.item.title.clone()),
        width: INFO_W,
        body,
        footer: xml.into_iter().collect(),
    }))
}

fn add_theme(state: &AddTheme) -> El {
    let working = state.adding.is_some();
    let reading = state.adding.as_deref() == Some("");
    let import = button(
        "theme-import",
        "Import VS Code theme",
        Some(&ICON_UPLOAD),
        Tone::Secondary,
        |_| {},
    )
    .chain_on_press(|_: &mut DesktopState, tx: &mut Tx| {
        let options = FileDialogOptions {
            title: "Import VS Code theme".into(),
            filters: vec![("VS Code themes".into(), vec!["json".into(), "jsonc".into()])],
            ..Default::default()
        };
        tx.open_files(options, |s: &mut DesktopState, chosen, _| match chosen {
            Ok(files) => s.import_theme_files(files.unwrap_or_default()),
            Err(error) => s.theme_error(format!(
                "The file picker could not open: {error}. Try again."
            )),
        });
    });
    let files = row()
        .w_full()
        .items_center()
        .gap(space::MD)
        .padding(space::LG)
        .radius(tokens::tile_radius())
        .border(space::LINE, a(p().text_primary, veil::RAISED))
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::XS)
                .child(strong("Theme files"))
                .child(small("VS Code JSON or JSONC, up to 1 MB each.")),
        )
        .child(if reading {
            busy(import)
        } else {
            enabled(import, !working)
        });
    let searching = matches!(state.search, ThemeSearch::Searching);
    let search = row()
        .w_full()
        .gap(space::SM)
        .child(
            field(
                "theme-search",
                "Search themes",
                &state.edit,
                "Dracula, Nord, Catppuccin",
            )
            .on_edit_opt(|s: &mut DesktopState| match &mut s.panel {
                Panel::AddTheme(dialog) => Some(&mut dialog.edit),
                _ => None,
            })
            .on_submit(|s: &mut DesktopState, _: &mut Tx| s.search_themes()),
        )
        .child(enabled(
            button(
                "theme-search-go",
                "Search",
                Some(&ICON_SEARCH),
                Tone::Secondary,
                DesktopState::search_themes,
            ),
            !working && !searching && !state.edit.text.trim().is_empty(),
        ));
    let results = match &state.search {
        ThemeSearch::Idle => None,
        ThemeSearch::Searching => Some(
            col()
                .role("status")
                .label("Searching community themes")
                .w_full()
                .gap(space::SM)
                .children((0..2).map(|_| {
                    skeleton(blank(
                        el().w_full()
                            .h(space::XL * 3.0)
                            .radius(tokens::tile_radius()),
                    ))
                })),
        ),
        ThemeSearch::Failed(error) => Some(alert(error)),
        ThemeSearch::Found(found) if found.is_empty() => {
            Some(note("No themes found. Try a different search."))
        }
        ThemeSearch::Found(found) => Some(
            col().key("theme-results").w_full().gap(space::SM).children(
                found
                    .iter()
                    .enumerate()
                    .map(|(i, extension)| community_theme(i, extension, state)),
            ),
        ),
    };
    dialog(Dialog {
        label: "Add theme".into(),
        title: "Add theme".into(),
        description: Some(
            "Import a VS Code theme or find one on Open VSX. Themes are saved on this device."
                .into(),
        ),
        width: THEME_W,
        body: std::iter::once(files)
            .chain(state.error.as_deref().map(alert))
            .chain([
                separator(),
                strong("Community themes").role("heading"),
                note("Find VS Code color themes on Open VSX."),
                search,
            ])
            .chain(results)
            .collect(),
        footer: vec![],
    })
}

fn community_theme(index: usize, extension: &Extension, state: &AddTheme) -> El {
    let chosen = extension.clone();
    let add = button(
        format!("theme-add-{index}"),
        "Add",
        None,
        Tone::Secondary,
        move |s| s.add_extension(chosen.clone()),
    )
    .label(format!("Add {}", extension.title()));
    row()
        .w_full()
        .items_center()
        .gap(space::MD)
        .padding(space::MD)
        .radius(tokens::tile_radius())
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::LINE * 2.0)
                .child(strong(extension.title()))
                .child(small(extension.namespace.clone()))
                .children(
                    extension
                        .description
                        .as_ref()
                        .map(|line| small(line.clone()).wrap().max_lines(2)),
                ),
        )
        .child(if state.adding.as_deref() == Some(&*extension.id()) {
            busy(add)
        } else {
            enabled(add, state.adding.is_none())
        })
}

fn remove_theme(theme: &Theme) -> El {
    let id = theme.id.clone();
    dialog(Dialog {
        label: "Remove theme".into(),
        title: format!("Remove {}?", theme.name),
        description: Some(
            "Multiplex will use its default palette instead. You can import this theme again later. Your files are unchanged."
                .into(),
        ),
        width: DIALOG_W,
        body: vec![],
        footer: vec![
            cancel().autofocus(),
            button(
                "theme-remove-confirm",
                "Remove theme",
                None,
                Tone::Primary,
                move |s| s.remove_theme(&id),
            ),
        ],
    })
}
