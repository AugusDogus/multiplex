//! Finds the place of a moment in an MPEG-TS recording.
//!
//! A TS file has no index and does not say how long it is. All it has is a clock, sent several times
//! a second along with the pictures. TV changes its bitrate all the time, so a byte guessed from the
//! bitrate can be minutes off. The clock can also start anywhere, runs over once in 26.5 hours, and
//! jumps where a tuner or a broadcaster started again.

use std::collections::BTreeMap;

pub const PACKET: usize = 188;
const SYNC: u8 = 0x47;
/// Ticks of the clock in a second.
pub const SECOND: u64 = 90_000;
/// The clock has 33 bits.
const OVERRUN: u64 = 1 << 33;
/// How much one look at the file reads. Holds several clock readings at any bitrate TV uses.
const LOOK: u64 = 256 * 1024;
/// A shorter look, for a search that takes several.
const GLANCE: u64 = 96 * 1024;
/// Close enough to the wanted time to go looking for a picture.
const NEAR: u64 = SECOND / 2;
/// Looks spread over the file at first. Between two of them a jump has little to hide behind, and
/// later searches start from what they show.
const SPREAD: u64 = 12;
/// Looks spent on finding jumps, and bytes read back for a picture to start from, before giving up.
const LOOKS: u32 = 80;
const FARTHEST_BACK: u64 = 16 * 1024 * 1024;

/// How far the clock ran from one reading to a later one.
fn between(from: u64, to: u64) -> u64 {
    to.wrapping_sub(from) & (OVERRUN - 1)
}

/// Whether the clock went backwards, or on by more than it can between two readings in a row.
pub fn jumps(from: u64, to: u64) -> bool {
    between(from, to) > SECOND
}

#[derive(Clone, Copy)]
pub struct Packet<'a>(&'a [u8]);

impl<'a> Packet<'a> {
    pub fn pid(self) -> u16 {
        u16::from_be_bytes([self.0[1] & 0x1f, self.0[2]])
    }
    /// Whether a new section or a new picture begins in this packet.
    fn begins(self) -> bool {
        self.0[1] & 0x40 != 0
    }
    /// The adaptation field, without its length.
    fn adaptation(self) -> &'a [u8] {
        if self.0[3] & 0x20 == 0 {
            return &[];
        }
        self.0.get(5..5 + usize::from(self.0[4])).unwrap_or(&[])
    }
    fn payload(self) -> &'a [u8] {
        let skip = if self.0[3] & 0x20 == 0 {
            4
        } else {
            5 + usize::from(self.0[4])
        };
        let has = self.0[3] & 0x10 != 0;
        self.0.get(skip..).filter(|_| has).unwrap_or(&[])
    }
    pub fn clock(self) -> Option<u64> {
        let field = self.adaptation();
        let bytes: [u8; 5] = field.get(1..6)?.try_into().ok()?;
        (field[0] & 0x10 != 0).then(|| {
            let high = u32::from_be_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]);
            u64::from(high) << 1 | u64::from(bytes[4] >> 7)
        })
    }
    /// When the picture that begins here is shown.
    pub fn picture(self) -> Option<u64> {
        let data = self.payload();
        let is_video = data.starts_with(&[0, 0, 1]) && matches!(data.get(3)?, 0xe0..=0xef);
        if !self.begins() || !is_video || data.get(7)? & 0x80 == 0 {
            return None;
        }
        let stamp = data.get(9..14)?;
        Some(
            u64::from(stamp[0] >> 1 & 7) << 30
                | u64::from(stamp[1]) << 22
                | u64::from(stamp[2] >> 1) << 15
                | u64::from(stamp[3]) << 7
                | u64::from(stamp[4] >> 1),
        )
    }
    /// Whether decoding can start with the picture that begins here.
    fn is_whole(self) -> bool {
        // Set by most muxers, and by few broadcasters.
        if self.adaptation().first().is_some_and(|f| f & 0x40 != 0) {
            return true;
        }
        let data = self.payload();
        let Some(data) = data
            .get(8)
            .and_then(|len| data.get(9 + usize::from(*len)..))
        else {
            return false;
        };
        let mut codes = data
            .windows(4)
            .filter(|w| w[..3] == [0, 0, 1])
            .map(|w| w[3]);
        match codes.next() {
            // MPEG-2: a sequence or a group of pictures begins, or just a picture.
            Some(0xb3 | 0xb8) => true,
            None | Some(0) => false,
            // H.264 and HEVC send their settings ahead of such a picture.
            Some(first) => std::iter::once(first)
                .chain(codes)
                .any(|code| code & 0x1f == 7 || code == 0x40),
        }
    }
    /// The first table of a program list names where the table of its streams is sent.
    fn streams_table(self) -> Option<u16> {
        let data = self.payload();
        let section = data.get(1 + usize::from(*data.first()?)..)?;
        section
            .get(8..)?
            .as_chunks::<4>()
            .0
            .iter()
            .find_map(|entry| {
                let program = u16::from_be_bytes([entry[0], entry[1]]);
                (program != 0).then(|| u16::from_be_bytes([entry[2] & 0x1f, entry[3]]))
            })
    }
}

/// The packets in `data` with their offsets, wherever the first one begins.
pub fn packets(data: &[u8]) -> impl Iterator<Item = (usize, Packet<'_>)> {
    let mut at = 0;
    std::iter::from_fn(move || {
        while at + PACKET <= data.len() {
            // The byte that begins a packet also turns up inside one, so look at the next two.
            let begins = |at: usize| data.get(at).is_none_or(|byte| *byte == SYNC);
            if data[at] == SYNC && begins(at + PACKET) && begins(at + 2 * PACKET) {
                let packet = Packet(&data[at..at + PACKET]);
                at += PACKET;
                return Some((at - PACKET, packet));
            }
            at += 1;
        }
        None
    })
}

pub fn is_recording(data: &[u8]) -> bool {
    data.len() >= 3 * PACKET && [0, 1, 2].iter().all(|i| data[i * PACKET] == SYNC)
}

/// The clock as read at one place in the file.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Reading {
    pub at: u64,
    pub clock: u64,
}

/// A stretch in which the clock runs on without a jump.
#[derive(Clone, Copy, Debug)]
struct Run {
    first: Reading,
    /// Its place in the recording, in ticks from the first reading of all.
    time: u64,
}

/// Reads up to `len` bytes from an offset. Shorter only at the end of the file.
pub type Look<'a, E> = &'a mut dyn FnMut(u64, u64) -> Result<Vec<u8>, E>;

/// Turns readings of the clock into the time since the recording began.
#[derive(Clone, Debug)]
pub struct Timeline {
    /// In the order of the file. Never empty.
    runs: Vec<Run>,
    /// The size of the file and the time at its end, once `survey` has looked.
    end: Option<Reading>,
    /// How long pictures go on after the last reading.
    after_clock: u64,
    /// Where the clock has been read, so that the next search starts close.
    seen: BTreeMap<u64, u64>,
}

impl Timeline {
    pub fn new(first: Reading) -> Self {
        let runs = vec![Run { first, time: 0 }];
        let seen = BTreeMap::from([(first.at, first.clock)]);
        Self {
            runs,
            end: None,
            after_clock: 0,
            seen,
        }
    }
    pub fn is_surveyed(&self) -> bool {
        self.end.is_some()
    }
    /// The time of the last picture, which the clock never reaches.
    pub fn length(&self) -> Option<u64> {
        let end = self.end?;
        Some(end.clock + self.after_clock)
    }
    fn run_at(&self, at: u64) -> &Run {
        let after = self.runs.partition_point(|run| run.first.at <= at);
        &self.runs[after.saturating_sub(1)]
    }
    /// The time of any stamp found at `at`. Pictures are stamped a little ahead of the clock.
    pub fn time(&self, at: u64, stamp: u64) -> u64 {
        let run = self.run_at(at);
        let on = between(run.first.clock, stamp);
        if on < OVERRUN / 2 {
            run.time + on
        } else {
            run.time.saturating_sub(OVERRUN - on)
        }
    }
    /// Takes in two readings in a row that `jumps` tells apart, unless the jump is known.
    fn join(&mut self, before: Reading, after: Reading) {
        if self.runs.iter().any(|run| run.first.at == after.at) {
            return;
        }
        let time = self.time(before.at, before.clock);
        let next = self.runs.partition_point(|run| run.first.at < after.at);
        // What follows moves along with it.
        let was = self.time(after.at, after.clock);
        for run in &mut self.runs[next..] {
            run.time = (run.time + time).saturating_sub(was);
        }
        self.runs.insert(next, Run { first: after, time });
        if let Some(end) = &mut self.end {
            end.clock = (end.clock + time).saturating_sub(was);
        }
    }
    pub fn note(&mut self, reading: Reading) {
        self.seen.insert(reading.at, reading.clock);
    }
    /// Notes the next reading while playing on from `last`.
    pub fn follow(&mut self, last: Option<Reading>, next: Reading) {
        if let Some(last) = last.filter(|last| jumps(last.clock, next.clock)) {
            self.join(last, next);
        }
    }

    /// Finds how long the recording is and where its clock jumps.
    pub fn survey<E>(&mut self, size: u64, look: Look<E>) -> Result<(), E> {
        let start = self.runs[0].first;
        let first = readings(start.at, &look(start.at, LOOK)?);
        let mut last = Vec::new();
        let mut last_picture = None;
        for back in 1..=8 {
            let from = size.saturating_sub(back * LOOK).max(start.at);
            let data = look(from, LOOK)?;
            last = readings(from, &data);
            let pictures = packets(&data).filter_map(|(_, packet)| packet.picture());
            last_picture = pictures.last().or(last_picture);
            if !last.is_empty() || from == start.at {
                break;
            }
        }
        let mut found = Vec::new();
        let mut looks = LOOKS;
        let mut left = first;
        let step = (size - start.at) / SPREAD;
        for part in 1..=SPREAD {
            let from = start.at + part * step;
            let right = if part == SPREAD {
                last.clone()
            } else if step > 2 * LOOK {
                readings(from, &look(from, LOOK)?)
            } else {
                continue;
            };
            if right.is_empty() {
                continue;
            }
            search(&left, &right, &mut found, &mut looks, look)?;
            steps(&right, &mut found);
            for reading in right.first().into_iter().chain(right.last()) {
                self.note(*reading);
            }
            left = right;
        }
        found.sort_by_key(|(_, after): &(Reading, Reading)| after.at);
        for (before, after) in found {
            self.join(before, after);
        }
        let time = last.last().map_or(0, |l| self.time(l.at, l.clock));
        let after = last_picture
            .zip(last.last())
            .map(|(p, l)| between(l.clock, p));
        self.after_clock = after.filter(|after| *after < 10 * SECOND).unwrap_or(0);
        self.end = Some(Reading {
            at: size,
            clock: time,
        });
        Ok(())
    }

    /// Where to start reading so that the picture shown at `time` can be decoded. Needs `survey`.
    pub fn place<E>(&mut self, time: u64, look: Look<E>) -> Result<u64, E> {
        let Some(end) = self.end else {
            return Ok(self.runs[0].first.at);
        };
        let index = self.runs.partition_point(|run| run.time <= time).max(1) - 1;
        let begin = self.runs[index].first.at;
        let (last, last_time) = self
            .runs
            .get(index + 1)
            .map_or((end.at, end.clock), |next| (next.first.at, next.time));
        // The closest places known on either side.
        let mut low = (begin, self.runs[index].time);
        let mut high = (last, last_time);
        for (at, clock) in self.seen.range(begin..last) {
            let known = (*at, self.time(*at, *clock));
            if known.1 <= time {
                low = low.max(known);
            } else {
                high = high.min(known);
            }
        }
        // Guesses along the line between the two. Where the bitrate changes, one side would stay put
        // and the other creep up to it, so a side that stays put counts for half each time.
        let (mut below, mut above) = (1.0, 1.0);
        for _ in 0..30 {
            let bytes = high.0 - low.0;
            if bytes <= GLANCE || high.1 <= low.1 || time.saturating_sub(low.1) < NEAR {
                break;
            }
            let wanted = time - NEAR / 2;
            let to_low = wanted.saturating_sub(low.1) as f64 * below;
            let to_high = high.1.saturating_sub(wanted) as f64 * above;
            let part = to_low / (to_low + to_high).max(1.0);
            let from = low.0 + (bytes as f64 * part) as u64;
            let from = from.saturating_sub(GLANCE / 2);
            let from = from.clamp(low.0 + PACKET as u64, high.0 - GLANCE + PACKET as u64);
            let mut found = readings(from, &look(from, GLANCE)?);
            if found.is_empty() {
                found = readings(from, &look(from, 4 * LOOK)?);
            }
            found.retain(|reading| reading.at < last);
            for reading in found.first().into_iter().chain(found.last()) {
                self.note(*reading);
            }
            let known = (low, high);
            for reading in found {
                let place = (reading.at, self.time(reading.at, reading.clock));
                if place.1 <= time {
                    low = low.max(place);
                } else {
                    high = high.min(place);
                }
            }
            match (low == known.0, high == known.1) {
                (false, true) => (below, above) = (1.0, above / 2.0),
                (true, false) => (below, above) = (below / 2.0, 1.0),
                (false, false) => (below, above) = (1.0, 1.0),
                // No clock in all of that.
                (true, true) => break,
            }
        }
        self.entry(begin, (low.0 + LOOK).min(last), time, look)
    }

    /// The last picture up to `time` that can be decoded by itself, looking back from `end`. The
    /// decoder also needs the tables sent ahead of it, so it answers with where those begin.
    fn entry<E>(&self, begin: u64, end: u64, time: u64, look: Look<E>) -> Result<u64, E> {
        let mut from = end;
        let mut data = Vec::new();
        while from > begin && end - from < FARTHEST_BACK {
            let next = from.saturating_sub(2 * LOOK).max(begin);
            let mut more = look(next, from - next)?;
            more.append(&mut data);
            data = more;
            from = next;
            let (mut table, mut list, mut tables, mut place) = (None, None, None, None);
            for (offset, packet) in packets(&data) {
                let at = from + offset as u64;
                if packet.pid() == 0 && packet.begins() {
                    list = Some(at);
                    table = packet.streams_table().or(table);
                } else if Some(packet.pid()) == table && packet.begins() {
                    tables = list.or(tables);
                } else if let Some(stamp) = packet.picture()
                    && packet.is_whole()
                    && self.time(at, stamp) <= time
                {
                    place = tables.or(place);
                }
            }
            if let Some(place) = place {
                return Ok(place);
            }
        }
        Ok(from)
    }
}

fn readings(from: u64, data: &[u8]) -> Vec<Reading> {
    let mut source = None;
    packets(data)
        .filter_map(|(offset, packet)| {
            let clock = packet.clock()?;
            // A channel can carry several programs, each with a clock.
            (*source.get_or_insert(packet.pid()) == packet.pid()).then_some(Reading {
                at: from + offset as u64,
                clock,
            })
        })
        .collect()
}

/// Collects the jumps within one look.
fn steps(list: &[Reading], found: &mut Vec<(Reading, Reading)>) {
    for pair in list.windows(2) {
        if jumps(pair[0].clock, pair[1].clock) {
            found.push((pair[0], pair[1]));
        }
    }
}

/// Collects the jumps between two looks by halving the distance wherever the clock does not fit the
/// bitrate.
fn search<E>(
    left: &[Reading],
    right: &[Reading],
    found: &mut Vec<(Reading, Reading)>,
    looks: &mut u32,
    look: Look<E>,
) -> Result<(), E> {
    let (Some(a), Some(b)) = (left.last(), right.first()) else {
        return Ok(());
    };
    if b.at <= a.at || fits(left, right) {
        return Ok(());
    }
    let distance = b.at - a.at;
    if distance <= LOOK {
        steps(
            &readings(a.at, &look(a.at, distance + PACKET as u64)?),
            found,
        );
        return Ok(());
    }
    if *looks == 0 {
        return Ok(());
    }
    *looks -= 1;
    let from = a.at + (distance - LOOK) / 2;
    let middle = readings(from, &look(from, LOOK)?);
    if middle.is_empty() {
        return Ok(());
    }
    search(left, &middle, found, looks, look)?;
    steps(&middle, found);
    search(&middle, right, found, looks, look)
}

/// Whether the time between two looks is one that the bytes between them can fill. The bitrate of
/// TV varies, but not by this much.
fn fits(left: &[Reading], right: &[Reading]) -> bool {
    const SWING: u64 = 6;
    let rate = |list: &[Reading]| -> Option<u64> {
        let (a, b) = (list.first()?, list.last()?);
        let ticks = between(a.clock, b.clock);
        (ticks > 0 && ticks < OVERRUN / 2).then(|| (b.at - a.at) * SECOND / ticks)
    };
    let (Some(a), Some(b)) = (left.last(), right.first()) else {
        return true;
    };
    let ticks = between(a.clock, b.clock);
    if ticks > OVERRUN / 2 {
        return false;
    }
    if ticks <= 2 * SECOND {
        return true;
    }
    let across = (b.at - a.at) * SECOND / ticks;
    let slowest = rate(left).into_iter().chain(rate(right)).min();
    slowest.is_none_or(|slowest| across * SWING >= slowest)
}

#[cfg(test)]
mod tests {
    use super::*;

    const PICTURES: u64 = 0x100;
    const TABLE: u64 = 0x1000;

    fn packet(pid: u64, begins: bool, clock: Option<u64>, payload: &[u8]) -> Vec<u8> {
        let mut data = vec![
            SYNC,
            (pid >> 8) as u8 | u8::from(begins) << 6,
            pid as u8,
            0x10,
        ];
        // The adaptation field also fills the packet up.
        let fill = PACKET - 4 - payload.len();
        if fill > 0 {
            data[3] |= 0x20;
            data.push((fill - 1) as u8);
            if let Some(clock) = clock {
                let clock = clock % OVERRUN;
                data.push(0x10);
                data.extend(((clock >> 1) as u32).to_be_bytes());
                data.extend([(clock << 7) as u8, 0]);
            } else if fill > 1 {
                data.push(0);
            }
            data.resize(PACKET - payload.len(), 0xff);
        }
        data.extend(payload);
        data
    }

    fn picture(stamp: u64, first_code: u8) -> Vec<u8> {
        let s = stamp % OVERRUN;
        let mut data = vec![0, 0, 1, 0xe0, 0, 0, 0x80, 0x80, 5];
        data.push(0x21 | ((s >> 29) & 0xe) as u8);
        data.extend([(s >> 22) as u8, (s >> 14) as u8 | 1, (s >> 7) as u8]);
        data.push((s << 1) as u8 | 1);
        data.extend([0, 0, 1, first_code, 0x12, 0x34]);
        data
    }

    /// `seconds` of TV with ten pictures a second, every tenth of them whole, and a bitrate that
    /// swings by a factor of 20. The clock starts at `start` and a picture is stamped half a second
    /// ahead of it.
    fn tv(start: u64, seconds: u64) -> Vec<u8> {
        let mut data = Vec::new();
        for tenth in 0..seconds * 10 {
            let clock = start + tenth * SECOND / 10;
            let whole = tenth % 10 == 0;
            if whole {
                data.extend(packet(
                    0,
                    true,
                    None,
                    &[0, 0, 0xb0, 13, 0, 1, 0xc1, 0, 0, 0, 1, 0xf0, 0],
                ));
                data.extend(packet(TABLE, true, None, &[0, 2]));
            }
            data.extend(packet(PICTURES, false, Some(clock), &[]));
            let code = if whole { 0xb3 } else { 0 };
            let stamp = clock + SECOND / 2;
            data.extend(packet(PICTURES, true, None, &picture(stamp, code)));
            let more = if tenth / 170 % 2 == 0 { 100 } else { 5 };
            for _ in 0..more {
                data.extend(packet(PICTURES, false, None, &[0x47; PACKET - 4]));
            }
        }
        data
    }

    type Never = std::convert::Infallible;

    /// Surveys `data`, then looks for a picture in every other second of it.
    fn check(data: &[u8], seconds: u64) -> Result<(), Box<dyn std::error::Error>> {
        let looks = std::cell::Cell::new(0);
        let look = &mut |at: u64, len: u64| -> Result<Vec<u8>, Never> {
            looks.set(looks.get() + 1);
            let rest = &data[(at as usize).min(data.len())..];
            Ok(rest[..rest.len().min(len as usize)].to_vec())
        };
        let first = *readings(0, data).first().ok_or("no clock")?;
        let mut timeline = Timeline::new(first);
        timeline.survey(data.len() as u64, look)?;
        let length = timeline.length().ok_or("no length")? / SECOND;
        assert!((seconds - 1..=seconds).contains(&length), "{length} s");
        for second in (1..seconds).step_by(2) {
            looks.set(0);
            let wanted = second * SECOND + SECOND * 7 / 10;
            let at = timeline.place(wanted, look)?;
            // What a decoder shows first when it starts there.
            let shown = packets(&data[at as usize..])
                .filter(|(_, packet)| packet.is_whole())
                .find_map(|(offset, packet)| {
                    Some(timeline.time(at + offset as u64, packet.picture()?))
                });
            let shown = shown.ok_or("no picture")?;
            assert!(shown <= wanted, "{second}: too late, {shown}");
            assert!(
                wanted - shown <= SECOND + 9000,
                "{second}: too early, {shown}"
            );
            let (_, first) = packets(&data[at as usize..]).next().ok_or("no packet")?;
            assert_eq!(first.pid(), 0, "{second}: the tables are missing");
            assert!(looks.get() < 25, "{second}: {} looks", looks.get());
        }
        Ok(())
    }

    #[test]
    fn the_place_is_found_whatever_the_bitrate() -> Result<(), Box<dyn std::error::Error>> {
        check(&tv(3_600_000_000, 600), 600)
    }

    #[test]
    fn the_clock_may_run_over() -> Result<(), Box<dyn std::error::Error>> {
        check(&tv(OVERRUN - 200 * SECOND, 600), 600)
    }

    #[test]
    fn the_clock_may_jump_forwards_and_back() -> Result<(), Box<dyn std::error::Error>> {
        let mut data = tv(500_000_000, 200);
        data.extend(tv(7_000_000_000, 150));
        data.extend(tv(90_000, 250));
        check(&data, 600)
    }

    #[test]
    fn a_short_jump_ahead_is_found_too() -> Result<(), Box<dyn std::error::Error>> {
        let mut data = tv(500_000_000, 250);
        data.extend(tv(500_000_000 + 1500 * SECOND, 350));
        check(&data, 600)
    }

    #[test]
    fn a_jump_met_while_playing_leaves_no_hole() {
        let at = |at, clock| Reading { at, clock };
        let mut timeline = Timeline::new(at(0, 1000));
        timeline.follow(Some(at(5000, 1000 + SECOND)), at(5188, 90_000_000));
        assert_eq!(timeline.time(5188, 90_000_000), SECOND);
        assert_eq!(timeline.time(9000, 90_000_000 + SECOND), 2 * SECOND);
        assert_eq!(timeline.time(4000, 1000 + SECOND / 2), SECOND / 2);
    }

    #[test]
    fn whole_pictures_are_known_by_what_they_begin_with() {
        let begins = |code| {
            let data = packet(PICTURES, true, None, &picture(0, code));
            packets(&data).next().map(|(_, packet)| packet.is_whole())
        };
        // MPEG-2 sequence and plain picture, H.264 settings and slice, HEVC settings and slice.
        let codes = [0xb3, 0x00, 0x67, 0x41, 0x40, 0x02];
        let whole = codes.map(begins);
        let expected = [true, false, true, false, true, false];
        assert_eq!(whole, expected.map(Some));
    }
}
