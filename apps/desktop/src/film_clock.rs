//! Puts an HLS stream from Plex on the film's own clock.
//!
//! GStreamer's HLS demuxer takes the playlist's word for where a piece starts. A server that keeps
//! the video as it is can only cut it at some pictures, and still lists even pieces, so after every
//! seek the position would be seconds off, and with it subtitles, the saved place and everybody else
//! in a room. The time stamps inside the pieces are right, so what the MPEG-TS demuxer makes of them
//! is moved to where they say it belongs.
use gstreamer::{self as gst, ClockTime, prelude::*};
use std::{
    collections::HashMap,
    sync::{Arc, Mutex, MutexGuard},
};

/// Plex starts the time stamps of every film here, so that none is ever below zero.
const STAMPS_FROM: ClockTime = ClockTime::from_seconds(10);
/// Pictures that can start a piece are never further apart. A stream that seems to be off by more
/// has another clock.
const FURTHEST: ClockTime = ClockTime::from_seconds(60);
/// Sound and picture of a piece start within this of each other.
const SKEW: ClockTime = ClockTime::from_mseconds(500);

const PACKET: usize = 188;

/// A seek as the demuxer gets it, and where playback is to begin. They differ when the playlist
/// names the wrong piece for that place.
#[derive(Clone, Copy)]
pub(crate) struct Aim {
    pub ask: ClockTime,
    pub begin: ClockTime,
}

#[derive(Default)]
struct State {
    /// Whether what plays is a film or an episode in HLS. Live TV and music keep their own clock.
    is_film: bool,
    aim: Option<Aim>,
    /// Where the pieces that arrive now begin to play.
    begin: Option<ClockTime>,
    /// Where the playlist says that the first of them starts, until its first picture is seen.
    listed: Option<ClockTime>,
    /// Nanoseconds from the playlist's clock to the film's.
    shift: i64,
    /// A better aim, if the first picture came after the place that was asked for.
    better: Option<Aim>,
}

/// Shared by a player and the probes on its demuxers.
#[derive(Clone, Default)]
pub(crate) struct FilmClock(Arc<Mutex<State>>);

impl FilmClock {
    fn state(&self) -> MutexGuard<'_, State> {
        self.0.lock().unwrap_or_else(|e| e.into_inner())
    }

    pub fn opens(&self, is_film: bool) {
        *self.state() = State {
            is_film,
            ..State::default()
        };
    }

    /// To be called before the pipeline is told to seek.
    pub fn aims(&self, aim: Aim) {
        self.state().aim = Some(aim);
    }

    /// Where to seek again, once a seek has landed after the place it was meant for.
    pub fn better_aim(&self) -> Option<Aim> {
        self.state().better.take()
    }

    /// Corrects what `demuxer` makes of the stream, if it is one for MPEG-TS.
    pub fn follow(&self, demuxer: &gst::Element) {
        if demuxer
            .factory()
            .is_none_or(|made| made.name() != "tsdemux")
        {
            return;
        }
        let Some(sink) = demuxer.static_pad("sink") else {
            return;
        };
        let kinds = gst::PadProbeType::BUFFER
            | gst::PadProbeType::EVENT_DOWNSTREAM
            | gst::PadProbeType::EVENT_FLUSH;
        let clock = self.clone();
        sink.add_probe(kinds, move |_, info| {
            if let Some(buffer) = info.buffer() {
                clock.state().arrives(buffer);
            } else if let Some(event) = info.event_mut() {
                clock.state().hears(event);
            }
            gst::PadProbeReturn::Ok
        });
        let clock = self.clone();
        demuxer.connect_pad_added(move |_, pad| {
            let clock = clock.clone();
            let is_video = pad.name().starts_with("video");
            let kinds = gst::PadProbeType::BUFFER | gst::PadProbeType::EVENT_DOWNSTREAM;
            pad.add_probe(kinds, move |_, info| {
                let mut state = clock.state();
                if let Some(buffer) = info.buffer_mut() {
                    state.corrects(buffer, is_video);
                } else if let Some(event) = info.event_mut()
                    && state.shift != 0
                    && let gst::EventView::Gap(gap) = event.view()
                {
                    let (at, duration) = gap.get();
                    *event = gst::event::Gap::builder(moved(at, state.shift))
                        .duration(duration)
                        .seqnum(event.seqnum())
                        .build();
                }
                gst::PadProbeReturn::Ok
            });
        });
    }
}

fn moved(time: ClockTime, shift: i64) -> ClockTime {
    ClockTime::from_nseconds(time.nseconds().saturating_add_signed(shift))
}

impl State {
    fn hears(&mut self, event: &mut gst::Event) {
        match event.view() {
            gst::EventView::FlushStop(_) => {
                self.shift = 0;
                self.listed = None;
                self.better = None;
            }
            gst::EventView::Segment(segment) => {
                let Some(segment) = segment.segment().downcast_ref::<ClockTime>() else {
                    return;
                };
                self.begin = segment.start();
                if let Some(aim) = self.aim
                    && aim.ask != aim.begin
                    && segment.start() == Some(aim.ask)
                {
                    let mut segment = segment.clone();
                    segment.set_start(aim.begin);
                    segment.set_time(aim.begin);
                    segment.set_position(aim.begin);
                    self.begin = Some(aim.begin);
                    *event = gst::event::Segment::builder(&segment)
                        .seqnum(event.seqnum())
                        .build();
                }
            }
            _ => {}
        }
    }

    /// The HLS demuxer gives a time only to the first piece after a seek or a break. Those after it
    /// follow by their own time stamps.
    fn arrives(&mut self, buffer: &gst::Buffer) {
        let Some(listed) = buffer.pts().filter(|_| self.is_film) else {
            return;
        };
        self.shift = 0;
        self.listed = None;
        let Some(stamps) = buffer
            .map_readable()
            .ok()
            .and_then(|data| Stamps::of(&data))
        else {
            return;
        };
        // Sound can begin a little before the film does.
        let is_plex = stamps.first + SKEW >= STAMPS_FROM;
        if !is_plex || stamps.first.absdiff(listed + STAMPS_FROM) > FURTHEST {
            return;
        }
        // The MPEG-TS demuxer puts the clock of the piece at `listed`, not its first picture.
        let belongs = i64::try_from(stamps.clock.nseconds()).ok();
        let shift = belongs.and_then(|clock| {
            clock
                .checked_sub_unsigned(STAMPS_FROM.nseconds())?
                .checked_sub_unsigned(listed.nseconds())
        });
        if let Some(shift) = shift {
            self.shift = shift;
            self.listed = Some(listed);
        }
    }

    fn corrects(&mut self, buffer: &mut gst::Buffer, is_video: bool) {
        if self.shift != 0 {
            let (pts, dts) = (buffer.pts(), buffer.dts());
            let buffer = buffer.make_mut();
            buffer.set_pts(pts.map(|at| moved(at, self.shift)));
            buffer.set_dts(dts.map(|at| moved(at, self.shift)));
        }
        if is_video
            && let Some(at) = buffer.pts()
            && let Some(listed) = self.listed.take()
            && let Some(begin) = self.begin
            && at > begin + SKEW
        {
            // The place is in the piece before. The first one has none.
            self.better = listed
                .checked_sub(ClockTime::MSECOND)
                .map(|ask| Aim { ask, begin });
        }
    }
}

/// The times at the beginning of an MPEG-TS piece.
#[derive(Debug, PartialEq)]
struct Stamps {
    /// The first reference for the clock.
    clock: ClockTime,
    /// The earliest of the first time stamps of its tracks.
    first: ClockTime,
}

impl Stamps {
    fn of(piece: &[u8]) -> Option<Self> {
        let mut clock = None;
        let mut firsts = HashMap::new();
        for packet in piece.as_chunks::<PACKET>().0 {
            let &[0x47, high, low, flags, extra, ..] = packet else {
                return None;
            };
            let has_extra = flags & 0x20 != 0;
            if has_extra
                && clock.is_none()
                && extra >= 7
                && let &[_, _, _, _, _, has, a, b, c, d, e, ..] = packet
                && has & 0x10 != 0
            {
                let ticks = [a, b, c, d]
                    .into_iter()
                    .fold(0, |sum, v| sum << 8 | u64::from(v));
                clock = Some(ticks << 1 | u64::from(e >> 7));
            }
            let starts_here = high & 0x40 != 0 && flags & 0x10 != 0;
            let content = if has_extra { 5 + usize::from(extra) } else { 4 };
            if starts_here
                && let Some(&[0, 0, 1, _, _, _, _, has, _, a, b, c, d, e, ..]) =
                    packet.get(content..)
                && has & 0x80 != 0
            {
                let ticks = u64::from(a & 0x0e) << 29
                    | u64::from(b) << 22
                    | u64::from(c & 0xfe) << 14
                    | u64::from(d) << 7
                    | u64::from(e >> 1);
                firsts.entry((high & 0x1f, low)).or_insert(ticks);
            }
        }
        let time = |ticks: u64| ClockTime::from_nseconds(ticks * 100_000 / 9);
        Some(Self {
            clock: time(clock?),
            first: time(firsts.into_values().min()?),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MS: u64 = 90;

    /// A packet with a clock, or with the beginning of a picture or some sound.
    fn packet(track: u8, clock: Option<u64>, stamp: Option<u64>) -> [u8; PACKET] {
        let mut packet = [0xff; PACKET];
        let start = if stamp.is_some() { 0x41 } else { 0x01 };
        packet[..4].copy_from_slice(&[0x47, start, track, 0x30]);
        packet[4] = 7;
        packet[5] = 0;
        if let Some(ticks) = clock {
            packet[5] = 0x10;
            packet[6..11].copy_from_slice(&(ticks << 7).to_be_bytes()[3..]);
        }
        if let Some(t) = stamp {
            let bits = |shift: u32| (t >> shift).to_be_bytes()[7];
            let head = [0, 0, 1, 0xe0, 0, 0, 0x80, 0x80, 5];
            packet[12..21].copy_from_slice(&head);
            packet[21..26].copy_from_slice(&[
                0x21 | (bits(29) & 0x0e),
                bits(22),
                bits(14) | 1,
                bits(7),
                bits(0) << 1 | 1,
            ]);
        }
        packet
    }

    #[test]
    fn a_piece_says_when_it_starts() {
        // Past 2^32 ticks, where the highest bits count.
        let hours = 14 * 3_600_000;
        let piece = [
            packet(0, Some((hours + 5_000) * MS), Some((hours + 10_080) * MS)),
            packet(1, None, Some((hours + 10_010) * MS)),
            packet(0, Some((hours + 6_000) * MS), Some((hours + 9_000) * MS)),
        ];
        let stamps = Stamps {
            clock: ClockTime::from_mseconds(hours + 5_000),
            first: ClockTime::from_mseconds(hours + 10_010),
        };
        assert_eq!(Stamps::of(&piece.concat()), Some(stamps));
        assert_eq!(Stamps::of(&piece[1]), None);
        assert_eq!(Stamps::of(&[0; PACKET]), None);
    }

    #[test]
    fn only_a_film_from_plex_is_moved() -> Result<(), gst::glib::Error> {
        gst::init()?;
        let shift = |is_film, listed_ms, first_ms: u64| {
            let piece = packet(0, Some((first_ms - 1_000) * MS), Some(first_ms * MS));
            let mut buffer = gst::Buffer::from_slice(piece);
            if let Some(buffer) = buffer.get_mut() {
                buffer.set_pts(ClockTime::from_mseconds(listed_ms));
            }
            let mut state = State {
                is_film,
                ..State::default()
            };
            state.arrives(&buffer);
            state.shift / 1_000_000
        };
        // Starts at 34 s and not at 40 s. The clock of the piece is a second behind.
        assert_eq!(shift(true, 40_000, 44_000), -7_000);
        assert_eq!(shift(false, 40_000, 44_000), 0);
        // FFmpeg's own beginning, and a clock that has nothing to do with the film.
        assert_eq!(shift(true, 0, 1_400), 0);
        assert_eq!(shift(true, 40_000, 900_000), 0);
        Ok(())
    }
}
