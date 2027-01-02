//! The Watch Together page: the open room before and while it plays, or the rooms to join.
use mpx_core_rs::{SeatStatus, lobby_hint};
use mpx_protocol::MediaItem;
use mpx_tokens::TypeRole;
use rune::{El, TextStyle, Tx, col, el, icon, row, text};

use super::{
    PILL, a, backdrop, blank,
    browse::{INSET, face, item_art, scroller},
    c, clamp_words,
    controls::{Art, Tone, art_box, badge, busy, button, card_shadow, enabled, square_button},
    font,
    icons::*,
    note, rows_past_window, server_skeleton, subheading, tight,
};
use crate::{
    artwork::ArtSlot,
    live::{Card, Command},
    metadata::Metadata,
    net::Room,
    state::{DesktopState, Panel, RoomPhase, media_kind_badge},
    tokens::{palette as p, space, veil},
};

const WIDTH: f32 = space::XL * 42.0 + space::LG;
const POSTER_W: f32 = space::XL * 6.0 + space::LG;
const SEAT_FACE: f32 = space::XL * 2.0 - space::XS;
const SEATS_ACROSS: usize = 3;

pub(super) fn page(s: &DesktopState, width: f32) -> El {
    let sections = if s.in_room() {
        vec![hero(s, width), participants(s, width)]
    } else {
        rooms(s)
    };
    scroller(
        col()
            .key("watch-together-page")
            .role("region")
            .label("Watch Together")
            .w_full()
            .px(INSET)
            .gap(space::XL)
            .children(sections),
    )
}

/// The title the room is for, as far as this server knows it.
fn title_item(s: &DesktopState) -> Option<Metadata> {
    let details = s.cinema.details.item.as_deref().cloned();
    details.or_else(|| {
        let (_, tel) = s.player.as_ref()?;
        let shelves = s.shelves.iter().flat_map(|shelf| &shelf.items);
        shelves
            .into_iter()
            .find(|item| item.key() == tel.media_key)
            .map(Metadata::from)
    })
}

fn title_style() -> TextStyle {
    let base = font(TypeRole::Display, 0.0);
    tight(TextStyle::new((base.size * 0.75).round(), 600.0))
}

fn hero(s: &DesktopState, width: f32) -> El {
    let item = title_item(s);
    let pad = space::XL + space::SM;
    let art = |slot| item.as_ref().map(|item| item_art(s, item, slot));
    let mut hero = el()
        .key("lobby-hero")
        .w_full()
        .radius(space::LG)
        .clip_rounded(space::LG)
        .border(space::LINE, a(p().text_primary, veil::SOFT));
    if let Some(Art::Image(pixels)) = art(ArtSlot::Backdrop) {
        hero = hero.children(backdrop(&pixels, (0.8, 0.3)));
    }
    let poster = art(ArtSlot::Tile).unwrap_or(Art::Missing(&ICON_FILM));
    let title = item
        .as_ref()
        .map_or(s.room.room_title.as_str(), Metadata::heading)
        .to_owned();
    let second = item
        .as_ref()
        .filter(|item| item.heading() != item.title)
        .map(|item| item.title.clone());
    let text_w = width - pad * 2.0 - POSTER_W - space::XL;
    let mut about = col()
        .grow(1.0)
        .min_w(0.0)
        .gap(space::MD)
        .child(
            row()
                .items_center()
                .gap(space::SM)
                .child(icon(&ICON_USERS, space::LG).color(c(p().text_secondary)))
                .child(note("Watch Together")),
        )
        .child(
            col()
                .w_full()
                .gap(space::XS)
                .child(
                    text(clamp_words(&title, title_style(), text_w, 2))
                        .key("lobby-title")
                        .role("heading")
                        .label(title)
                        .wrap()
                        .max_lines(2)
                        .font(title_style())
                        .color(c(p().text_primary)),
                )
                .children(second.map(|line| {
                    text(line)
                        .font(font(TypeRole::Body, 0.0))
                        .color(c(p().text_secondary))
                        .truncate()
                })),
        );
    if let Some(item) = &item {
        about = about.child(
            row()
                .flex_wrap()
                .items_center()
                .gap(space::SM)
                .child(badge(item.kind().label(), true))
                .children(item.facts().into_iter().map(|fact| badge(fact, false)))
                .children(item.episode_code().map(|code| badge(code, false))),
        );
    }
    hero.child(
        row()
            .key("lobby-hero-body")
            .w_full()
            .items_end()
            .gap(space::XL)
            .padding(pad)
            .child(card_shadow(
                art_box(&poster, POSTER_W, POSTER_W * 1.5)
                    .radius(space::MD)
                    .clip_rounded(space::MD),
            ))
            .child(
                about
                    .child(match s.others_went_on_to() {
                        Some(next) => gone_on(s, next),
                        None => note(status(s)).key("lobby-status").role("status"),
                    })
                    .child(actions(s)),
            ),
    )
}

/// The others watch the next episode by now, and this viewer can go after them.
fn gone_on(s: &DesktopState, next: &MediaItem) -> El {
    let next = Metadata::from(next);
    let mut seats = s.room.participants.iter();
    let is_company = seats.any(|p| p.is_present && p.plex_user_id != s.room.local_user_id);
    let who = if is_company { "Others" } else { "The others" };
    let episode = next.episode_code().unwrap_or(next.title);
    let follow = button(
        "room-follow",
        "Follow",
        None,
        Tone::Primary,
        DesktopState::follow_others,
    );
    row()
        .key("room-gone-on")
        .role("status")
        .flex_wrap()
        .items_center()
        .gap(space::MD)
        .child(
            text(format!("{who} have gone on to {episode}."))
                .font(font(TypeRole::Body, 0.0))
                .color(c(p().text_primary)),
        )
        .child(match s.cinema.next_episode.card {
            Card::Opening => busy(follow),
            Card::Offered | Card::Dismissed => follow,
        })
}

/// Who has not come yet, or how the room is doing.
fn status(s: &DesktopState) -> String {
    match s.room.phase {
        RoomPhase::Offline => "Not connected".into(),
        RoomPhase::Connecting => "Connecting to the room".into(),
        RoomPhase::Reconnecting => "Reconnecting to the room".into(),
        RoomPhase::Lobby => lobby_hint(&s.room.participants, s.room.local_user_id),
        RoomPhase::Started => "Watching now".into(),
    }
}

fn actions(s: &DesktopState) -> El {
    let started = matches!(s.room.phase, RoomPhase::Started | RoomPhase::Reconnecting);
    let mut bar = row().flex_wrap().items_center().gap(space::SM);
    // Plex lets nobody but the host invite.
    if s.room.is_host() {
        bar = bar.child(button(
            "room-invite",
            "Invite",
            Some(&ICON_INVITE),
            Tone::Secondary,
            DesktopState::invite_friends,
        ));
    }
    bar = bar.child(copy_link(s)).child(button(
        "room-leave",
        "Leave",
        Some(&ICON_LOG_OUT),
        Tone::Secondary,
        |s| s.send(Command::Leave),
    ));
    if started {
        return bar.child(button(
            "room-return",
            "Return to Player",
            Some(&ICON_PLAY),
            // Follow leads on from here.
            if s.others_went_on_to().is_some() {
                Tone::Secondary
            } else {
                Tone::Primary
            },
            DesktopState::expand_player,
        ));
    }
    let start = button(
        "room-start",
        "Start",
        Some(&ICON_PLAY),
        Tone::Primary,
        DesktopState::start_room,
    );
    bar.child(enabled(start, s.room_can_start()))
}

/// Copies the room's invite link, and says so until the page changes.
pub(super) fn copy_link(s: &DesktopState) -> El {
    let id = s.room.room_id.clone();
    let copied = s.shared_key.as_ref() == Some(&id);
    let link = crate::net::room_link(&id);
    button(
        "room-copy-link",
        if copied { "Copied" } else { "Copy Room Link" },
        Some(if copied { &ICON_CHECK } else { &ICON_COPY }),
        Tone::Secondary,
        move |s| s.shared_key = Some(id.clone()),
    )
    .chain_on_press(move |_: &mut DesktopState, tx: &mut Tx| tx.copy(link.clone()))
}

/// Everyone asked to the room, whether or not they are here yet.
fn participants(s: &DesktopState, width: f32) -> El {
    let seats = &s.room.participants;
    let pad = space::XL;
    let gap = space::MD;
    let across = if width < WIDTH * 0.7 { 2 } else { SEATS_ACROSS };
    let w =
        ((width - (pad + space::LINE) * 2.0 - gap * (across - 1) as f32) / across as f32).floor();
    col()
        .key("lobby-participants")
        .role("group")
        .label("Participants")
        .w_full()
        .padding(pad)
        .gap(space::LG)
        .radius(space::LG)
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(
            row()
                .w_full()
                .items_center()
                .justify_between()
                .child(subheading("Participants"))
                .child(note(format!("{} invited", seats.len()))),
        )
        .child(
            row()
                .w_full()
                .flex_wrap()
                .gap(gap)
                .children((0..seats.len()).map(|i| seat(s, i).w(w))),
        )
}

/// One person in the room: who they are, and whether they are here.
pub(super) fn seat(s: &DesktopState, index: usize) -> El {
    let seat = &s.room.participants[index];
    let local = seat.plex_user_id == s.room.local_user_id;
    let playing = matches!(s.room.phase, RoomPhase::Started | RoomPhase::Reconnecting);
    let status = SeatStatus::new(seat, local, playing);
    let ink = match status {
        SeatStatus::Invited => a(p().text_secondary, veil::GLASS),
        SeatStatus::InLobby => c(p().accent),
        SeatStatus::Watching => c(p().sync_active),
    };
    let words = match status {
        SeatStatus::InLobby if seat.is_ready => "Ready",
        status => status.label(),
    };
    let dot = space::MD;
    let thumb = s.face_of(seat.plex_user_id);
    let mut name = row().w_full().min_w(0.0).gap(space::XS).child(
        text(seat.display_name.clone())
            .shrink()
            .min_w(0.0)
            .font(font(TypeRole::Caption, 100.0))
            .color(c(p().text_primary))
            .truncate(),
    );
    if local {
        name = name.child(note("(You)"));
    }
    row()
        .key(format!("room-seat-{index}"))
        .role("listitem")
        .label(format!("{}, {words}", seat.display_name))
        .items_center()
        .gap(space::MD)
        .padding(space::MD)
        .radius(space::MD)
        .fill(c(p().surface1))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(
            el().child(face(s, &seat.display_name, thumb, SEAT_FACE))
                .child(
                    el().pin(None, None, Some(-space::LINE), Some(-space::LINE))
                        .size(dot + space::XS, dot + space::XS)
                        .radius(PILL)
                        .center()
                        .fill(c(p().surface1))
                        .child(el().size(dot, dot).radius(PILL).fill(ink)),
                ),
        )
        .child(col().grow(1.0).min_w(0.0).child(name).child(note(words)))
}

/// Rooms this account was asked to, and a way in for a link from elsewhere.
fn rooms(s: &DesktopState) -> Vec<El> {
    let header = row()
        .w_full()
        .items_center()
        .justify_between()
        .gap(space::LG)
        .child(super::heading("Watch Together"))
        .child(
            row()
                .gap(space::SM)
                .child(square_button(
                    "rooms-refresh",
                    "Refresh rooms",
                    &ICON_REFRESH,
                    DesktopState::refresh_rooms,
                ))
                .child(button(
                    "join-room",
                    "Join with a link",
                    Some(&ICON_COPY),
                    Tone::Secondary,
                    |s| s.panel = Panel::JoinRoom(rune::TextEdit::default()),
                )),
        );
    let list = match &s.invitations {
        None if s.is_live() => {
            let row_h = space::XL * 4.0;
            let rows = (0..rows_past_window(row_h + space::SM))
                .map(|_| blank(el().w_full().h(row_h).radius(space::MD)));
            server_skeleton(s, "rooms", col().w_full().gap(space::SM).children(rows))
        }
        Some(rooms) if !rooms.is_empty() => col()
            .key("rooms-list")
            .role("list")
            .label("Rooms")
            .w_full()
            .gap(space::SM)
            .children(
                rooms
                    .iter()
                    .enumerate()
                    .map(|(i, room)| room_row(s, i, room)),
            ),
        _ => empty(),
    };
    vec![header, list]
}

fn empty() -> El {
    col()
        .key("rooms-empty")
        .role("status")
        .label("No active rooms")
        .w_full()
        .items_center()
        .gap(space::SM)
        .px(INSET)
        .py(space::XL * 3.0)
        .radius(space::LG)
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(icon(&ICON_USERS, space::XL + space::SM).color(c(p().text_tertiary)))
        .child(
            text("No active rooms")
                .font(font(TypeRole::Body, 200.0))
                .color(c(p().text_primary)),
        )
        .child(note(
            "Nobody has invited you to a room yet. To start one, open a movie or an episode and press Watch Together.",
        ))
}

fn room_row(s: &DesktopState, index: usize, room: &Room) -> El {
    let joining = s.is_joining(room);
    let id = room.id.clone();
    let leave = square_button(
        format!("leave-room-button-{index}"),
        "Leave this room",
        &ICON_CLOSE,
        move |s| s.leave_invitation(id.clone()),
    );
    let title = if room.title.is_empty() {
        "Watch Together"
    } else {
        room.title.as_str()
    };
    let kind = s.room_kind(room);
    let people: Vec<_> = room.users.iter().map(crate::net::User::name).collect();
    let focused = s.focus_visible && s.invitation_cursor == index;
    let w = space::XL * 2.0 + space::SM;
    let join = button(
        format!("join-room-button-{index}"),
        "Join",
        None,
        Tone::Primary,
        move |s| s.join_invitation(index),
    );
    let mut entry = row()
        .key(format!("join-room-{index}"))
        .role("listitem")
        .label(format!("{title}, {}", people.join(", ")))
        .w_full()
        .items_center()
        .gap(space::LG)
        .padding(space::MD)
        .radius(space::MD)
        .fill(c(p().surface1))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(art_box(&super::browse::room_art(s, room), w, w * 1.5))
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .gap(space::XS)
                .child(
                    row()
                        .items_center()
                        .gap(space::SM)
                        .child(
                            text(title.to_owned())
                                .shrink()
                                .min_w(0.0)
                                .font(font(TypeRole::Body, 100.0))
                                .color(c(p().text_primary))
                                .truncate(),
                        )
                        .child(badge(media_kind_badge(kind), true)),
                )
                .child(note(people.join(", ")).truncate()),
        )
        .child(super::browse::faces(s, &room.users, 4))
        .child(if joining { busy(join) } else { join })
        .child(leave);
    if focused {
        entry = entry.child(super::focus_ring(space::MD));
    }
    entry
}
