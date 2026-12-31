//! The player: video edge to edge with its title above and its controls below, and the bar that
//! leads back to a player left open behind the library.
use std::f32::consts::PI;

use mpx_protocol::{MediaItem, MediaKind};
use mpx_tokens::{TypeRole, focus, primitive};
use rune::{El, Icon, Phase, SurfaceFit, TextStyle, Tx, col, el, icon, row, text};

use super::{
    ART, PILL, PRESS_SCALE, a,
    browse::item_art,
    c,
    controls::{Art, Tone, art_box, busy, button, card_shadow, enabled, floating, progress_bar},
    font, format_mmss,
    icons::*,
    kind_icon,
    menus::up_next_line,
    spinner, sync_color,
};
use crate::{
    artwork::ArtSlot,
    catalog::PlaybackDetails,
    live::{Card, Command, Flow},
    metadata::{Kind, Metadata},
    playback::{PlaybackBackend, PlaybackTelemetry, SeekTarget, TransportState, VideoSurface},
    prefs::CaptionSize,
    state::{
        DesktopState, FocusTarget, LiveNow, Menu, Panel, PlayerPane, SKIP_MS, TransportControl,
    },
    tokens::{self, palette as p, space, veil},
};

const BUTTON: f32 = space::XL + space::SM;
const TIME_W: f32 = space::XL * 2.0;
const PAD: f32 = space::XL;
/// An album's cover in the player, as large as on Web.
const COVER: f32 = space::XL * 13.0 + space::SM;
/// Room the controls take under captions, prompts and Up Next.
const CONTROLS_H: f32 = space::XL * 4.0;
/// The Up Next card, as wide as on Web.
const UP_NEXT_W: f32 = space::XL * 13.0 + space::SM;
const DOCK_THUMB_H: f32 = space::XL * 2.0;
/// Names the bar with the time, for the menus above it.
pub(super) const POSITION: &str = "transport-position";

pub(super) fn screen(
    s: &DesktopState,
    title: &str,
    tel: &PlaybackTelemetry,
    fullscreen: bool,
) -> El {
    let shown = s.show_transport_overlay;
    let fill = || el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0));
    let mut root = el()
        .key("multiplex-root")
        .role("main")
        .label("Multiplex Player")
        .on_pointer_move(|s: &mut DesktopState, _| s.reveal_controls())
        .on_wheel(|s: &mut DesktopState, wheel, _| {
            s.scroll_volume(wheel.ticks, wheel.dy);
            s.reveal_controls();
            true
        })
        .w_full()
        .h_full()
        .fill(c(p().canvas))
        .child(
            fill()
                .key("video-surface")
                .role("img")
                .label("Active Video Surface")
                .native_surface(&s.cinema.surface, SurfaceFit::Fit),
        )
        // Over the video and under every control, so a press anywhere else reaches it.
        .child(
            fill()
                .key("video-press")
                .on_press(|s: &mut DesktopState| {
                    s.reveal_controls();
                    s.toggle_playback();
                })
                .on_long_press_drag(|s: &mut DesktopState, drag, _: &mut Tx| {
                    s.hold(drag.phase != Phase::Up)
                }),
        );
    let is_music = tel.media_kind == MediaKind::Music;
    if is_music {
        root = root.children(cover(s));
    }
    let is_waiting = matches!(s.cinema.flow, Flow::Waiting | Flow::Slow);
    // Music has no picture to wait for.
    let is_blank = tel.state == TransportState::Playing && tel.presented_frames == 0 && !is_music;
    if is_waiting || is_blank {
        root = root.child(
            fill().inert().center().child(
                spinner(space::XL * 2.0)
                    .key("player-buffering")
                    .role("status")
                    .label("Buffering")
                    .color(c(p().text_primary)),
            ),
        );
    }
    if s.cinema.holding {
        root = root.child(hold_badge());
    }
    if shown {
        root = root
            .child(heading(s, title))
            .child(
                icon_control(
                    "player-back",
                    if s.is_offline() && s.downloads.rows.is_empty() {
                        "Pause"
                    } else {
                        "Close player"
                    },
                    &ICON_CLOSE,
                    space::LG,
                    DesktopState::close_player,
                )
                .pin(None, Some(space::LG), Some(space::LG), None),
            )
            .children((!s.in_room() && !s.is_offline()).then(|| {
                icon_control(
                    "player-minimize",
                    "Minimize player",
                    &ICON_CHEVRON_DOWN,
                    space::LG,
                    DesktopState::minimize_player,
                )
                .pin(
                    None,
                    Some(space::LG),
                    Some(space::LG + BUTTON + space::SM),
                    None,
                )
            }))
            .child(controls(s, tel, fullscreen));
    }
    let lift = if shown { CONTROLS_H } else { PAD * 2.0 };
    if let Some(caption) = &s.cinema.caption {
        root = root.child(caption_box(caption, s.prefs.caption_size, lift));
    }
    root.children(prompts(s, tel)).children(trouble(s))
}

/// The cover of the album that plays, where a film has its picture.
fn cover(s: &DesktopState) -> Option<El> {
    let song = s.cinema.details.item.as_deref()?;
    Some(
        el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
            .inert()
            .center()
            .child(
                card_shadow(art_box(&item_art(s, song, ArtSlot::Tile), COVER, COVER))
                    .key("player-cover")
                    .role("img")
                    .label(format!("Cover of {}", song.title)),
            ),
    )
}

/// What there is to say when no picture comes, and the way to ask for it again.
fn trouble(s: &DesktopState) -> Option<El> {
    let why = match &s.cinema.flow {
        Flow::Playing | Flow::Waiting => return None,
        Flow::Slow => "The server is taking a long time to answer. Multiplex keeps trying.",
        Flow::Stopped(why) => why,
    };
    let again = button(
        "player-try-again",
        "Try Again",
        None,
        Tone::Secondary,
        |s| {
            s.reopen_stream();
        },
    );
    let again = if s.cinema.is_reopening {
        busy(again)
    } else {
        again
    };
    let card = row()
        .key("player-trouble")
        .role("alert")
        .label(why.to_owned())
        .max_w(space::XL * 30.0)
        .items_center()
        .gap(space::LG)
        .pl(space::LG)
        .pr(space::SM)
        .py(space::SM)
        .radius(tokens::tile_radius())
        // The picture behind it can be of any brightness.
        .fill(c(p().surface1))
        .border(space::LINE, a(p().text_primary, veil::RAISED))
        .child(
            text(why.to_owned())
                .shrink()
                .min_w(0.0)
                .wrap()
                .font(font(TypeRole::Body, 0.0))
                .color(c(p().text_primary)),
        )
        .child(again);
    Some(
        row()
            .pin(Some(0.0), None, Some(0.0), Some(CONTROLS_H))
            .justify_center()
            .child(card),
    )
}

fn hold_badge() -> El {
    row()
        .pin(Some(0.0), Some(PAD), Some(0.0), None)
        .inert()
        .justify_center()
        .child(
            row()
                .key("player-hold")
                .role("status")
                .label("Playing at double speed")
                .items_center()
                .gap(space::XS)
                .px(space::MD)
                .py(space::SM)
                .radius(PILL)
                .fill(a(ART.canvas, veil::GLASS))
                .child(
                    text("2x")
                        .font(font(TypeRole::Caption, 200.0))
                        .color(c(ART.text_primary)),
                )
                .child(icon(&ICON_SKIP_FORWARD, space::LG).color(c(ART.text_primary))),
        )
}

fn title_style() -> TextStyle {
    let base = font(TypeRole::Display, 0.0);
    TextStyle::new((base.size * 0.75).round(), 700.0)
}

/// Title, then what it is, fading over the video. An episode is led by its series.
fn heading(s: &DesktopState, title: &str) -> El {
    let item = s.cinema.details.item.as_deref();
    let live = s.live_now();
    let white = |opacity| a(p().text_primary, opacity);
    let fact = |line: String| {
        text(line)
            .font(font(TypeRole::Caption, 0.0))
            .color(white(0.7))
    };
    let mut block = col()
        .key("player-heading")
        .max_w(space::XL * 37.0)
        .gap(space::SM)
        .child(
            text(match &live {
                Some(live) => live.title.clone(),
                None => item.map_or(title, Metadata::heading).to_owned(),
            })
            .key("player-title")
            .role("heading")
            .wrap()
            .max_lines(2)
            .font(title_style())
            .color(c(p().text_primary)),
        );
    block = block.children(live.and_then(|live| live.detail).map(fact));
    if let Some(line) = item.and_then(Metadata::song_line) {
        return top_bar(
            block.child(
                text(line)
                    .key("player-song-line")
                    .font(font(TypeRole::Body, 0.0))
                    .color(white(0.9))
                    .truncate(),
            ),
        );
    }
    if let Some(item) = item {
        if item.kind() == Kind::Episode {
            block = block.child(
                row()
                    .items_center()
                    .gap(space::SM)
                    .children(item.episode_code().map(|code| {
                        el().px(space::SM)
                            .py(space::XS)
                            .radius(space::XS)
                            .fill(white(veil::RAISED))
                            .child(
                                text(code)
                                    .font(font(TypeRole::Caption, 100.0))
                                    .color(white(0.9)),
                            )
                    }))
                    .child(
                        text(item.title.clone())
                            .font(font(TypeRole::Body, 0.0))
                            .color(white(0.9))
                            .truncate(),
                    ),
            );
        }
        let library = item.library_section_title.clone().or_else(|| {
            let shelf = s.item_library(item).and_then(|i| s.shelves.get(i));
            shelf.map(|shelf| shelf.title.clone())
        });
        block = block.child(
            row()
                .key("player-facts")
                .items_center()
                .gap(space::LG)
                .children(item.year.map(|year| fact(year.to_string())))
                .children(item.content_rating.clone().map(|rating| {
                    el().px(space::XS)
                        .radius(space::XS)
                        .border(space::LINE, white(0.3))
                        .child(
                            text(rating)
                                .font(font(TypeRole::Overline, 0.0))
                                .color(white(0.7)),
                        )
                }))
                .children(item.duration.and_then(crate::metadata::runtime).map(fact))
                .children(library.map(fact)),
        );
    }
    top_bar(block)
}

fn top_bar(block: El) -> El {
    el().pin(Some(0.0), Some(0.0), Some(0.0), None)
        .key("player-top-bar")
        .inert()
        .padding(PAD)
        .pb(PAD * 2.0)
        .linear_gradient(
            PI,
            [
                (0.0, a(ART.canvas, 0.8)),
                (0.5, a(ART.canvas, 0.4)),
                (1.0, a(ART.canvas, 0.0)),
            ],
        )
        .child(block)
}

fn icon_control(
    key: impl Into<String>,
    label: impl Into<String>,
    glyph: &'static Icon,
    size: f32,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    let label = label.into();
    el().key(key.into())
        .role("button")
        .label(label.clone())
        .help(label)
        .focusable(true)
        .on_press(press)
        .size(BUTTON, BUTTON)
        .radius(tokens::tile_radius())
        .center()
        .hover(a(p().text_primary, veil::RAISED))
        .press_scale(PRESS_SCALE)
        .child(icon(glyph, size).color(c(p().text_primary)))
}

fn transport_button(s: &DesktopState, control: TransportControl) -> El {
    let (glyph, label) = match control {
        TransportControl::PlayPause if s.is_paused() => (&ICON_PLAY, "Play"),
        TransportControl::PlayPause => (&ICON_PAUSE, "Pause"),
        TransportControl::SeekBack => (&ICON_SKIP_BACK, control.label()),
        TransportControl::SeekForward => (&ICON_SKIP_FORWARD, control.label()),
        TransportControl::ToggleMute if s.muted => (&ICON_VOLUME_MUTE, "Unmute"),
        TransportControl::ToggleMute => (&ICON_VOLUME, "Mute"),
        TransportControl::ToggleRoom => (&ICON_USERS, control.label()),
    };
    let button = icon_control(
        control.key(),
        label,
        glyph,
        space::LG + space::XS,
        move |s| {
            s.focus = FocusTarget::Transport(control);
            s.activate_focused();
        },
    );
    let goes = |delta| {
        let playing = s.player.as_ref();
        playing.is_none_or(|(_, tel)| tel.can_skip(delta))
    };
    let stuck = match control {
        TransportControl::SeekBack => !goes(-SKIP_MS),
        TransportControl::SeekForward => !goes(SKIP_MS),
        _ => false,
    };
    let button = if stuck {
        button.disabled(true).opacity(veil::TRACK * 2.0)
    } else {
        button
    };
    if s.focus_visible && s.focus == FocusTarget::Transport(control) {
        button.scale(focus::HOVER_SCALE).outline(
            tokens::focus_outline_width() - space::LINE,
            space::XS / 2.0,
            c(p().accent),
        )
    } else {
        button
    }
}

/// The scrubber, with the time at each end.
/// How far along its program a channel is. It is not for seeking: a broadcast has no end to go to.
fn live_progress(live: &LiveNow) -> El {
    let time = |line: String, ink| {
        text(line)
            .font(font(TypeRole::Caption, 0.0).mono())
            .color(ink)
    };
    row()
        .key("live-progress")
        .w_full()
        .items_center()
        .gap(space::MD)
        .h(space::XL)
        .child(match live.behind_ms {
            None => el()
                .px(space::SM)
                .py(space::LINE * 2.0)
                .radius(PILL)
                .fill(c(p().live))
                .child(
                    text("Live")
                        .font(font(TypeRole::Overline, 200.0))
                        .color(c(ART.text_primary)),
                ),
            Some(ms) => time(format!("{} behind live", format_mmss(ms)), c(p().live)),
        })
        .children(live.progress.map(|(fraction, left)| {
            let left = format!("-{}", format_mmss(left));
            el().role("progressbar")
                .label(format!("Program progress, {left}"))
                .grow(1.0)
                .h(space::SM)
                .fill(a(p().text_primary, veil::TRACK))
                .child(
                    el().absolute(0.0, 0.0)
                        .w_frac(fraction.clamp(0.0, 1.0))
                        .h_full()
                        .fill(c(p().live)),
                )
        }))
        .children(
            live.progress
                .map(|(_, left)| time(format!("-{}", format_mmss(left)), a(p().text_primary, 0.9))),
        )
}

/// The bar over the player's buttons. Their menus open above it, so it stays in view.
fn position(s: &DesktopState, tel: &PlaybackTelemetry) -> El {
    el().key(POSITION).w_full().child(match s.live_now() {
        Some(live) => live_progress(&live),
        None => progress(tel),
    })
}

fn progress(tel: &PlaybackTelemetry) -> El {
    let duration = tel.duration_ms;
    let position = tel.position_ms.min(duration);
    let fraction = |ms: u64| ms.min(duration) as f32 / duration.max(1) as f32;
    let time = |ms| {
        text(format_mmss(ms))
            .min_w(TIME_W)
            .font(font(TypeRole::Caption, 0.0).mono())
            .color(a(p().text_primary, 0.9))
    };
    let bar = |key: &'static str, ms: u64, fill| {
        (ms > 0).then(|| {
            el().key(key)
                .absolute(0.0, 0.0)
                .w_frac(fraction(ms))
                .h_full()
                .fill(fill)
        })
    };
    let buffered = if tel.buffered_ms > 0 {
        position.saturating_add(tel.buffered_ms)
    } else {
        0
    };
    let track = el()
        .w_full()
        .h(space::SM)
        .fill(a(p().text_primary, veil::TRACK))
        .children(bar(
            "transport-buffered",
            buffered,
            a(p().text_primary, veil::TRACK),
        ))
        .children(bar("transport-played", position, c(p().text_primary)));
    row()
        .w_full()
        .items_center()
        .gap(space::MD)
        .child(time(position).align(rune::Align::End))
        .child(
            el().key("transport-scrubber")
                .role("slider")
                .label("Playback position")
                .range_value(position as f64, 0.0, duration as f64)
                .range_step(SKIP_MS as f64)
                .a11y_value(format_mmss(position))
                .disabled(duration == 0)
                .grow(1.0)
                .h(space::XL)
                .center()
                .on_step(|state: &mut DesktopState, delta, _| {
                    state.seek_relative_ms(i64::from(delta) * SKIP_MS)
                })
                .on_drag(move |state: &mut DesktopState, drag, _| {
                    if drag.phase == Phase::Up && !drag.cancelled() && drag.w > 0.0 {
                        let target = (f64::from((drag.x / drag.w).clamp(0.0, 1.0))
                            * duration as f64)
                            .round();
                        state.seek(SeekTarget::Absolute(target as u64));
                    }
                })
                .child(track),
        )
        .child(time(duration))
}

fn volume(s: &DesktopState) -> El {
    let level = s.audible_volume();
    el().key("transport-volume")
        .role("slider")
        .label("Volume")
        .range_value(f64::from(level), 0.0, 100.0)
        .range_step(5.0)
        .a11y_value(format!("{level}%"))
        .w(space::GUTTER * 2.0)
        .shrink()
        .h(space::XL)
        .center()
        .on_step(move |state: &mut DesktopState, delta, _| {
            state.set_volume((i32::from(level) + delta * 5).clamp(0, 100) as u8);
        })
        .on_drag(|state: &mut DesktopState, drag, _| {
            if drag.phase == Phase::Down {
                drag.data = f32::from(state.audible_volume());
            }
            if drag.cancelled() {
                state.set_volume(drag.data as u8);
            } else if drag.w > 0.0 {
                state.set_volume(((drag.x / drag.w).clamp(0.0, 1.0) * 100.0).round() as u8);
            }
        })
        .child(
            el().w_full()
                .h(space::SM)
                .radius(PILL)
                .fill(a(p().text_primary, veil::RAISED))
                .child(
                    el().w_frac(f32::from(level) / 100.0)
                        .h_full()
                        .radius(PILL)
                        .fill(c(p().text_primary)),
                ),
        )
}

fn transport(s: &DesktopState) -> El {
    row()
        .key("transport-controls")
        .items_center()
        .gap(space::MD)
        .children(s.is_playing_music().then(|| {
            track_button(
                "transport-previous",
                "Previous track",
                &ICON_PREVIOUS,
                |s| s.send(Command::Previous),
            )
        }))
        .child(transport_button(s, TransportControl::SeekBack))
        .child(transport_button(s, TransportControl::PlayPause))
        .child(transport_button(s, TransportControl::SeekForward))
        .children(s.is_playing_music().then(|| {
            enabled(
                track_button("transport-next", "Next track", &ICON_NEXT, |s| {
                    s.send(Command::Next)
                }),
                !s.cinema.queue.is_empty(),
            )
        }))
}

fn track_button(
    key: &'static str,
    label: &'static str,
    glyph: &'static Icon,
    press: impl Fn(&mut DesktopState) + 'static,
) -> El {
    icon_control(key, label, glyph, space::LG, press)
}

fn side() -> El {
    row().grow(1.0).flex_basis(0.0).min_w(0.0).items_center()
}

/// Makes a room of what plays, where the room's own button is once there is one.
fn together_button() -> El {
    icon_control(
        "player-together",
        "Watch Together",
        &ICON_USERS,
        space::LG + space::XS,
        |s| s.watch_together(s.playing_to_share()),
    )
}

/// Opens the queue. It shows only while something is in it.
fn queue_button(s: &DesktopState) -> Option<El> {
    let button = icon_control(
        "player-queue",
        "Up Next",
        &ICON_PLAYLIST,
        space::LG + space::XS,
        |s| s.panel = Panel::Menu(Menu::Player(PlayerPane::Queue)),
    );
    let open = matches!(s.panel, Panel::Menu(Menu::Player(PlayerPane::Queue)));
    let button = if open {
        button.fill(a(p().text_primary, veil::RAISED))
    } else {
        button
    };
    (!s.in_room() && !s.cinema.queue.is_empty()).then_some(button)
}

fn settings_button(s: &DesktopState) -> El {
    let open = matches!(&s.panel, Panel::Menu(Menu::Player(pane)) if *pane != PlayerPane::Queue);
    let button = icon_control(
        "player-settings",
        "Playback settings",
        &ICON_SETTINGS,
        space::LG + space::XS,
        |s| s.panel = Panel::Menu(Menu::Player(PlayerPane::Root)),
    );
    if open {
        button.fill(a(p().text_primary, veil::RAISED))
    } else {
        button
    }
}

/// Everyone in the room is on one clock, so how well this player keeps it stays in view.
fn room_status(s: &DesktopState) -> El {
    let status = s.room.sync_status();
    row()
        .key("player-sync")
        .role("status")
        .label(status)
        .items_center()
        .gap(space::SM)
        .child(
            el().size(space::SM, space::SM)
                .radius(PILL)
                .fill(c(sync_color(status))),
        )
        .child(
            text(status)
                .font(font(TypeRole::Caption, 0.0))
                .color(a(p().text_primary, 0.9)),
        )
}

fn controls(s: &DesktopState, tel: &PlaybackTelemetry, fullscreen: bool) -> El {
    let (glyph, label) = if fullscreen {
        (&ICON_MINIMIZE, "Exit fullscreen")
    } else {
        (&ICON_MAXIMIZE, "Fullscreen")
    };
    let end = side()
        .justify_end()
        .gap(space::LG)
        .child(
            row()
                .items_center()
                .gap(space::SM)
                .child(transport_button(s, TransportControl::ToggleMute))
                .child(volume(s)),
        )
        .children(queue_button(s))
        // Right before the settings, as in every app.
        .children(if s.in_room() {
            Some(transport_button(s, TransportControl::ToggleRoom))
        } else {
            s.playing_to_share().map(|_| together_button())
        })
        .child(settings_button(s))
        .child(
            icon_control(
                "player-fullscreen",
                label,
                glyph,
                space::LG + space::XS,
                DesktopState::reveal_controls,
            )
            .chain_on_press(|_: &mut DesktopState, tx: &mut Tx| tx.toggle_full_screen()),
        );
    col()
        .key("multiplex-transport")
        .role("region")
        .label("Transport Player")
        .pin(Some(0.0), None, Some(0.0), Some(0.0))
        .px(PAD)
        .pt(space::LG)
        .pb(space::XL)
        .gap(space::MD)
        .linear_gradient(
            PI,
            [
                (0.0, a(ART.canvas, 0.0)),
                (0.5, a(ART.canvas, 0.6)),
                (1.0, a(ART.canvas, 0.9)),
            ],
        )
        .child(position(s, tel))
        .child(
            row()
                .w_full()
                .items_center()
                // Once the title has ended there is nothing left to keep in step.
                .child(side().children(
                    (s.in_room() && tel.state != TransportState::Idle).then(|| room_status(s)),
                ))
                .child(transport(s))
                .child(end),
        )
}

fn caption_box(caption: &str, size: CaptionSize, lift: f32) -> El {
    let scale = match size {
        CaptionSize::Small => 0.8,
        CaptionSize::Medium => 1.0,
        CaptionSize::Large => 1.2,
        CaptionSize::ExtraLarge => 1.45,
    };
    let base = font(TypeRole::Title, 0.0);
    row()
        .key("player-caption-row")
        .pin(Some(0.0), None, Some(0.0), Some(lift))
        .inert()
        .justify_center()
        .child(
            text(caption.to_owned())
                .key("player-subtitle")
                .role("status")
                .label(caption.to_owned())
                .max_w_frac(0.85)
                .wrap()
                .align(rune::Align::Center)
                .font(TextStyle::new((base.size * scale).round(), 500.0))
                .color(c(p().text_primary))
                .fill(a(p().canvas, veil::SCRIM))
                .radius(space::XS)
                .px(space::MD)
                .py(space::XS),
        )
}

/// The title the card offers, and in how many seconds it plays by itself. It is offered whether or
/// not Auto Play is on: with it off, it only plays when it is asked for.
fn up_next<'a>(
    s: &'a DesktopState,
    tel: &PlaybackTelemetry,
) -> Option<(&'a MediaItem, Option<u64>)> {
    let details = &s.cinema.details;
    let countdown = details.countdown(tel);
    if s.in_room() {
        let next = s.cinema.offered_to_room(tel)?;
        return Some((next, countdown.filter(|_| s.prefs.auto_play)));
    }
    // The next song simply follows, as it does on a record.
    if tel.media_kind == MediaKind::Music || !details.is_ending(tel) {
        return None;
    }
    let next = s.cinema.next(true)?;
    let plays_by_itself = s.cinema.next(s.prefs.auto_play).is_some();
    Some((next, countdown.filter(|_| plays_by_itself)))
}

/// Skip buttons while an intro or the credits play, and the title that plays next.
fn prompts(s: &DesktopState, tel: &PlaybackTelemetry) -> Vec<El> {
    let details = &s.cinema.details;
    let mut prompts = vec![];
    for (kind, key, label) in [
        ("intro", "skip-intro", "Skip Intro"),
        ("credits", "skip-credits", "Skip Credits"),
        ("commercial", "skip-commercial", "Skip Commercial"),
    ] {
        // The card that leads to the next title takes the place of the way past the credits.
        let is_led_on = kind == "credits" && up_next(s, tel).is_some();
        if let Some(end) = details
            .marker_end(kind, tel.position_ms)
            .filter(|_| !is_led_on)
        {
            let skip = button(key, label, None, Tone::Secondary, move |s| {
                s.seek(SeekTarget::Absolute(end))
            });
            prompts.push(
                floating(skip.h(space::XL + space::MD), tokens::tile_radius()).pin(
                    None,
                    None,
                    Some(PAD),
                    Some(CONTROLS_H),
                ),
            );
        }
    }
    if let Some((next, countdown)) = up_next(s, tel) {
        prompts.push(up_next_card(s, &Metadata::from(next), countdown).pin(
            None,
            None,
            Some(PAD),
            Some(CONTROLS_H),
        ));
    }
    prompts
}

fn up_next_card(s: &DesktopState, next: &Metadata, countdown: Option<u64>) -> El {
    let is_opening = s.in_room() && s.cinema.next_episode.card == Card::Opening;
    let play = button("next-play", "Play Now", None, Tone::Primary, |s| {
        s.send(Command::Next)
    });
    let play = if is_opening { busy(play) } else { play };
    let dismiss = button("next-dismiss", "Dismiss", None, Tone::Quiet, |s| {
        s.send(Command::Dismiss)
    });
    let (title, detail) = match next.episode_code() {
        Some(code) => (
            format!("{code} · {}", next.title),
            next.grandparent_title.clone(),
        ),
        None => (next.title.clone(), next.year.map(|year| year.to_string())),
    };
    let small = |line: String| {
        text(line)
            .font(font(TypeRole::Overline, 0.0))
            .color(c(p().text_secondary))
            .truncate()
    };
    floating(
        col()
            .key("up-next")
            .role("dialog")
            .label(format!("Up next, {}", up_next_line(next)))
            .w(UP_NEXT_W)
            .padding(space::LG)
            .gap(space::MD),
        tokens::sheet_radius(),
    )
    .child(
        col()
            .w_full()
            .gap(space::XS)
            .child(small("Up Next".into()))
            .child(
                text(title)
                    .font(font(TypeRole::Body, 200.0))
                    .color(c(p().text_primary))
                    .wrap()
                    .max_lines(2),
            )
            .children(detail.map(small)),
    )
    .children(countdown.filter(|_| !is_opening).map(|seconds| {
        col()
            .key("up-next-countdown")
            .role("timer")
            .label(format!("Playing in {seconds} seconds"))
            .w_full()
            .gap(space::SM)
            .child(small(format!("Playing in {seconds} s")))
            .child(progress_bar(
                crate::metadata::percent(seconds * 1000, PlaybackDetails::COUNTDOWN_MS),
                row()
                    .w_full()
                    .radius(PILL)
                    .clip_rounded(space::XS / 2.0)
                    .fill(a(p().text_primary, veil::RAISED)),
                p().text_primary,
            ))
    }))
    .child(
        row()
            .w_full()
            .items_center()
            .gap(space::SM)
            .child(play.grow(1.0))
            .children((!is_opening).then_some(dismiss)),
    )
}

/// Whether the page has a player bar under it: one left open behind the library, or one in a
/// window of its own.
pub(super) fn has_dock(s: &DesktopState) -> bool {
    s.is_docked()
        || s.player_open()
        || (!s.is_live() && s.show_transport_overlay && s.screen != crate::state::Screen::Settings)
}

/// What is playing, under the page. Pressing its title returns to the player.
pub(super) fn dock(s: &DesktopState) -> El {
    let (playing, tel) = s
        .player
        .clone()
        .unwrap_or_else(|| (s.active_title.clone(), s.video.telemetry()));
    let playing = s.live_now().map_or(playing, |live| live.title);
    let known = s.cinema.details.item.as_deref().cloned();
    let item = known.or_else(|| {
        let mut items = s.shelves.iter().flat_map(|shelf| &shelf.items);
        items
            .find(|item| item.key() == tel.media_key)
            .map(Metadata::from)
    });
    let song_line = item.as_ref().and_then(Metadata::song_line);
    let thumb_w = if tel.media_kind == MediaKind::Music {
        DOCK_THUMB_H
    } else {
        DOCK_THUMB_H * primitive::TILE_STILL.w as f32 / primitive::TILE_STILL.h as f32
    };
    let thumb = match (s.is_live(), item) {
        (true, Some(item)) => art_box(&item_art(s, &item, ArtSlot::Tile), thumb_w, DOCK_THUMB_H)
            .key("transport-artwork")
            .role("img")
            .label("Now Playing Artwork"),
        (true, None) => art_box(
            &Art::Missing(kind_icon(tel.media_kind)),
            thumb_w,
            DOCK_THUMB_H,
        ),
        (false, _) => el()
            .key("video-surface")
            .role("img")
            .label("Active Video Surface")
            .size(thumb_w, DOCK_THUMB_H)
            .radius(tokens::tile_radius())
            .clip_rounded(tokens::tile_radius())
            .native_surface(s.video.native_surface(), SurfaceFit::Fill),
    };
    let detail = if s.in_lobby() {
        "Watch Together lobby".to_owned()
    } else if s.others_went_on_to().is_some() {
        "Watch Together · The others have gone on".to_owned()
    } else if s.in_room() {
        format!("Watch Together · {}", s.room.sync_status())
    } else if s.is_offline() {
        "Offline".to_owned()
    } else if let Some(line) = song_line {
        line
    } else if let Some(server) = &s.server_name {
        format!("On {server}")
    } else {
        "Playing".to_owned()
    };
    let about = format!("{playing}, {detail}");
    let mut info = side().gap(space::MD).child(thumb).child(
        col()
            .shrink()
            .min_w(0.0)
            .gap(space::LINE)
            .child(
                text(playing)
                    .font(font(TypeRole::Caption, 100.0))
                    .color(c(p().text_primary))
                    .truncate(),
            )
            .child(
                text(detail)
                    .font(font(TypeRole::Overline, 0.0))
                    .color(c(p().text_secondary))
                    .truncate(),
            ),
    );
    if s.is_docked() {
        let label = if s.in_lobby() {
            "Return to the lobby"
        } else {
            "Return to the player"
        };
        info = info
            .key("transport-expand")
            .role("button")
            .label(format!("{label}: {about}"))
            .help(label)
            .focusable(true)
            .on_press(DesktopState::expand_player);
    }
    let end = side()
        .justify_end()
        .gap(space::SM)
        .children(queue_button(s))
        .child(transport_button(s, TransportControl::ToggleMute))
        .child(volume(s))
        // Only a room has anybody to show.
        .children(
            (s.in_room() || !s.is_live())
                .then(|| transport_button(s, TransportControl::ToggleRoom)),
        )
        .children((s.is_docked() && !s.in_room()).then(|| {
            icon_control(
                "transport-close",
                "Close player",
                &ICON_CLOSE,
                space::LG,
                DesktopState::close_player,
            )
        }));
    let bar = row().w_full().items_center().gap(space::MD).child(info);
    // A lobby has nothing to pause or seek yet.
    let bar = if s.in_lobby() {
        bar
    } else {
        bar.child(transport(s)).child(end)
    };
    floating(
        col()
            .key("multiplex-transport")
            .role("region")
            .label("Transport Player")
            .w_full()
            .px(space::LG)
            .py(space::MD)
            .gap(space::SM),
        space::MD,
    )
    .children((!s.in_lobby()).then(|| position(s, &tel)))
    .child(bar)
}
