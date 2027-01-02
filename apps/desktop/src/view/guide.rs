//! Live TV: channels down the side, hours across the top, and a line at the current time.
use gstreamer::glib;
use mpx_core_rs::GuideWindow;
use mpx_protocol::{EpgAiring, LiveTvChannel, MediaItem};
use mpx_tokens::TypeRole;
use rune::{El, SurfaceFit, col, el, icon, row, text};

use super::{
    ART, a, blank, browse, c,
    controls::{Art, Tone, button, card_shadow},
    font,
    icons::*,
    note, rows_past_window, server_skeleton, skeleton, spinner,
};
use crate::{
    artwork::{ArtSlot, ArtSource, Ink},
    state::{DesktopState, GUIDE_HOURS},
    tokens::{self, palette as p, space, veil, with_palette},
};

const CHANNEL_W: f32 = space::XL * 10.0;
const ROW_H: f32 = space::XL * 2.0 + space::LG;
const HEADER_H: f32 = space::XL + space::SM;
/// Every channel's logo has a box of this size, whatever its own shape.
const LOGO_W: f32 = space::XL * 3.0;
const LOGO_H: f32 = space::XL * 2.0;
/// Programs narrower than this share of the grid have no room to be seen or pressed.
const MIN_SPAN: f32 = 0.003;

/// A moment on the viewer's own clock.
fn local(at: u64) -> Option<glib::DateTime> {
    glib::DateTime::from_unix_local(i64::try_from(at).ok()?).ok()
}

/// `1:00 AM`.
fn clock(at: u64) -> String {
    let time = local(at).and_then(|time| time.format("%-I:%M %p").ok());
    time.map(Into::into).unwrap_or_default()
}

/// The channels of the guide that is open.
fn channels(s: &DesktopState) -> impl Iterator<Item = &LiveTvChannel> {
    let shelf = s.shelves.get(s.selection.0).into_iter();
    shelf
        .flat_map(|shelf| &shelf.items)
        .filter_map(|item| match item {
            MediaItem::LiveTv(channel) => Some(channel),
            _ => None,
        })
}

pub(super) fn page(s: &DesktopState, width: f32) -> El {
    let now = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |since| since.as_secs());
    let offset = local(now).map_or(0, |time| time.utc_offset().as_seconds());
    let window = GuideWindow::new(now, offset, GUIDE_HOURS);
    let count = channels(s).count();
    let is_waiting = s.awaited_server().is_some();
    let body = if count == 0 && (is_waiting || s.is_reading_guide()) {
        guide_skeleton(s)
    } else if count == 0 {
        unavailable(s)
    } else {
        col()
            .w_full()
            .gap(space::LG)
            .child(grid(count, window, now, width))
            .children((s.guide.is_empty() && !is_waiting).then(|| unavailable(s)))
    };
    browse::scroller(
        el().key("tv-guide")
            .role("region")
            .label("TV guide")
            .w_full()
            .px(browse::INSET)
            .child(body),
    )
}

/// The guide. There can be hundreds of channels, and only those in view are built.
fn grid(count: usize, window: GuideWindow, now: u64, width: f32) -> El {
    let track = width - CHANNEL_W - space::LINE * 2.0;
    let line = || a(p().text_primary, veil::SOFT);
    let hour_w = track / GUIDE_HOURS as f32;
    let hours = row()
        .h(HEADER_H)
        .children(window.hours().enumerate().map(|(i, hour)| {
            let cell = row().w(hour_w).h_full().items_center().pl(space::SM).child(
                text(clock(hour))
                    .font(font(TypeRole::Caption, 100.0))
                    .color(c(p().text_secondary)),
            );
            if i == 0 {
                cell
            } else {
                cell.child(
                    el().pin(Some(0.0), Some(0.0), None, Some(0.0))
                        .w(space::LINE)
                        .fill(line()),
                )
            }
        }));
    // Here rather than on the line at the current time, where it would cover the hours.
    let clock = el().w(CHANNEL_W).h(HEADER_H).center().child(
        text(format!("Now {}", clock(now)))
            .key("guide-clock")
            .label(format!("Now {}", clock(now)))
            .font(font(TypeRole::Caption, 200.0))
            .color(c(p().text_primary)),
    );
    let palette = p();
    let now_x = window.now(now).map(|at| at * track);
    let lineup = col()
        .key("guide-channels")
        .w_full()
        .virtual_grid_cols(1)
        .virtual_grid(
            count,
            (CHANNEL_W + space::LINE + track, ROW_H),
            |_: &DesktopState, i| format!("guide-row-{i}").into(),
            // Rows are built after the page, once its palette is no longer set.
            move |s: &DesktopState, i| {
                with_palette(palette, || match channels(s).nth(i) {
                    Some(channel) => lane(s, channel, window, track, now_x),
                    None => el(),
                })
            },
        );
    let mut guide = col()
        .key("guide-grid")
        .role("grid")
        .label("Programs by channel and hour")
        .w_full()
        .pb(space::XS)
        .radius(space::MD)
        .fill(c(p().surface1))
        .border(space::LINE, line())
        .clip_rounded(space::MD)
        .child(
            el().pin(Some(0.0), Some(0.0), None, Some(0.0))
                .w(CHANNEL_W)
                .fill(a(p().surface3, veil::TRACK)),
        )
        .child(
            el().pin(Some(CHANNEL_W), Some(0.0), None, Some(0.0))
                .w(space::LINE)
                .fill(line()),
        )
        .child(row().gap(space::LINE).child(clock).child(hours))
        .child(lineup);
    if let Some(at) = window.now(now) {
        guide = guide.child(now_knob(CHANNEL_W + space::LINE + at * track));
    }
    card_shadow(guide)
}

/// One channel and what it has on.
fn lane(
    s: &DesktopState,
    channel: &LiveTvChannel,
    window: GuideWindow,
    track: f32,
    now_x: Option<f32>,
) -> El {
    let airings = s.guide.iter();
    let airings = airings.filter(|airing| airing.channel_key == channel.channel_key);
    let tuning = s.tuning.as_ref() == Some(&channel.channel_key);
    let state = (tuning, s.is_reading_guide());
    row()
        .gap(space::LINE)
        .child(channel_button(s, channel).w(CHANNEL_W))
        .child(programs(channel, airings, window, track, now_x, state))
}

/// Marks the current time under the hours. It never takes a press.
fn now_knob(x: f32) -> El {
    let knob = space::SM;
    el().key("guide-now")
        .pin(
            Some(x - knob / 2.0),
            Some(HEADER_H - knob / 2.0),
            None,
            None,
        )
        .size(knob, knob)
        .radius(super::PILL)
        .inert()
        .fill(c(p().accent))
}

/// Room a program's title takes at the top of its cell.
const WORDS_H: f32 = space::XL + space::XS;

/// The line down from [`now_knob`], one piece for each program or empty lane it crosses.
fn now_line(x: f32, top: f32) -> El {
    el().pin(Some(x - space::LINE), Some(top), None, Some(0.0))
        .w(space::LINE * 2.0)
        .inert()
        .fill(c(p().accent))
}

fn channel_button(s: &DesktopState, channel: &LiveTvChannel) -> El {
    let logo = channel.artwork.thumb.as_deref().filter(|_| s.is_live());
    let logo = logo.map(|path| {
        browse::wanted(
            s,
            &channel.channel_key,
            mpx_protocol::MediaKind::LiveTv,
            ArtSlot::Tile,
            path,
            ArtSource::Server,
        )
    });
    let ground = match s.art.ink(&channel.channel_key, ArtSlot::Tile) {
        Some(Ink::Dark) => ART.text_primary,
        Some(Ink::Light) => ART.surface3,
        None => p().surface3,
    };
    let plate = el()
        .size(LOGO_W, LOGO_H)
        .radius(space::XS)
        .center()
        .fill(c(ground));
    let logo = match logo {
        Some(Art::Image(pixels)) => plate
            .padding(space::XS)
            .child(el().w_full().h_full().pixels_fit(&pixels, SurfaceFit::Fit)),
        _ => plate.px(space::XS).child(
            text(if channel.call_sign.is_empty() {
                channel.number.clone()
            } else {
                channel.call_sign.clone()
            })
            .font(font(TypeRole::Caption, 300.0))
            .color(c(p().text_secondary))
            .truncate(),
        ),
    };
    let key = channel.channel_key.clone();
    row()
        .key(format!("channel-{}", channel.channel_key))
        .role("button")
        .label(format!(
            "Watch {}, channel {}",
            channel.title, channel.number
        ))
        .focusable(true)
        .on_press(move |s: &mut DesktopState| s.tune(&key))
        .w_full()
        .h(ROW_H)
        .items_center()
        .gap(space::MD)
        .px(space::MD)
        .hover(a(p().text_primary, veil::FAINT))
        .child(logo)
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .child(
                    text(channel.title.clone())
                        .font(font(TypeRole::Caption, 100.0))
                        .color(c(p().text_primary))
                        .truncate(),
                )
                .child(
                    text(format!("Channel {}", channel.number))
                        .font(font(TypeRole::Overline, 0.0))
                        .color(c(p().text_secondary))
                        .truncate(),
                ),
        )
}

fn programs<'a>(
    channel: &LiveTvChannel,
    airings: impl Iterator<Item = &'a EpgAiring>,
    window: GuideWindow,
    track: f32,
    now_x: Option<f32>,
    (tuning, is_coming): (bool, bool),
) -> El {
    let shown: Vec<_> = airings
        .filter_map(|airing| {
            let span = window.place(airing.starts_at_ms / 1000, airing.ends_at_ms / 1000)?;
            (span.width >= MIN_SPAN).then_some((airing, span))
        })
        .collect();
    let lane = el().w(track).h(ROW_H);
    // The listings of the last time are over, and the new ones on their way.
    if shown.is_empty() && is_coming {
        let blank = blank(el().w_full().h_full().radius(space::XS));
        return lane.padding(space::LINE * 2.0).child(skeleton(blank));
    }
    if shown.is_empty() {
        return lane.padding(space::LINE * 2.0).child(
            el().w_full()
                .h_full()
                .radius(space::XS)
                .center()
                .fill(a(p().surface3, veil::GLASS))
                .child(note("No programming scheduled")),
        );
    }
    lane.children(now_x.map(|x| now_line(x, 0.0)))
        .children(shown.into_iter().map(|(airing, span)| {
            let code = airing
                .season_number
                .zip(airing.episode_number)
                .map(|(season, episode)| super::episode_code(season, episode));
            let times = format!(
                "{} to {}",
                clock(airing.starts_at_ms / 1000),
                clock(airing.ends_at_ms / 1000)
            );
            let about = [
                Some(airing.title.clone()),
                airing.subtitle.clone(),
                code.clone(),
                Some(times),
            ]
            .into_iter()
            .flatten()
            .collect::<Vec<_>>()
            .join(", ");
            let key = channel.channel_key.clone();
            let gap = space::LINE * 2.0;
            let left = span.left * track + gap;
            let w = (span.width * track - gap * 2.0).max(gap);
            let now = now_x.map(|x| x - left).filter(|x| (0.0..w).contains(x));
            // What is on now stands out from what comes later.
            let (ink, rest, hover) = if now.is_some() {
                (p().text_primary, veil::RAISED, veil::TRACK)
            } else {
                (p().text_secondary, veil::FAINT, veil::SOFT)
            };
            let ink = c(ink);
            col()
                .key(format!("airing-{}", airing.airing_id))
                .role("button")
                .label(about.clone())
                .help(about)
                .focusable(true)
                .on_press(move |s: &mut DesktopState| s.tune(&key))
                .pin(Some(left), Some(gap), None, Some(gap))
                .w(w)
                .min_w(0.0)
                .clip_rounded(space::XS)
                .radius(space::XS)
                .padding(space::SM)
                // Solid, so that the line behind does not strike through the title.
                .fill(tokens::mix(p().surface1, p().text_primary, rest))
                .hover_fill(tokens::mix(p().surface1, p().text_primary, hover))
                // It starts below the title, which it would strike through.
                .children(now.map(|x| now_line(x, WORDS_H)))
                .child(
                    text(airing.title.clone())
                        .font(font(TypeRole::Caption, 200.0))
                        .color(ink)
                        .truncate(),
                )
                .children(code.map(|code| {
                    text(code)
                        .font(font(TypeRole::Overline, 0.0))
                        .color(ink)
                        .truncate()
                }))
                .children((tuning && airing.is_live).then(|| {
                    el().pin(Some(0.0), Some(0.0), Some(0.0), Some(0.0))
                        .center()
                        .label(format!("Tuning {}", channel.title))
                        .child(spinner(space::XL).color(ink))
                }))
        }))
}

/// Channels beside their programs, before the server has listed any.
fn guide_skeleton(s: &DesktopState) -> El {
    let lane = || blank(el().h_full().radius(tokens::tile_radius()));
    let rows = (0..rows_past_window(ROW_H)).map(|_| {
        row()
            .w_full()
            .h(ROW_H)
            .py(space::XS)
            .gap(space::SM)
            .child(lane().w(CHANNEL_W))
            .child(lane().grow(1.0))
            .child(lane().grow(2.0))
    });
    let guide = col().key("guide-waiting").w_full().pt(HEADER_H);
    server_skeleton(s, "the guide", guide.children(rows))
}

fn unavailable(s: &DesktopState) -> El {
    let reading = s.is_reading_guide();
    let refresh = button(
        "guide-refresh",
        "Refresh guide",
        Some(&ICON_REFRESH),
        Tone::Secondary,
        DesktopState::reload_guide,
    );
    row()
        .key("guide-unavailable")
        .role("status")
        .w_full()
        .items_center()
        .gap(space::LG)
        .padding(space::LG)
        .radius(tokens::tile_radius())
        .fill(a(p().surface3, veil::TRACK))
        .border(space::LINE, a(p().text_primary, veil::SOFT))
        .child(if reading {
            spinner(space::LG).color(c(p().text_secondary))
        } else {
            icon(&ICON_RADIO, space::LG).color(c(p().text_secondary))
        })
        .child(
            col()
                .grow(1.0)
                .min_w(0.0)
                .child(
                    text(if reading {
                        "Reading the guide"
                    } else {
                        "Guide data unavailable"
                    })
                    .font(font(TypeRole::Body, 100.0))
                    .color(c(p().text_primary)),
                )
                .child(note(if s.live_unread {
                    "Your Plex server did not answer. Refresh the guide to ask it again."
                } else {
                    "Channels still play. Your Plex server refreshes its guide on its own schedule."
                })),
        )
        .children((!reading).then_some(refresh))
}

#[cfg(test)]
mod tests {
    use super::*;

    type TestResult = Result<(), Box<dyn std::error::Error>>;

    #[test]
    fn hours_read_as_a_twelve_hour_clock() -> TestResult {
        let hour = clock(1_700_000_000 - 1_700_000_000 % 3600);
        let (time, half) = hour.split_once(' ').ok_or("no half")?;
        assert!(matches!(half, "AM" | "PM"), "{hour}");
        assert!(!time.starts_with('0'), "{hour}");
        Ok(())
    }
}
