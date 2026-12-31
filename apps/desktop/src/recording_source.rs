//! Reads an MPEG-TS recording for playbin and answers seeks in time.
//!
//! GStreamer's TS demuxer guesses both the place and the time of a seek from the bitrate so far, and
//! so plays another part of a recording than its clock says. When its source speaks in time, as the
//! HLS demuxer does, it takes the time from there instead. This source does that: it finds the place
//! by the recording's own clock, and stamps what it sends with the time that clock gives.
use crate::{
    head_start::Reserve,
    http_source::{Reader, Stopped, describe, lock, pad_templates},
    recording::{self, PACKET, Reading, SECOND, Timeline, packets},
};
use gstreamer::{self as gst, ClockTime, glib, prelude::*, subclass::prelude::*};
use gstreamer_base::{
    self as gst_base,
    prelude::*,
    subclass::{base_src::CreateSuccess, prelude::*},
};
use mpx_protocol::MediaKind;
use std::{
    io::Read,
    sync::{LazyLock, Mutex, Once},
};

/// Put before the address of a recording, so that playbin picks this source for it.
const PREFIX: &str = "recording+";
/// Buffers begin at a reading of the clock, and hold at least this much.
const BLOCK: usize = 32 * 1024;
/// Without a reading in this much, the file is not one this source can place.
const FARTHEST_READING: usize = 1024 * 1024;

pub(crate) fn register() -> Result<(), glib::BoolError> {
    static ONCE: Once = Once::new();
    let mut result = Ok(());
    ONCE.call_once(|| {
        result = gst::Element::register(
            None,
            "mpxrecordingsrc",
            gst::Rank::PRIMARY,
            RecordingSource::static_type(),
        );
    });
    result
}

/// The address to give playbin: through this source if `address` is a recording.
pub(crate) fn address(address: &str, kind: MediaKind) -> String {
    let is_recording = || {
        let url = url::Url::parse(address).ok()?;
        if url.scheme() != "file" {
            let name = std::path::Path::new(url.path()).extension()?;
            return Some(name.eq_ignore_ascii_case("ts"));
        }
        // A download is named after its title, not its kind.
        let mut start = [0; 3 * PACKET];
        let mut file = std::fs::File::open(url.to_file_path().ok()?).ok()?;
        file.read_exact(&mut start).ok()?;
        Some(recording::is_recording(&start))
    };
    if matches!(kind, MediaKind::Movie | MediaKind::Tv) && is_recording().unwrap_or(false) {
        format!("{PREFIX}{address}")
    } else {
        address.to_owned()
    }
}

glib::wrapper! {
    pub struct RecordingSource(ObjectSubclass<imp::RecordingSource>)
        @extends gst_base::PushSrc, gst_base::BaseSrc, gst::Element, gst::Object,
        @implements gst::URIHandler;
}

impl RecordingSource {
    /// Lets the source see whether the player that reads from it has picture left without it.
    pub(crate) fn follow(&self, reserve: Reserve) {
        self.imp().reader.follow(reserve);
    }
}

fn clock_time(ticks: u64) -> ClockTime {
    ClockTime::from_nseconds(ticks.saturating_mul(100_000) / 9)
}

fn ticks(time: ClockTime) -> u64 {
    // Rounded, so that a time survives the way there and back.
    (time.nseconds().saturating_mul(9) + 50_000) / 100_000
}

mod imp {
    use super::*;

    #[derive(Default)]
    struct Playing {
        timeline: Option<Timeline>,
        /// How far the first picture is stamped ahead of the first reading of the clock. The
        /// recording begins with that picture.
        lead: u64,
        /// Where to go before anything else is sent.
        wish: Option<u64>,
        /// What was read and not yet sent, and its offset.
        rest: Vec<u8>,
        at: u64,
        last: Option<Reading>,
        is_over: bool,
    }

    #[derive(Default)]
    pub struct RecordingSource {
        pub(super) reader: Reader,
        playing: Mutex<Playing>,
        length: Mutex<Option<ClockTime>>,
    }

    #[glib::object_subclass]
    impl ObjectSubclass for RecordingSource {
        const NAME: &'static str = "MpxRecordingSource";
        type Type = super::RecordingSource;
        type ParentType = gst_base::PushSrc;
        type Interfaces = (gst::URIHandler,);
    }

    impl ObjectImpl for RecordingSource {
        fn constructed(&self) {
            self.parent_constructed();
            self.obj().set_automatic_eos(false);
            self.obj().set_format(gst::Format::Time);
        }
    }

    impl GstObjectImpl for RecordingSource {}

    impl ElementImpl for RecordingSource {
        fn metadata() -> Option<&'static gst::subclass::ElementMetadata> {
            static METADATA: LazyLock<gst::subclass::ElementMetadata> = LazyLock::new(|| {
                gst::subclass::ElementMetadata::new(
                    "Recording source",
                    "Source/Network",
                    "Reads an MPEG-TS recording and seeks in it by time",
                    "Multiplex",
                )
            });
            Some(&METADATA)
        }

        fn pad_templates() -> &'static [gst::PadTemplate] {
            pad_templates()
        }
    }

    impl URIHandlerImpl for RecordingSource {
        const URI_TYPE: gst::URIType = gst::URIType::Src;

        fn protocols() -> &'static [&'static str] {
            &["recording+http", "recording+https", "recording+file"]
        }

        fn uri(&self) -> Option<String> {
            let uri = lock(&self.reader.uri);
            uri.as_ref().map(|uri| format!("{PREFIX}{uri}"))
        }

        fn set_uri(&self, uri: &str) -> Result<(), glib::Error> {
            if self.obj().current_state() > gst::State::Ready {
                let message = "The address cannot change while it is being read";
                return Err(glib::Error::new(gst::URIError::BadState, message));
            }
            let uri = uri.strip_prefix(PREFIX).unwrap_or(uri);
            *lock(&self.reader.uri) = Some(uri.to_owned());
            Ok(())
        }
    }

    impl BaseSrcImpl for RecordingSource {
        fn start(&self) -> Result<(), gst::ErrorMessage> {
            self.stop()
        }

        fn stop(&self) -> Result<(), gst::ErrorMessage> {
            self.reader.reset();
            *lock(&self.playing) = Playing::default();
            *lock(&self.length) = None;
            Ok(())
        }

        fn is_seekable(&self) -> bool {
            true
        }

        fn unlock(&self) -> Result<(), gst::ErrorMessage> {
            self.reader.set_flushing(true);
            Ok(())
        }

        fn unlock_stop(&self) -> Result<(), gst::ErrorMessage> {
            self.reader.set_flushing(false);
            Ok(())
        }

        fn query(&self, query: &mut gst::QueryRef) -> bool {
            match query.view_mut() {
                gst::QueryViewMut::Scheduling(query) => {
                    describe(query);
                    true
                }
                // Unknown until the first seek. The server has already told the app.
                gst::QueryViewMut::Duration(query) => {
                    let length = *lock(&self.length);
                    if query.format() != gst::Format::Time || length.is_none() {
                        return false;
                    }
                    query.set(length);
                    true
                }
                _ => BaseSrcImplExt::parent_query(self, query),
            }
        }

        fn do_seek(&self, segment: &mut gst::Segment) -> bool {
            let Some(segment) = segment.downcast_mut::<ClockTime>() else {
                return false;
            };
            let mut playing = lock(&self.playing);
            // Also called once at the start, before anything is known.
            if playing.timeline.is_none() {
                return true;
            }
            let time = segment.start().map_or(0, ticks) + playing.lead;
            playing.wish = Some(time);
            segment.set_start(clock_time(time));
            segment.set_position(clock_time(time));
            true
        }
    }

    impl PushSrcImpl for RecordingSource {
        fn create(&self, _: Option<&mut gst::BufferRef>) -> Result<CreateSuccess, gst::FlowError> {
            let mut playing = lock(&self.playing);
            let next = self.next(&mut playing);
            let (block, time) = next.map_err(|stopped| stopped.report(&*self.obj()))?;
            self.tell_length(&playing);
            let mut buffer = gst::Buffer::from_mut_slice(block);
            if let Some(buffer) = buffer.get_mut() {
                buffer.set_pts(time.map(clock_time));
            }
            Ok(CreateSuccess::NewBuffer(buffer))
        }
    }

    impl RecordingSource {
        fn next(&self, playing: &mut Playing) -> Result<(Vec<u8>, Option<u64>), Stopped> {
            if playing.timeline.is_none() {
                self.open(playing)?;
            }
            if let Some(time) = playing.wish {
                self.go(playing, time)?;
                playing.wish = None;
            }
            loop {
                if let Some(end) = playing.cut() {
                    return Ok(playing.take(end));
                }
                if playing.is_over {
                    let end = playing.rest.len();
                    return if end == 0 {
                        Err(Stopped::End)
                    } else {
                        Ok(playing.take(end))
                    };
                }
                match self.reader.next() {
                    Ok((_, block)) => playing.rest.extend_from_slice(&block),
                    Err(Stopped::End) => playing.is_over = true,
                    Err(stopped) => return Err(stopped),
                }
            }
        }

        /// The length is known from the first seek on, and changes when the clock turns out to jump.
        fn tell_length(&self, playing: &Playing) {
            let length = playing.timeline.as_ref().and_then(Timeline::length);
            let length = length.map(|length| clock_time(length.saturating_sub(playing.lead)));
            if std::mem::replace(&mut *lock(&self.length), length) != length {
                let changed = gst::message::DurationChanged::builder().src(&*self.obj());
                let _ = self.obj().post_message(changed.build());
            }
        }

        /// Reads up to the first picture, to know when the recording begins.
        fn open(&self, playing: &mut Playing) -> Result<(), Stopped> {
            loop {
                let mut first = None;
                let mut picture = None;
                for (offset, packet) in packets(&playing.rest) {
                    let clock = packet.clock().map(|clock| Reading {
                        at: offset as u64,
                        clock,
                    });
                    first = first.or(clock);
                    picture = picture.or(packet.picture());
                }
                let enough = playing.is_over || playing.rest.len() > FARTHEST_READING;
                if let Some(first) = first.filter(|_| picture.is_some() || enough) {
                    let timeline = Timeline::new(first);
                    let lead = picture.map_or(0, |picture| timeline.time(first.at, picture));
                    playing.lead = if lead < 10 * SECOND { lead } else { 0 };
                    playing.timeline = Some(timeline);
                    break;
                }
                if enough {
                    return Err(Stopped::Unreadable);
                }
                match self.reader.next() {
                    Ok((_, block)) => playing.rest.extend_from_slice(&block),
                    Err(Stopped::End) => playing.is_over = true,
                    Err(stopped) => return Err(stopped),
                }
            }
            let mut segment = gst::FormattedSegment::<ClockTime>::new();
            segment.set_start(clock_time(playing.lead));
            segment.set_position(clock_time(playing.lead));
            segment.set_time(ClockTime::ZERO);
            // Only fails for a segment that is not in time.
            let _ = self.obj().new_segment(segment.upcast_ref());
            Ok(())
        }

        fn go(&self, playing: &mut Playing, time: u64) -> Result<(), Stopped> {
            let Some(timeline) = &mut playing.timeline else {
                return Ok(());
            };
            let look = &mut |at, len| self.reader.look(at, len);
            if !timeline.is_surveyed()
                && let Some(size) = self.reader.size()
            {
                timeline.survey(size, look)?;
            }
            if let Some(last) = playing.last {
                timeline.note(last);
            }
            let at = timeline.place(time, look)?;
            self.reader.seek(at, None);
            playing.rest.clear();
            playing.at = at;
            playing.last = None;
            playing.is_over = false;
            Ok(())
        }
    }

    impl Playing {
        /// Where the next buffer ends: at a reading of the clock, and at the first one after a jump.
        fn cut(&self) -> Option<usize> {
            let mut last = self.last;
            let mut source = None;
            for (offset, packet) in packets(&self.rest) {
                let Some(clock) = packet.clock() else {
                    continue;
                };
                if *source.get_or_insert(packet.pid()) != packet.pid() {
                    continue;
                }
                let at = self.at + offset as u64;
                let jumped = last.is_some_and(|last| recording::jumps(last.clock, clock));
                // What comes before the first reading goes out by itself, without a time.
                if offset > 0 && (offset >= BLOCK || last.is_none() || jumped) {
                    return Some(offset);
                }
                last = Some(Reading { at, clock });
            }
            (self.rest.len() > FARTHEST_READING).then_some(self.rest.len())
        }

        /// The next buffer, with its time if it begins at a reading of the clock.
        fn take(&mut self, end: usize) -> (Vec<u8>, Option<u64>) {
            let rest = self.rest.split_off(end);
            let block = std::mem::replace(&mut self.rest, rest);
            let mut time = None;
            let mut source = None;
            if let Some(timeline) = &mut self.timeline {
                for (offset, packet) in packets(&block) {
                    let Some(clock) = packet.clock() else {
                        continue;
                    };
                    if *source.get_or_insert(packet.pid()) != packet.pid() {
                        continue;
                    }
                    let at = self.at + offset as u64;
                    let next = Reading { at, clock };
                    timeline.follow(self.last, next);
                    if offset == 0 {
                        time = Some(timeline.time(at, clock));
                    }
                    self.last = Some(next);
                }
            }
            self.at += end as u64;
            (block, time)
        }
    }
}

#[cfg(test)]
mod tests {
    use crate::{
        http_source::tests::file,
        in_window::{InWindowPlayer, LivePlayer},
        playback::{PlaybackBackend, TransportState},
    };
    use gstreamer::{self as gst, prelude::*};
    use mpx_protocol::MediaKind;
    use rune::NativeSurface;
    use std::{
        process::Command,
        time::{Duration, Instant},
    };

    type TestResult = std::result::Result<(), Box<dyn std::error::Error>>;

    /// The time drawn in the picture: ten stripes that spell quarter seconds in binary.
    fn drawn(surface: &NativeSurface) -> Option<u64> {
        let frame = surface.latest()?;
        let bytes = frame.bytes()?;
        let at = |x: usize, y: usize| bytes.planes[0].get(y * bytes.width as usize + x);
        let mut quarters = 0;
        for bit in 0..10 {
            let block = (20..40).flat_map(|y| (4..12).map(move |x| (x, y)));
            let light: Option<Vec<_>> = block.map(|(x, y)| at(bit * 16 + x, y)).collect();
            let light: usize = light?.into_iter().map(|v| usize::from(*v)).sum();
            quarters |= u64::from(light / 160 > 125) << bit;
        }
        Some(quarters * 250)
    }

    /// Three minutes of TV: the bitrate swings, the clock starts just before it runs over, and
    /// starts again somewhere else after 100 seconds.
    fn recording() -> std::result::Result<Vec<u8>, Box<dyn std::error::Error>> {
        let dir = tempfile::tempdir()?;
        let whole = dir.path().join("whole.mkv");
        // Drawn a pixel to a stripe and then enlarged, which is a hundred times less work.
        let picture = "color=c=black:s=10x6:r=4,format=yuv420p,\
            geq=lum='if(mod(floor(floor(T*4+0.01)/pow(2,X)),2),235,16)':cb=128:cr=128,\
            scale=160:96:flags=neighbor,fps=10,\
            noise=alls=60:allf=t:enable='lt(mod(t,50),20)'";
        let run = |args: &[&str], from: Option<&std::path::Path>, to: &std::path::Path| {
            let mut command = Command::new("ffmpeg");
            command.args(["-loglevel", "error"]);
            if let Some(from) = from {
                command.arg("-i").arg(from);
            }
            let status = command.args(args).arg(to).status()?;
            status
                .success()
                .then_some(())
                .ok_or(std::io::Error::other("ffmpeg"))
        };
        let sound = "sine=frequency=440";
        let sources = ["-f", "lavfi", "-i", picture, "-f", "lavfi", "-i", sound];
        let codecs = [
            "-c:v",
            "mpeg2video",
            "-q:v",
            "4",
            "-g",
            "10",
            "-bf",
            "2",
            "-c:a",
            "ac3",
        ];
        run(
            &[&sources[..], &codecs, &["-t", "180"]].concat(),
            None,
            &whole,
        )?;
        let mut data = Vec::new();
        for (cut, clock) in [(["-t", "100"], "95400"), (["-ss", "100"], "1234")] {
            let part = dir.path().join("part.ts");
            let clock = ["-c", "copy", "-output_ts_offset", clock];
            run(&[&cut[..], &clock].concat(), Some(&whole), &part)?;
            data.append(&mut std::fs::read(&part)?);
            std::fs::remove_file(part)?;
        }
        Ok(data)
    }

    /// How far the picture may be from the clock, given that quarter seconds are drawn. The two halves
    /// do not meet to the picture where the clock starts again.
    fn seam(shown: u64) -> u64 {
        if shown < 99_000 { 600 } else { 1000 }
    }

    fn check(uri: &str) -> TestResult {
        let surface = NativeSurface::new();
        let mut player = InWindowPlayer::new(surface.clone())?;
        let sink = gst::ElementFactory::make("fakesink")
            .property("sync", true)
            .build()?;
        player.playbin().set_property("audio-sink", &sink);
        player.load(uri, MediaKind::Tv, 180_000)?;
        // Resuming sends this before anything is known about the recording.
        for target in [30_000, 95_000, 140_000, 5_000, 65_000, 170_000, 99_000] {
            player.seek_ms(target)?;
            let start = Instant::now();
            while !player.playback_ready() || player.telemetry().position_ms < target + 200 {
                assert!(
                    start.elapsed().as_secs() < 20,
                    "{target}: {:?}",
                    player.telemetry()
                );
                player.tick(0)?;
                std::thread::sleep(Duration::from_millis(2));
            }
            let shown = player.telemetry().position_ms;
            let real = drawn(&surface).ok_or("no picture")?;
            assert!(shown < target + 1500, "{target}: the clock says {shown}");
            assert!(
                real.abs_diff(shown) <= seam(shown),
                "{target}: plays {real}, says {shown}"
            );
        }
        // On past the place where the clock starts again.
        let start = Instant::now();
        while player.telemetry().position_ms < 101_500 {
            assert!(
                start.elapsed().as_secs() < 20,
                "stuck: {:?}",
                player.telemetry()
            );
            player.tick(0)?;
            std::thread::sleep(Duration::from_millis(2));
            let (shown, real) = (player.telemetry().position_ms, drawn(&surface));
            let real = real.ok_or("no picture")?;
            assert!(
                real.abs_diff(shown) <= seam(shown),
                "plays {real}, says {shown}"
            );
        }
        let length = player.telemetry().duration_ms;
        assert!((179_000..181_000).contains(&length), "{length} ms long");
        player.seek_ms(178_500)?;
        let start = Instant::now();
        while player.telemetry().state != TransportState::Idle {
            assert!(start.elapsed().as_secs() < 20, "never ended");
            player.tick(0)?;
            std::thread::sleep(Duration::from_millis(2));
        }
        Ok(())
    }

    #[test]
    fn a_recording_plays_the_part_its_clock_says() -> TestResult {
        let data = recording()?;
        let dir = tempfile::tempdir()?;
        // Downloads are kept under this ending, whatever they hold.
        let download = dir.path().join("recording.video");
        std::fs::write(&download, &data)?;
        let server = file(data, usize::MAX)?.replace("/clip?", "/library/parts/1/file.ts?");
        let download = url::Url::from_file_path(download).map_err(|()| "path")?;
        // Both play in real time, so side by side.
        let play = |uri: &str| check(uri).map_err(|error| format!("{uri}: {error}"));
        std::thread::scope(|scope| {
            let downloaded = scope.spawn(|| play(download.as_str()));
            play(&server)?;
            downloaded.join().map_err(|_| "the download failed")??;
            Ok(())
        })
    }
}
