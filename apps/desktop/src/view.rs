//! Multiplex dark-cinema Rune UI shell (`Hero`, `Shelf`/`Tile`, `Room`, and `Transport`).
//!
//! Zero raw visual tokens: every color, corner radius, focus ring width, scale factor,
//! and motion spring is sourced from `mpx-tokens` via `crate::tokens`.

use mpx_protocol::{MediaItem, MediaKind};
use mpx_tokens::{DARK, TypeRole, focus, primitive};
use rune::{Color, Cx, El, SurfaceFit, col, el, row, text};

use crate::playback::{PlaybackBackend, TransportState, VideoSurface};
use crate::state::{
    DesktopState, FocusTarget, TransportControl, media_item_progress_pct, media_item_subtitle,
    media_item_title, media_kind_badge,
};
use crate::tokens;

const VIEWPORT_H: f32 = crate::DEFAULT_WINDOW_SIZE.1;
const GAP: f32 = mpx_tokens::TIER1.poster_gap_px as f32 / 2.0;
const PAD: f32 = primitive::SHEET_RADIUS_PX as f32;
const SMALL: f32 = primitive::TILE_RADIUS_PX as f32;
const LINE: f32 = mpx_tokens::TIER1.min_stroke_px as f32;
const BAR: f32 = primitive::TRANSPORT_SCRUBBER_HEIGHT_PX as f32;
const CARD: f32 = mpx_tokens::TIER1.poster_width as f32;
const TRACK: f32 = CARD - 2.0 * GAP;

fn kind_color(kind: MediaKind) -> Color {
    match kind {
        MediaKind::Movie => tokens::rgba(DARK.accent),
        MediaKind::Tv => tokens::rgba(DARK.host),
        MediaKind::LiveTv => tokens::rgba(DARK.live),
        MediaKind::Music => tokens::rgba(DARK.sync_active),
        MediaKind::Photo => tokens::rgba(DARK.warning),
    }
}

fn format_mmss(ms: u64) -> String {
    let total_secs = ms / 1000;
    let mins = total_secs / 60;
    let secs = total_secs % 60;
    format!("{mins:02}:{secs:02}")
}

/// Root Multiplex desktop view driven by [`DesktopState`].
pub fn view(s: &DesktopState, _: &mut Cx<DesktopState>) -> El {
    let pal = tokens::desktop_palette(false);
    let bg_canvas = tokens::rgba(pal.canvas);

    let header = header_bar(s);
    let catalog_column = col()
        .key("multiplex-catalog")
        .grow(1.0)
        .min_w(0.0)
        .gap(PAD)
        .child(hero_section(s))
        .child(shelves_section(s));

    let mut body = row()
        .key("multiplex-body")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(PAD)
        .child(catalog_column);

    if s.show_room_panel {
        body = body.child(room_panel(s));
    }

    let mut root = col()
        .key("multiplex-root")
        .role("main")
        .label("Multiplex Desktop")
        .w_full()
        .h_full()
        .padding(PAD)
        .gap(PAD)
        .fill(bg_canvas)
        .child(header)
        .child(body);

    if s.is_live() {
        let prompt = s.prompt();
        root = root.child(
            text(prompt.clone())
                .key("live-status")
                .role("status")
                .label(prompt)
                .font(tokens::text_style(TypeRole::Body, VIEWPORT_H, 0.0))
                .color(tokens::rgba(pal.accent))
                .truncate(),
        );
    }
    if s.show_transport_overlay {
        root = root.child(transport_overlay(s));
    }

    root
}

fn header_bar(s: &DesktopState) -> El {
    let pal = tokens::desktop_palette(false);
    let title_style = tokens::text_style(TypeRole::Body, VIEWPORT_H, 200.0);
    let meta_style = tokens::text_style(TypeRole::Overline, VIEWPORT_H, 100.0);
    let sync_snap = s.room.syncplay.snapshot();

    let brand = row()
        .key("multiplex-brand")
        .items_center()
        .gap(GAP)
        .child(
            el().key("multiplex-brand-dot")
                .size(GAP, GAP)
                .radius(GAP / 2.0)
                .fill(tokens::rgba(pal.accent)),
        )
        .child(
            text("MULTIPLEX")
                .font(title_style)
                .color(tokens::rgba(pal.text_primary)),
        );

    let kind_pills = row().key("multiplex-kind-pills").gap(SMALL).children(
        crate::catalog::TABS
            .into_iter()
            .enumerate()
            .map(|(index, (kind, label))| {
                let active = s.active_kind == kind;
                el().key(format!("kind-pill-{}", media_kind_badge(kind)))
                    .role("tab")
                    .label(label)
                    .on_press(move |state: &mut DesktopState| state.browse(index, 0))
                    .px(GAP)
                    .py(BAR)
                    .radius(tokens::tile_radius())
                    .fill(if active {
                        kind_color(kind)
                    } else {
                        tokens::rgba(pal.surface2)
                    })
                    .child(text(label).font(meta_style).color(if active {
                        tokens::rgba(pal.on_accent)
                    } else {
                        tokens::rgba(pal.text_secondary)
                    }))
            }),
    );

    let sync_badge = row()
        .key("header-sync-status")
        .items_center()
        .gap(SMALL)
        .px(GAP)
        .py(GAP / 2.0)
        .radius(tokens::tile_radius())
        .fill(tokens::rgba(pal.surface2))
        .border(LINE, tokens::rgba(pal.sync_active))
        .child(
            text(if s.is_live() && s.room.room_id.is_empty() {
                "Watch Together   R".to_owned()
            } else {
                format!(
                    "{}   |   Sync #{}   |   {} ms",
                    s.room.room_id, sync_snap.command_id, s.room.last_drift_ms
                )
            })
            .on_press(|s: &mut DesktopState| s.show_room_panel = !s.show_room_panel)
            .font(meta_style)
            .color(tokens::rgba(pal.sync_active)),
        );

    row()
        .key("multiplex-header")
        .role("banner")
        .label("Multiplex Navigation Header")
        .w_full()
        .items_center()
        .justify_between()
        .child(brand)
        .child(kind_pills)
        .child(sync_badge)
}

fn hero_section(s: &DesktopState) -> El {
    let pal = tokens::desktop_palette(false);
    let display_style = tokens::text_style(TypeRole::Title, VIEWPORT_H, 200.0);
    let body_style = tokens::text_style(TypeRole::Caption, VIEWPORT_H, 0.0);
    let overline_style = tokens::text_style(TypeRole::Overline, VIEWPORT_H, 100.0);
    let cta_focused = s.focus == FocusTarget::HeroCta;

    let action = if !s.is_live() {
        "Play Featured"
    } else if s.active_kind == MediaKind::Photo {
        "Open photo"
    } else {
        "Play"
    };
    let mut cta = el()
        .key("hero-cta")
        .role("button")
        .label(action)
        .focusable(true)
        .px(PAD)
        .py(GAP)
        .radius(tokens::tile_radius())
        .fill(tokens::rgba(pal.accent))
        .motion(tokens::lift_spring())
        .hover_scale(focus::HOVER_SCALE)
        .on_press(|state: &mut DesktopState| state.play_selected())
        .child(
            text(action)
                .font(body_style)
                .color(tokens::rgba(pal.on_accent)),
        );

    if cta_focused {
        cta = cta
            .scale(focus::SCALE)
            .border(
                tokens::focus_outline_width(),
                tokens::rgba(focus::OUTLINE_COLOR),
            )
            .shadow(
                0.0,
                tokens::focus_glow_radius(),
                tokens::rgba(focus::GLOW_COLOR),
            );
    }

    let scrim_fill = tokens::rgba_with_opacity(pal.surface1, primitive::HERO_SCRIM_OPACITY);

    col()
        .key("multiplex-hero")
        .role("region")
        .label("Featured Hero")
        .w_full()
        .h(VIEWPORT_H * primitive::TRANSPORT_BAR_HEIGHT_VH / 50.0)
        .padding(PAD)
        .justify_between()
        .radius(tokens::sheet_radius())
        .fill(scrim_fill)
        .border(LINE, tokens::rgba(pal.surface4))
        .child(
            col()
                .gap(GAP / 2.0)
                .child(
                    text(if !s.is_live() {
                        "FEATURED IN WATCH TOGETHER"
                    } else if s.details {
                        "DETAILS    /    ENTER TO PLAY    /    ESC TO RETURN"
                    } else {
                        "LIBRARY    /    ENTER FOR DETAILS"
                    })
                    .font(overline_style)
                    .color(tokens::rgba(pal.accent)),
                )
                .child(
                    text(s.active_title.as_str())
                        .truncate()
                        .font(display_style)
                        .color(tokens::rgba(pal.text_primary)),
                )
                .child(
                    text(s.active_subtitle.as_str())
                        .truncate()
                        .font(body_style)
                        .color(tokens::rgba(pal.text_secondary)),
                ),
        )
        .child(row().items_center().gap(GAP).child(cta))
}

fn shelves_section(s: &DesktopState) -> El {
    let pal = tokens::desktop_palette(false);
    let heading_style = tokens::text_style(TypeRole::Caption, VIEWPORT_H, 200.0);

    col()
        .key("multiplex-shelves")
        .role("region")
        .label("Library Shelves")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(PAD)
        .children(
            s.shelves
                .iter()
                .enumerate()
                .filter(|(i, _)| !s.is_live() || *i == s.selection.0)
                .map(|(shelf_idx, shelf)| {
                    let count = if s.show_room_panel { 4 } else { 5 };
                    let start = if s.is_live() {
                        s.selection.1.saturating_sub(count - 1)
                    } else {
                        0
                    };
                    col()
                        .key(format!("shelf-{}", shelf.shelf_id))
                        .role("group")
                        .label(shelf.title.clone())
                        .w_full()
                        .gap(SMALL)
                        .child(
                            text(shelf.title.as_str())
                                .font(heading_style)
                                .color(tokens::rgba(pal.text_primary)),
                        )
                        .child(
                            row()
                                .key(format!("shelf-row-{shelf_idx}"))
                                .w_full()
                                .gap(GAP)
                                .children(
                                    shelf.items.iter().enumerate().skip(start).take(count).map(
                                        |(tile_idx, item)| tile_card(s, shelf_idx, tile_idx, item),
                                    ),
                                ),
                        )
                }),
        )
}

fn tile_card(s: &DesktopState, shelf_idx: usize, tile_idx: usize, item: &MediaItem) -> El {
    let pal = tokens::desktop_palette(false);
    let title_style = tokens::text_style(TypeRole::Caption, VIEWPORT_H, 200.0);
    let sub_style = tokens::text_style(TypeRole::Overline, VIEWPORT_H, 0.0);
    let kind = item.media_kind();
    let accent = kind_color(kind);
    let focused = s.focus
        == FocusTarget::ShelfTile {
            shelf_idx,
            tile_idx,
        };
    let title = media_item_title(item);
    let subtitle = media_item_subtitle(item);
    let progress = media_item_progress_pct(item);

    let poster_strip = el()
        .key(format!("tile-art-{shelf_idx}-{tile_idx}"))
        .w_full()
        .h(VIEWPORT_H * primitive::EPG_ROW_HEIGHT_VH / 100.0)
        .px(SMALL)
        .py(GAP / 2.0)
        .radius(tokens::tile_radius())
        .fill(tokens::rgba(pal.surface3))
        .child(
            el().px(GAP / 2.0)
                .py(BAR / 2.0)
                .h(PAD)
                .radius(BAR)
                .fill(accent)
                .child(
                    text(media_kind_badge(kind))
                        .font(sub_style)
                        .color(tokens::rgba(pal.on_state)),
                ),
        );

    let mut card = col()
        .key(format!("tile-{shelf_idx}-{tile_idx}"))
        .role("button")
        .label(format!("{}: {title}", media_kind_badge(kind)))
        .focusable(true)
        .w(CARD)
        .padding(GAP)
        .gap(GAP / 2.0)
        .radius(tokens::tile_radius())
        .fill(tokens::rgba(pal.surface2))
        .motion(tokens::lift_spring())
        .hover_scale(focus::HOVER_SCALE)
        .on_press(move |state: &mut DesktopState| {
            state.focus = FocusTarget::ShelfTile {
                shelf_idx,
                tile_idx,
            };
            state.select_tile(shelf_idx, tile_idx);
        })
        .child(poster_strip)
        .child(
            text(title)
                .font(title_style)
                .color(tokens::rgba(pal.text_primary))
                .truncate(),
        )
        .child(
            text(subtitle)
                .font(sub_style)
                .color(tokens::rgba(pal.text_secondary))
                .truncate(),
        );

    if progress > 0 {
        let bar_w = (TRACK * f32::from(progress) / 100.0).max(BAR);
        card = card.child(
            el().w(TRACK)
                .h(primitive::TRANSPORT_SCRUBBER_HEIGHT_PX as f32)
                .radius(BAR / 2.0)
                .fill(tokens::rgba(pal.surface4))
                .child(
                    el().w(bar_w)
                        .h(primitive::TRANSPORT_SCRUBBER_HEIGHT_PX as f32)
                        .radius(BAR / 2.0)
                        .fill(accent),
                ),
        );
    }

    if focused {
        card = card
            .scale(focus::SCALE)
            .border(
                tokens::focus_outline_width(),
                tokens::rgba(focus::OUTLINE_COLOR),
            )
            .shadow(
                0.0,
                tokens::focus_glow_radius(),
                tokens::rgba(focus::GLOW_COLOR),
            );
    } else {
        card = card.border(LINE, tokens::rgba(pal.surface4));
    }

    card
}

fn room_panel(s: &DesktopState) -> El {
    let pal = tokens::desktop_palette(false);
    let title_style = tokens::text_style(TypeRole::Body, VIEWPORT_H, 200.0);
    let caption_style = tokens::text_style(TypeRole::Caption, VIEWPORT_H, 0.0);
    let overline_style = tokens::text_style(TypeRole::Overline, VIEWPORT_H, 100.0);

    let lobby_status = if s.room.room_id.is_empty() {
        "N  Create    J  Join"
    } else if s.room.lobby.can_start_playback() {
        "LOBBY READY"
    } else {
        "WAITING FOR SEATS"
    };

    let seats = col()
        .key("room-seats")
        .role("list")
        .label("Watch Together Seats")
        .w_full()
        .gap(SMALL)
        .children(s.room.participants.iter().enumerate().map(|(idx, pt)| {
            let focused = s.focus == FocusTarget::RoomSeat { seat_idx: idx };
            let status_color = if pt.is_host {
                tokens::rgba(pal.host)
            } else if pt.is_present {
                tokens::rgba(pal.sync_active)
            } else {
                tokens::rgba(pal.offline)
            };

            let mut seat = row()
                .key(format!("room-seat-{idx}"))
                .role("listitem")
                .label(format!("Seat {}", pt.display_name))
                .focusable(true)
                .w_full()
                .px(GAP)
                .py(SMALL)
                .items_center()
                .justify_between()
                .radius(tokens::tile_radius())
                .fill(tokens::rgba(pal.surface2))
                .on_press(move |state: &mut DesktopState| {
                    state.focus = FocusTarget::RoomSeat { seat_idx: idx };
                    state.react("HEART");
                })
                .child(
                    row()
                        .items_center()
                        .gap(SMALL)
                        .child(el().size(GAP, GAP).radius(GAP / 2.0).fill(status_color))
                        .child(
                            col()
                                .gap(BAR / 2.0)
                                .child(
                                    text(pt.display_name.as_str())
                                        .font(caption_style)
                                        .color(tokens::rgba(pal.text_primary)),
                                )
                                .child(
                                    text(pt.device_id.chars().take(16).collect::<String>())
                                        .font(overline_style)
                                        .color(tokens::rgba(pal.text_tertiary)),
                                ),
                        ),
                )
                .child(
                    text(if !pt.is_present {
                        "AWAY"
                    } else if !pt.is_ready {
                        "WAITING"
                    } else if pt.is_host {
                        "HOST"
                    } else {
                        "READY"
                    })
                    .font(overline_style)
                    .color(status_color),
                );

            if focused {
                seat = seat
                    .border(
                        tokens::focus_outline_width(),
                        tokens::rgba(focus::OUTLINE_COLOR),
                    )
                    .shadow(
                        0.0,
                        tokens::focus_glow_radius(),
                        tokens::rgba(focus::GLOW_COLOR),
                    );
            } else {
                seat = seat.border(LINE, tokens::rgba(pal.surface4));
            }

            seat
        }));

    let chat_feed = col()
        .key("room-chat")
        .role("log")
        .label("Room Chat")
        .w_full()
        .grow(1.0)
        .min_h(0.0)
        .gap(GAP / 2.0)
        .children(
            s.room
                .social
                .messages()
                .iter()
                .skip(s.room.social.messages().len().saturating_sub(3))
                .map(|msg| {
                    col()
                        .key(format!("chat-{}", msg.id))
                        .w_full()
                        .px(GAP)
                        .py(GAP / 2.0)
                        .radius(tokens::tile_radius())
                        .fill(tokens::rgba(pal.surface2))
                        .gap(BAR / 2.0)
                        .child(
                            text(msg.author.as_str())
                                .font(overline_style)
                                .color(tokens::rgba(pal.accent)),
                        )
                        .child(
                            text(msg.body.as_str())
                                .role("note")
                                .label(msg.body.clone())
                                .font(overline_style)
                                .color(tokens::rgba(pal.text_secondary))
                                .wrap(),
                        )
                }),
        );

    let reaction_bar = row()
        .key("room-reactions")
        .role("group")
        .label("Room Reactions")
        .w_full()
        .gap(GAP / 2.0)
        .children(s.room.social.reactions().iter().map(|rx| {
            el().key(format!("reaction-{}", rx.id))
                .px(SMALL)
                .py(BAR)
                .radius(tokens::tile_radius())
                .fill(tokens::rgba(pal.surface3))
                .border(LINE, tokens::rgba(pal.host))
                .child(
                    text(rx.emoji.as_str())
                        .role("note")
                        .label(rx.emoji.clone())
                        .font(overline_style)
                        .color(tokens::rgba(pal.text_primary)),
                )
        }));

    col()
        .key("multiplex-room")
        .role("region")
        .label("Watch Together Room")
        .w(crate::DEFAULT_WINDOW_SIZE.0 * primitive::CHAT_DRAWER_WIDTH_PCT / 100.0)
        .h_full()
        .padding(PAD)
        .gap(GAP)
        .radius(tokens::sheet_radius())
        .fill(tokens::rgba(pal.surface1))
        .border(LINE, tokens::rgba(pal.surface4))
        .child(
            row()
                .w_full()
                .items_center()
                .justify_between()
                .child(
                    text(s.room.room_title.as_str())
                        .truncate()
                        .font(title_style)
                        .color(tokens::rgba(pal.text_primary)),
                )
                .child(
                    text(lobby_status)
                        .font(overline_style)
                        .color(tokens::rgba(pal.sync_active)),
                ),
        )
        .child(seats)
        .child(chat_feed)
        .child(reaction_bar)
}

fn transport_overlay(s: &DesktopState) -> El {
    let pal = tokens::desktop_palette(false);
    let title_style = tokens::text_style(TypeRole::Caption, VIEWPORT_H, 200.0);
    let overline_style = tokens::text_style(TypeRole::Overline, VIEWPORT_H, 100.0);
    let (playing, tel) = s
        .player
        .clone()
        .unwrap_or_else(|| (s.active_title.clone(), s.video.telemetry()));
    let accent = kind_color(tel.media_kind);

    let video_preview = if s.player.is_some() {
        text("mpv").font(title_style).color(accent)
    } else {
        el().key("video-surface")
            .role("img")
            .label("Active Video Surface")
            .size(
                GAP * primitive::TILE_STILL.w as f32,
                GAP * primitive::TILE_STILL.h as f32,
            )
            .radius(tokens::tile_radius())
            .border(LINE, accent)
            .native_surface(s.video.native_surface(), SurfaceFit::Fit)
    };

    let frac = if tel.duration_ms > 0 {
        (tel.position_ms.min(tel.duration_ms) as f32) / (tel.duration_ms as f32)
    } else {
        0.0
    };
    let track_w = CARD * 2.0;
    let fill_w = (track_w * frac).max(BAR);

    let scrubber = row()
        .items_center()
        .gap(GAP)
        .child(
            text(format_mmss(tel.position_ms))
                .font(overline_style)
                .color(tokens::rgba(pal.text_secondary)),
        )
        .child(
            el().key("transport-scrubber")
                .w(track_w)
                .h(primitive::TRANSPORT_SCRUBBER_HEIGHT_PX as f32)
                .radius(BAR / 2.0)
                .fill(tokens::rgba(pal.surface4))
                .child(
                    el().w(fill_w)
                        .h(primitive::TRANSPORT_SCRUBBER_HEIGHT_PX as f32)
                        .radius(BAR / 2.0)
                        .fill(accent),
                ),
        )
        .child(
            text(format_mmss(tel.duration_ms))
                .font(overline_style)
                .color(tokens::rgba(pal.text_tertiary)),
        );

    let controls =
        row()
            .key("transport-controls")
            .gap(SMALL)
            .children(TransportControl::ALL.into_iter().map(|ctrl| {
                let focused = s.focus == FocusTarget::Transport(ctrl);
                let caption = match ctrl {
                    TransportControl::PlayPause => {
                        if tel.state == TransportState::Paused {
                            "Play"
                        } else {
                            "Pause"
                        }
                    }
                    TransportControl::SeekBack => "-15s",
                    TransportControl::SeekForward => "+15s",
                    TransportControl::ToggleRoom => {
                        if s.show_room_panel {
                            "Hide Room"
                        } else {
                            "Show Room"
                        }
                    }
                };

                let mut btn = el()
                    .key(ctrl.key())
                    .role("button")
                    .label(ctrl.label())
                    .focusable(true)
                    .px(GAP)
                    .py(GAP / 2.0)
                    .radius(tokens::tile_radius())
                    .fill(tokens::rgba(pal.surface3))
                    .on_press(move |state: &mut DesktopState| {
                        state.focus = FocusTarget::Transport(ctrl);
                        state.activate_focused();
                    })
                    .child(
                        text(caption)
                            .font(overline_style)
                            .color(tokens::rgba(pal.text_primary)),
                    );

                if focused {
                    btn = btn
                        .border(
                            tokens::focus_outline_width(),
                            tokens::rgba(focus::OUTLINE_COLOR),
                        )
                        .shadow(
                            0.0,
                            tokens::focus_glow_radius(),
                            tokens::rgba(focus::GLOW_COLOR),
                        );
                } else {
                    btn = btn.border(LINE, tokens::rgba(pal.surface4));
                }

                btn
            }));

    let info_col = col()
        .grow(1.0)
        .min_w(0.0)
        .gap(SMALL)
        .child(
            row()
                .w_full()
                .items_center()
                .justify_between()
                .child(
                    text(format!("Now Playing: {playing}"))
                        .font(title_style)
                        .color(tokens::rgba(pal.text_primary)),
                )
                .child(
                    text(if s.player.is_some() {
                        format!(
                            "mpv   |   {:.2}x   |   A  Audio    S  Subtitles",
                            tel.playback_rate
                        )
                    } else {
                        format!(
                            "{} | {:.2}x | Frame #{}",
                            tel.backend_name, tel.playback_rate, tel.presented_frames
                        )
                    })
                    .font(overline_style)
                    .color(accent),
                ),
        )
        .child(scrubber)
        .child(controls);

    row()
        .key("multiplex-transport")
        .role("region")
        .label("Transport Player")
        .w_full()
        .padding(GAP)
        .gap(PAD)
        .items_center()
        .radius(tokens::sheet_radius())
        .fill(tokens::rgba(pal.surface1))
        .border(LINE, tokens::rgba(pal.surface4))
        .child(video_preview)
        .child(info_col)
}
