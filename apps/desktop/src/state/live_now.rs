//! What the channel playing has on, read from the guide.
use mpx_protocol::{EpgAiring, LiveTvChannel, MediaItem, MediaKind};

use super::DesktopState;
use crate::net::now_ms;

/// A listing longer than this fills a channel without a guide; it is not a program.
const LONGEST_PROGRAM_MS: u64 = 24 * 3_600_000;
/// Every stream runs a little behind its server; only a pause or a skip puts it this far back.
const PAUSED_BEHIND_MS: u64 = 60_000;

/// What `channel` shows at `at_ms`.
pub(crate) fn airing<'a>(
    guide: &'a [EpgAiring],
    channel: &str,
    at_ms: u64,
) -> Option<&'a EpgAiring> {
    guide.iter().find(|airing| {
        airing.channel_key == channel && airing.starts_at_ms <= at_ms && at_ms < airing.ends_at_ms
    })
}

/// `fresh`, with the programs that ended since `start_ms` and that it leaves out. Plex drops a
/// program from its guide once it is over, though its hour is still on screen.
pub(crate) fn refreshed(
    known: Vec<EpgAiring>,
    fresh: Vec<EpgAiring>,
    start_ms: u64,
    now_ms: u64,
) -> Vec<EpgAiring> {
    let mut guide: Vec<_> = known
        .into_iter()
        .filter(|old| {
            old.ends_at_ms <= now_ms
                && old.ends_at_ms > start_ms
                && !fresh.iter().any(|new| {
                    new.channel_key == old.channel_key
                        && new.starts_at_ms < old.ends_at_ms
                        && new.ends_at_ms > old.starts_at_ms
                })
        })
        .collect();
    guide.extend(fresh);
    guide
}

/// What a player says about a channel. Without the program's times nothing is said of its progress.
#[derive(Debug, PartialEq)]
pub(crate) struct LiveNow {
    pub title: String,
    pub detail: Option<String>,
    /// How far along the program is, out of 1, and what is left of it.
    pub progress: Option<(f32, u64)>,
    /// How far behind the broadcast a paused channel is.
    pub behind_ms: Option<u64>,
}

impl LiveNow {
    /// `channel` at `moment_ms` of its broadcast, seen at `now_ms`.
    ///
    /// `newest` says the player is as near live as it gets.
    fn of(
        channel: &LiveTvChannel,
        guide: &[EpgAiring],
        moment_ms: u64,
        now_ms: u64,
        newest: bool,
    ) -> Self {
        let name = format!("{} {}", channel.number, channel.title);
        let behind_ms =
            Some(now_ms.saturating_sub(moment_ms)).filter(|ms| !newest || *ms > PAUSED_BEHIND_MS);
        let Some(program) = airing(guide, &channel.channel_key, moment_ms) else {
            return Self {
                title: name,
                detail: None,
                progress: None,
                behind_ms,
            };
        };
        let length = program.ends_at_ms - program.starts_at_ms;
        let code = program
            .season_number
            .zip(program.episode_number)
            .map(|(season, episode)| crate::view::episode_code(season, episode));
        let detail = [Some(name), code, program.subtitle.clone()];
        Self {
            title: program.title.clone(),
            detail: Some(detail.into_iter().flatten().collect::<Vec<_>>().join(" · ")),
            progress: (length <= LONGEST_PROGRAM_MS).then(|| {
                let into = (moment_ms - program.starts_at_ms) as f32 / length as f32;
                (into, program.ends_at_ms - moment_ms)
            }),
            behind_ms,
        }
    }
}

impl DesktopState {
    pub(super) fn is_playing_live(&self) -> bool {
        let playing = self.player.as_ref();
        playing.is_some_and(|(_, tel)| tel.media_kind == MediaKind::LiveTv)
    }

    /// The channel playing and its program; `None` when what plays is not a channel.
    pub(crate) fn live_now(&self) -> Option<LiveNow> {
        let (_, tel) = self.player.as_ref().filter(|_| self.is_playing_live())?;
        let mut items = self.shelves.iter().flat_map(|shelf| &shelf.items);
        let channel = items.find_map(|item| match item {
            MediaItem::LiveTv(channel) if channel.channel_key == tel.media_key => Some(channel),
            _ => None,
        })?;
        let now = now_ms();
        // The stream's clock starts when it opens, and stands still while it is paused.
        let moment = self
            .cinema
            .live_since_ms
            .map_or(now, |since| (since + tel.position_ms).min(now));
        let newest = !tel.can_skip(super::SKIP_MS);
        Some(LiveNow::of(channel, &self.guide, moment, now, newest))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MINUTE: u64 = 60_000;

    fn program(title: &str, channel: &str, from: u64, to: u64) -> EpgAiring {
        EpgAiring {
            airing_id: title.into(),
            channel_key: channel.into(),
            title: title.into(),
            subtitle: Some("Pilot".into()),
            starts_at_ms: from * MINUTE,
            ends_at_ms: to * MINUTE,
            is_live: false,
            season_number: Some(3),
            episode_number: Some(4),
        }
    }

    fn channel() -> LiveTvChannel {
        LiveTvChannel {
            channel_key: "c".into(),
            number: "2".into(),
            call_sign: "SIT".into(),
            title: "Sitcoms".into(),
            is_hd: false,
            artwork: Default::default(),
            server_machine_id: String::new(),
        }
    }

    #[test]
    fn a_channel_shows_its_program_and_how_long_the_guide_says_is_left() {
        let guide = [program("A", "c", 0, 20), program("B", "c", 20, 45)];
        let live = LiveNow::of(&channel(), &guide, 5 * MINUTE, 5 * MINUTE, true);
        assert_eq!(live.title, "A");
        assert_eq!(live.detail.as_deref(), Some("2 Sitcoms · S3 · E4 · Pilot"));
        assert_eq!(live.progress, Some((0.25, 15 * MINUTE)));
        assert_eq!(live.behind_ms, None);
        // One ends on the dot, and the next has the screen.
        let next = LiveNow::of(&channel(), &guide, 20 * MINUTE, 20 * MINUTE, true);
        assert_eq!(next.title, "B");
        // Paused, it stays with the program it was paused in.
        let paused = LiveNow::of(&channel(), &guide, 19 * MINUTE, 23 * MINUTE, true);
        assert_eq!(
            (paused.title.as_str(), paused.behind_ms),
            ("A", Some(4 * MINUTE))
        );
    }

    #[test]
    fn without_real_times_nothing_is_claimed_to_be_left() {
        let bare = LiveNow::of(&channel(), &[], 0, 0, true);
        assert_eq!((bare.title.as_str(), bare.progress), ("2 Sitcoms", None));
        // A channel without a guide can be one listing that lasts two years.
        let filler = [program("Sitcoms", "c", 0, 1_000_000)];
        assert_eq!(
            LiveNow::of(&channel(), &filler, MINUTE, MINUTE, true).progress,
            None
        );
    }

    #[test]
    fn skipping_back_a_little_says_how_far() {
        let live = |newest| LiveNow::of(&channel(), &[], MINUTE - 24_000, MINUTE, newest);
        assert_eq!(live(true).behind_ms, None);
        assert_eq!(live(false).behind_ms, Some(24_000));
    }

    #[test]
    fn a_refresh_keeps_programs_that_just_ended_and_takes_corrections() {
        let known = || {
            vec![
                program("old", "c", 0, 10),
                program("a", "c", 10, 27),
                program("b", "c", 27, 40),
                program("x", "d", 18, 26),
            ]
        };
        let titles = |fresh| {
            let guide = refreshed(known(), vec![fresh], 18 * MINUTE, 28 * MINUTE);
            guide.into_iter().map(|a| a.title).collect::<Vec<_>>()
        };
        assert_eq!(titles(program("b2", "c", 27, 41)), ["a", "x", "b2"]);
        assert_eq!(titles(program("a2", "c", 10, 27)), ["x", "a2"]);
    }
}
