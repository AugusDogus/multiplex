//! The GStreamer sink releases frames on the audio clock. Rune's one-frame mailbox
//! wakes the compositor directly, independent of the lower-frequency Plex worker.
use crate::film_clock::{Aim, FilmClock};
use crate::head_start::{HeadStart, Reserve};
use crate::playback::{
    PlaybackBackend, PlaybackError, PlaybackTelemetry, TransportState, ZeroCopyInteropHandle,
};
use crate::subtitles::{Captions, Embedded};
use gstreamer::{self as gst, ClockTime, prelude::*};
use gstreamer_app::{AppSink, AppSinkCallbacks};
use gstreamer_video::{VideoColorRange, VideoFormat, VideoFrameRef, VideoInfo, prelude::*};
use mpx_protocol::MediaKind;
use rune::{
    NativeSurface,
    native_surface::{ByteFrame, ColorInfo, Format, PlaneRecycler},
};
use std::{
    sync::{Arc, Mutex},
    time::{Duration, Instant},
};

type Result<T> = std::result::Result<T, PlaybackError>;

fn prefer_hardware() {
    static RANK: std::sync::Once = std::sync::Once::new();
    RANK.call_once(|| {
        // Leave disabled plugins and higher user ranks alone. playbin can
        // continue down the factory list if a device cannot be opened.
        for factory in gst::ElementFactory::factories_with_type(
            gst::ElementFactoryType::DECODER | gst::ElementFactoryType::MEDIA_VIDEO,
            gst::Rank::MARGINAL,
        ) {
            if matches!(
                factory.plugin_name().as_deref(),
                Some("va" | "vaapi" | "nvcodec")
            ) && factory.rank() <= gst::Rank::PRIMARY
            {
                factory.set_rank(gst::Rank::PRIMARY + 1);
            }
        }
    });
}

fn color_info(c: gstreamer_video::VideoColorimetry) -> ColorInfo {
    use gstreamer_video::{
        VideoColorMatrix as M, VideoColorPrimaries as P, VideoTransferFunction as T,
    };
    use rune::{
        ColorGamut,
        image::{Matrix, Transfer},
    };
    let wide = c.primaries() == P::Bt2020 || c.matrix() == M::Bt2020;
    ColorInfo {
        gamut: if wide {
            ColorGamut::Bt2020
        } else {
            ColorGamut::Srgb
        },
        matrix: if wide {
            Matrix::Bt2020
        } else if c.matrix() == M::Bt601 {
            Matrix::Bt601
        } else {
            Matrix::Bt709
        },
        transfer: match c.transfer() {
            T::Smpte2084 => Transfer::Pq,
            T::AribStdB67 => Transfer::Hlg,
            T::Bt709 | T::Bt202010 | T::Bt202012 => Transfer::Bt709,
            T::Gamma10 => Transfer::Linear,
            _ => Transfer::Srgb,
        },
    }
}

fn caps() -> gst::Caps {
    // Rune accepts left-aligned 10-bit P010 directly. Both YUV formats need even
    // dimensions, so retain packed BGRA for odd sizes and RGB sources.
    let even = gst::IntRange::with_step(2, i32::MAX - 1, 2);
    let raw = || {
        gst::Structure::builder("video/x-raw").field("pixel-aspect-ratio", gst::Fraction::new(1, 1))
    };
    gst::Caps::builder_full()
        .structure(
            raw()
                .field("format", gst::List::new(["NV12", "P010_10LE"]))
                .field("width", even)
                .field("height", even)
                .build(),
        )
        .structure(raw().field("format", "BGRA").build())
        .build()
}

// Rune holds each plane until the last renderer reference drops. Keep three
// reusable slots and drop a late frame rather than grow the queue under load.
type Planes = [Vec<u8>; 2];
struct FramePool(Mutex<Vec<Planes>>);
impl Default for FramePool {
    fn default() -> Self {
        Self(Mutex::new(vec![Planes::default(); 3]))
    }
}
impl PlaneRecycler for FramePool {
    fn recycle(&self, planes: Planes) {
        self.0
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .push(planes);
    }
}
impl FramePool {
    fn take(&self) -> Option<Planes> {
        self.0.lock().unwrap_or_else(|e| e.into_inner()).pop()
    }
}

fn present(
    pool: &Arc<FramePool>,
    surface: &NativeSurface,
    sample: gst::Sample,
) -> std::result::Result<gst::FlowSuccess, gst::FlowError> {
    let err = gst::FlowError::Error;
    let info = VideoInfo::from_caps(sample.caps().ok_or(err)?).map_err(|_| err)?;
    let frame = VideoFrameRef::from_buffer_ref_readable(sample.buffer().ok_or(err)?, &info)
        .map_err(|_| err)?;
    let (width, height) = (info.width(), info.height());
    let full = info.colorimetry().range() == VideoColorRange::Range0_255;
    let (format, bpp) = match info.format() {
        VideoFormat::Bgra => (Format::Bgra, 4),
        VideoFormat::Nv12 if full => (Format::Nv12Full, 1),
        VideoFormat::Nv12 => (Format::Nv12Video, 1),
        VideoFormat::P01010le if full => (Format::P010Full, 2),
        VideoFormat::P01010le => (Format::P010Video, 2),
        _ => return Err(err),
    };
    let Some(mut planes) = pool.take() else {
        return Ok(gst::FlowSuccess::Ok);
    };
    if frame.n_planes() == 1 {
        planes[1].clear();
    }
    let row = width as usize * bpp;
    for i in 0..frame.n_planes() {
        let stride = usize::try_from(frame.plane_stride()[i as usize]).map_err(|_| err)?;
        let rows = frame.plane_height(i) as usize;
        let data = frame.plane_data(i).map_err(|_| err)?;
        if stride < row || data.len() < stride * rows {
            return Err(err);
        }
        let bytes = &mut planes[i as usize];
        bytes.resize(row * rows, 0);
        if stride == row {
            bytes.copy_from_slice(&data[..row * rows]);
        } else {
            for (dest, pixels) in bytes.chunks_exact_mut(row).zip(data.chunks_exact(stride)) {
                dest.copy_from_slice(&pixels[..row]);
            }
        }
    }
    let id = surface.latest().map_or(1, |f| f.id + 1);
    surface
        .push_bytes_with_recycler(
            ByteFrame {
                width,
                height,
                format,
                color: color_info(info.colorimetry()),
                planes,
            },
            id,
            pool.clone(),
        )
        .map_err(|_| err)?;
    Ok(gst::FlowSuccess::Ok)
}

fn track_label(tags: &gst::TagList) -> Option<String> {
    use gst::tags::{LanguageCode, LanguageName, Title};
    if let Some(name) = tags.get::<LanguageName>() {
        return Some(name.get().to_owned());
    }
    if let Some(code) = tags.get::<LanguageCode>() {
        let name = match code.get() {
            "en" | "eng" => "English",
            "es" | "spa" => "Spanish",
            "fr" | "fre" | "fra" => "French",
            "de" | "ger" | "deu" => "German",
            "it" | "ita" => "Italian",
            "pt" | "por" => "Portuguese",
            "ja" | "jpn" => "Japanese",
            "ko" | "kor" => "Korean",
            "zh" | "chi" | "zho" => "Chinese",
            "ru" | "rus" => "Russian",
            "ar" | "ara" => "Arabic",
            "hi" | "hin" => "Hindi",
            "und" | "" => return tags.get::<Title>().map(|v| v.get().to_owned()),
            other => other,
        };
        return Some(name.to_owned());
    }
    tags.get::<Title>().map(|v| v.get().to_owned())
}

/// The subtitles on screen.
enum Subtitle {
    Off,
    Embedded(i32),
    Sidecar(Captions),
}

/// A server that converts a film starts over for every seek it is sent, one after another, even for
/// those nobody waits for any more. A held arrow key would keep it busy for most of a minute.
/// So while one seek is under way only the newest wish is kept. It is sent when that seek lands, or
/// once the wishes have stopped changing for `QUIET` and the seek under way has had `PATIENCE`.
const QUIET: Duration = Duration::from_millis(250);
const PATIENCE: Duration = Duration::from_secs(1);

/// How much of a film or song is loaded ahead, by time, and by size at most. GStreamer's own limits
/// are 5 seconds and 2 MB, which a server that restarts outlasts. Up to 30 Mbit/s the time decides, so
/// the memory this takes grows with the bitrate. At 80 Mbit/s it is 13 seconds.
const AHEAD: ClockTime = ClockTime::from_seconds(35);
const AHEAD_BYTES: i32 = 128 << 20;
/// How full that is, in percent, once playback can begin, and when it is about to stop: 1.4 seconds or
/// 5 MB, and half of that.
const ENOUGH: i32 = 4;
const NEARLY_OUT: i32 = 2;
/// No more of a song than that is played after a failure: its clock can run on without any sound.
const SONG_LASTS_AT_MOST: Duration = Duration::from_secs(40);
/// How long a picture stands still before nothing more is left to show.
const STANDS: Duration = Duration::from_secs(1);

struct Wish {
    ms: u64,
    at: Instant,
}

/// Whether so many percent are enough to play, for a player that does or does not wait for data.
fn fills(loads_ahead: bool, is_waiting: bool, percent: i32) -> bool {
    percent
        >= match (loads_ahead, is_waiting) {
            (false, _) => 100,
            (true, true) => ENOUGH,
            (true, false) => NEARLY_OUT,
        }
}

pub struct InWindowPlayer {
    pipeline: gst::Element,
    embedded: Embedded,
    subtitle: Subtitle,
    surface: NativeSurface,
    info: PlaybackTelemetry,
    /// Where to seek next, once the first preroll or the seek under way allows it.
    pending_seek: Option<Wish>,
    /// The first preroll after a load, which always targets PAUSED. Given a PLAYING target, a
    /// playbin that finishes it queues its own step to PLAYING. A pause that lands before that
    /// step cancels it and leaves the playbin changing state for ever, so no later play works.
    preroll: bool,
    /// When the seek under way was sent.
    seeking: Option<Instant>,
    buffering: bool,
    hls: bool,
    /// Whether the pipeline is paused although the viewer has not paused it.
    held: bool,
    start: HeadStart,
    clock: FilmClock,
    reserve: Reserve,
    /// Whether this much is loaded ahead: a channel has no more than what was just broadcast.
    loads_ahead: bool,
    /// Why nothing more comes. What was loaded before that is shown first.
    failed: Option<(PlaybackError, Instant)>,
    /// The frame last seen, or the place in a song, and since when.
    shown: (u64, Instant),
}

impl InWindowPlayer {
    pub fn new(surface: NativeSurface) -> Result<Self> {
        gst::init().map_err(|_| PlaybackError::Pipeline("initialize"))?;
        // Diagnostic strings from network elements may contain signed PMS URLs.
        gst::log::set_active(false);
        prefer_hardware();
        // Linux distributions still ship the libsoup that crashes. The crash is not known
        // elsewhere, and neither is how this source does there.
        #[cfg(target_os = "linux")]
        crate::http_source::register()
            .map_err(|_| PlaybackError::Pipeline("register the HTTP source"))?;
        #[cfg(target_os = "linux")]
        crate::recording_source::register()
            .map_err(|_| PlaybackError::Pipeline("register the source for recordings"))?;
        let first = surface.clone();
        let next = surface.clone();
        let pool = Arc::new(FramePool::default());
        let preroll = pool.clone();
        let sink = AppSink::builder()
            .caps(&caps())
            .sync(true)
            .max_buffers(2)
            .callbacks(
                AppSinkCallbacks::builder()
                    .new_preroll(move |sink| {
                        present(
                            &preroll,
                            &first,
                            sink.pull_preroll().map_err(|_| gst::FlowError::Eos)?,
                        )
                    })
                    .new_sample(move |sink| {
                        present(
                            &pool,
                            &next,
                            sink.pull_sample().map_err(|_| gst::FlowError::Eos)?,
                        )
                    })
                    .build(),
            )
            .build();
        let pipeline = gst::ElementFactory::make("playbin")
            .property("video-sink", &sink)
            .property("text-sink", Embedded::sink())
            .property_from_str(
                "flags",
                "video+audio+soft-volume+deinterlace+soft-colorbalance",
            )
            .build()
            .map_err(|_| PlaybackError::Pipeline("create playbin"))?;
        let start = HeadStart::default();
        let clock = FilmClock::default();
        let reserve = Reserve::default();
        pipeline.connect("deep-element-added", false, {
            #[cfg(target_os = "linux")]
            let (start, reserve) = (start.clone(), reserve.clone());
            let clock = clock.clone();
            move |values| {
                let element = values.get(2)?.get::<gst::Element>().ok()?;
                clock.follow(&element);
                #[cfg(target_os = "linux")]
                if let Some(source) = element.downcast_ref::<crate::http_source::HttpSource>() {
                    source.follow(start.clone(), reserve.clone());
                }
                #[cfg(target_os = "linux")]
                if let Some(source) =
                    element.downcast_ref::<crate::recording_source::RecordingSource>()
                {
                    source.follow(reserve.clone());
                }
                None
            }
        });
        let embedded = Embedded::default();
        embedded.collect(&pipeline);
        Ok(Self {
            pipeline,
            embedded,
            subtitle: Subtitle::Off,
            surface,
            pending_seek: None,
            preroll: false,
            seeking: None,
            buffering: false,
            hls: false,
            held: false,
            start,
            clock,
            reserve,
            loads_ahead: false,
            failed: None,
            shown: (0, Instant::now()),
            info: PlaybackTelemetry {
                backend_name: "GStreamer",
                state: TransportState::Idle,
                media_key: String::new(),
                media_kind: MediaKind::Movie,
                position_ms: 0,
                duration_ms: 0,
                live_range_ms: None,
                buffered_ms: 0,
                volume: 100,
                muted: false,
                playback_rate: 1.0,
                presented_frames: 0,
                interop: ZeroCopyInteropHandle::CpuByteFrame {
                    width: 0,
                    height: 0,
                },
            },
        })
    }
    #[cfg(test)]
    pub(crate) fn playbin(&self) -> gst::Element {
        self.pipeline.clone()
    }
    fn state(&self, state: gst::State) -> Result<()> {
        self.pipeline
            .set_state(state)
            .map_err(|_| PlaybackError::Pipeline("change playback state"))?;
        Ok(())
    }
    pub(crate) fn audio(&mut self, volume: u8, muted: bool) {
        self.pipeline
            .set_property("volume", f64::from(volume) / 100.);
        self.pipeline.set_property("mute", muted);
        self.info.volume = volume;
        self.info.muted = muted;
    }
    pub(crate) fn local_streams(&self) -> Vec<crate::catalog::Stream> {
        let mut streams = Vec::new();
        let audio = self.pipeline.property::<i32>("current-audio");
        for (kind, name, fallback) in [(2, "audio", "Audio"), (3, "text", "Subtitle")] {
            let count = self.pipeline.property::<i32>(&format!("n-{name}"));
            for index in 0..count {
                let tags = self
                    .pipeline
                    .emit_by_name::<Option<gst::TagList>>(&format!("get-{name}-tags"), &[&index]);
                let label = tags
                    .as_ref()
                    .and_then(track_label)
                    .unwrap_or_else(|| format!("{fallback} {}", index + 1));
                streams.push(crate::catalog::Stream::local(
                    streams.len() as u64 + 1,
                    kind,
                    label,
                    kind == 2 && index == audio,
                ));
            }
        }
        streams
    }
    fn has_track(&self, kind: &str, index: i32) -> Result<()> {
        if (0..self.pipeline.property::<i32>(kind)).contains(&index) {
            Ok(())
        } else {
            Err(PlaybackError::MissingTrack)
        }
    }
    fn audio_track(&self, index: i32) -> Result<()> {
        self.has_track("n-audio", index)?;
        self.pipeline.set_property("current-audio", index);
        Ok(())
    }
    pub(crate) fn subtitle(&mut self, index: Option<i32>) -> Result<()> {
        self.subtitle = match index {
            Some(index) => {
                self.has_track("n-text", index)?;
                Subtitle::Embedded(index)
            }
            None => Subtitle::Off,
        };
        Ok(())
    }
    fn position(&self) -> Option<u64> {
        // Until a seek lands the pipeline still answers with where it was.
        self.pending_seek
            .as_ref()
            .map(|wish| wish.ms)
            .or_else(|| self.seeking.map(|_| self.info.position_ms))
            .or_else(|| {
                self.pipeline
                    .query_position::<ClockTime>()
                    .map(|t| t.mseconds())
            })
    }
    fn seekable(&self) -> Option<(u64, u64)> {
        let mut query = gst::query::Seeking::new(gst::Format::Time);
        if !self.pipeline.query(&mut query) {
            return None;
        }
        match query.result() {
            (
                true,
                gst::GenericFormattedValue::Time(Some(oldest)),
                gst::GenericFormattedValue::Time(Some(newest)),
            ) => Some((oldest.mseconds(), newest.mseconds())),
            _ => None,
        }
    }
    fn send_seek(&mut self, ms: u64, rate: f64) -> Result<()> {
        let begin = ClockTime::from_mseconds(ms);
        self.send_aim(Aim { ask: begin, begin }, rate)
    }
    fn send_aim(&mut self, aim: Aim, rate: f64) -> Result<()> {
        // From here on the demuxer has to get the pieces it asks for.
        self.start.set(false);
        self.clock.aims(aim);
        self.pipeline
            .seek(
                rate,
                gst::SeekFlags::FLUSH | gst::SeekFlags::ACCURATE,
                gst::SeekType::Set,
                aim.ask,
                gst::SeekType::None,
                ClockTime::NONE,
            )
            .map_err(|_| PlaybackError::Pipeline("seek"))?;
        self.seeking = Some(Instant::now());
        Ok(())
    }
    /// Notes whether there is still something loaded to show. Once there is not, a stream that failed
    /// before that has failed.
    fn look_at_reserve(&mut self) -> Result<()> {
        let now = Instant::now();
        let is_music = self.info.media_kind == MediaKind::Music;
        let progress = if is_music {
            self.info.position_ms
        } else {
            self.info.presented_frames
        };
        if progress != self.shown.0 || self.info.state != TransportState::Playing || self.held {
            self.shown = (progress, now);
        }
        let stands = now.duration_since(self.shown.1) >= STANDS;
        let is_settled = !self.preroll && self.seeking.is_none() && self.pending_seek.is_none();
        let lasts = self.loads_ahead
            && is_settled
            && !stands
            && progress > 0
            && self.info.state != TransportState::Idle;
        self.reserve.set(lasts);
        match self.failed.take() {
            // Its end says for itself whether it came too early.
            Some(_) if self.info.state == TransportState::Idle => Ok(()),
            Some((failure, since))
                if lasts && (!is_music || now.duration_since(since) < SONG_LASTS_AT_MOST) =>
            {
                self.failed = Some((failure, since));
                Ok(())
            }
            Some((failure, _)) => Err(failure),
            None => Ok(()),
        }
    }
    /// Sends the newest wish if its turn has come.
    fn send_wish(&mut self) {
        let due = self.seeking.is_none_or(|sent| {
            sent.elapsed() >= PATIENCE
                && self
                    .pending_seek
                    .as_ref()
                    .is_some_and(|wish| wish.at.elapsed() >= QUIET)
        });
        if !self.preroll
            && due
            && let Some(wish) = self.pending_seek.take()
        {
            // A stream that refuses plays on where it is, and the playhead shows that. Failing the
            // tick instead would give up on the stream.
            let _ = self.send_seek(wish.ms, self.info.playback_rate);
        }
    }
    fn seek(&mut self, ms: u64, rate: f64) -> Result<()> {
        if ms > ClockTime::MAX.mseconds() {
            return Err(PlaybackError::Pipeline("seek beyond the clock range"));
        }
        if self.preroll || self.seeking.is_some() {
            let at = Instant::now();
            self.pending_seek = Some(Wish { ms, at });
            self.start.set(self.preroll);
        } else {
            self.send_seek(ms, rate)?;
        }
        self.info.position_ms = ms;
        self.info.playback_rate = rate;
        Ok(())
    }
}

impl Drop for InWindowPlayer {
    fn drop(&mut self) {
        let _ = self.pipeline.set_state(gst::State::Null);
    }
}

impl PlaybackBackend for InWindowPlayer {
    fn load(&mut self, key: &str, kind: MediaKind, duration_ms: u64) -> Result<()> {
        self.state(gst::State::Null)?;
        self.embedded.clear();
        self.surface.clear();
        self.info.media_kind = kind;
        self.info.duration_ms = duration_ms;
        self.info.position_ms = 0;
        self.info.playback_rate = 1.;
        self.preroll = true;
        self.seeking = None;
        self.buffering = false;
        self.held = false;
        self.hls = url::Url::parse(key).is_ok_and(|url| url.path().ends_with(".m3u8"));
        self.pending_seek = None;
        self.start.set(false);
        self.reserve.set(false);
        self.failed = None;
        self.shown = (0, Instant::now());
        let is_remote = url::Url::parse(key).is_ok_and(|url| url.scheme() != "file");
        self.loads_ahead =
            is_remote && matches!(kind, MediaKind::Movie | MediaKind::Tv | MediaKind::Music);
        let (bytes, time) = if self.loads_ahead {
            (AHEAD_BYTES, AHEAD.nseconds() as i64)
        } else {
            (-1, -1)
        };
        self.pipeline.set_property("buffer-size", bytes);
        self.pipeline.set_property("buffer-duration", time);
        self.clock
            .opens(self.hls && matches!(kind, MediaKind::Movie | MediaKind::Tv));
        self.info.presented_frames = 0;
        #[cfg(target_os = "linux")]
        let key = &crate::recording_source::address(key, kind);
        self.pipeline.set_property("uri", key);
        self.subtitle(None)?;
        self.state(gst::State::Paused)?;
        self.info.state = TransportState::Playing;
        Ok(())
    }
    // While loading, only record what was asked for. `tick` applies it after preroll.
    fn play(&mut self) -> Result<()> {
        if !self.preroll && !self.held {
            self.state(gst::State::Playing)?;
        }
        self.info.state = TransportState::Playing;
        Ok(())
    }
    fn pause(&mut self) -> Result<()> {
        if !self.preroll {
            self.state(gst::State::Paused)?;
        }
        self.info.state = TransportState::Paused;
        Ok(())
    }
    fn seek_ms(&mut self, ms: u64) -> Result<()> {
        self.seek(ms, self.info.playback_rate)
    }
    fn hold(&mut self, held: bool) -> Result<()> {
        if held == self.held {
            return Ok(());
        }
        self.held = held;
        if self.preroll || self.info.state != TransportState::Playing {
            return Ok(());
        }
        self.state(if held {
            gst::State::Paused
        } else {
            gst::State::Playing
        })
    }
    fn set_rate(&mut self, rate: f64) -> Result<()> {
        if !rate.is_finite() {
            return Err(PlaybackError::Pipeline("apply playback speed"));
        }
        if rate != self.info.playback_rate {
            self.seek(
                self.position().unwrap_or(self.info.position_ms),
                rate.clamp(0.5, 2.0),
            )?;
        }
        Ok(())
    }
    /// Only an HLS stream does, as it plays. `set_rate` seeks, and starting over loses more time than
    /// a nudge wins back, so the player would be nudged again every second. In a file GStreamer
    /// cannot be relied on to do without a seek: it stops an MKV with subtitles that is asked to, and
    /// ignores it for TS. There a gap too small for a jump stays.
    fn nudge(&mut self, rate: f64) -> Result<()> {
        if !self.hls || rate == self.info.playback_rate {
            return Ok(());
        }
        let changed = self.pipeline.seek(
            rate,
            gst::SeekFlags::INSTANT_RATE_CHANGE,
            gst::SeekType::None,
            ClockTime::NONE,
            gst::SeekType::None,
            ClockTime::NONE,
        );
        if changed.is_ok() {
            self.info.playback_rate = rate;
        }
        Ok(())
    }
    fn tick(&mut self, _: u64) -> Result<()> {
        let bus = self
            .pipeline
            .bus()
            .ok_or(PlaybackError::Pipeline("read playback events"))?;
        while let Some(message) = bus.pop() {
            match message.view() {
                gst::MessageView::Error(_) => {
                    let failure = PlaybackError::Pipeline("decode this item");
                    if !self.reserve.lasts() {
                        return Err(failure);
                    }
                    self.failed.get_or_insert((failure, Instant::now()));
                }
                // The end of what played before a seek is not the end of what plays after it.
                gst::MessageView::Eos(_)
                    if self.info.media_kind != MediaKind::Photo && self.seeking.is_none() =>
                {
                    self.info.state = TransportState::Idle
                }
                gst::MessageView::Buffering(progress) => {
                    let is_enough = fills(self.loads_ahead, self.buffering, progress.percent());
                    self.buffering = !is_enough;
                }
                gst::MessageView::AsyncDone(_) if !self.preroll => {
                    self.seeking = None;
                    if let Some(aim) = self.clock.better_aim()
                        && self.pending_seek.is_none()
                    {
                        // Refused, it plays on from where the picture begins.
                        let _ = self.send_aim(aim, self.info.playback_rate);
                    }
                    self.send_wish();
                }
                gst::MessageView::AsyncDone(_) => {
                    self.preroll = false;
                    if matches!(self.info.media_kind, MediaKind::Movie | MediaKind::Tv)
                        && self.pipeline.property::<i32>("n-video") == 0
                    {
                        return Err(PlaybackError::Pipeline("decode the video track"));
                    }
                    if let Some(wish) = self.pending_seek.take() {
                        self.send_seek(wish.ms, self.info.playback_rate)?;
                    }
                    if self.info.state == TransportState::Playing {
                        self.play()?;
                    }
                }
                _ => {}
            }
        }
        self.send_wish();
        if let Some(pos) = self.position() {
            self.info.position_ms = pos;
        }
        if let Some(duration) = self.pipeline.query_duration::<ClockTime>() {
            self.info.duration_ms = duration.mseconds();
        }
        self.info.live_range_ms = (self.info.media_kind == MediaKind::LiveTv)
            .then(|| self.seekable())
            .flatten();
        let mut buffer = gst::query::Buffering::new(gst::Format::Time);
        if self.pipeline.query(&mut buffer)
            && let (_, gst::GenericFormattedValue::Time(Some(end)), _) = buffer.range()
        {
            self.info.buffered_ms = end.mseconds().saturating_sub(self.info.position_ms);
        } else {
            self.info.buffered_ms = 0;
        }
        if let Some(frame) = self.surface.latest() {
            self.info.presented_frames = frame.id;
            self.info.interop = ZeroCopyInteropHandle::CpuByteFrame {
                width: frame.size[0],
                height: frame.size[1],
            };
        }
        self.look_at_reserve()
    }
    fn telemetry(&self) -> PlaybackTelemetry {
        self.info.clone()
    }
}

#[derive(Clone, Copy)]
pub(crate) enum Setting {
    Audio(i32),
    Subtitle(Option<i32>),
    External(u64),
    Quality(crate::quality::Quality),
    Speed(crate::quality::Speed),
}

pub(crate) trait LivePlayer: PlaybackBackend {
    /// Where the player is, or is on its way to.
    fn sample(&mut self) -> Result<Option<u64>>;
    /// Where the player is, or `None` while it loads: a room moves on meanwhile, and a correction for
    /// that would start the loading over, once a second and for good on a server that needs longer.
    fn measured(&mut self) -> Result<Option<u64>> {
        self.sample()
    }
    /// Where the server is to begin preparing a stream that will play from `ms`. A player that asks
    /// for the first piece anyway starts sooner when the server begins there too.
    fn prepared_from(&self, _ms: u64) -> u64 {
        0
    }
    fn volume(&mut self, volume: u8, muted: bool) -> Result<()>;
    fn configure(&mut self, setting: Setting) -> Result<()>;
    fn external(&mut self, session: &crate::net::Session, key: &str) -> crate::net::Result<()>;
    fn caption(&self) -> Option<String> {
        None
    }
    /// Whether a subtitle line or a seek waits for the next tick.
    fn hurried(&self) -> bool {
        false
    }
    fn ready(&self) -> bool {
        true
    }
    // Track discovery only needs preroll. SyncPlay also needs uninterrupted playback.
    fn playback_ready(&self) -> bool {
        self.ready()
    }
}
impl LivePlayer for InWindowPlayer {
    fn sample(&mut self) -> Result<Option<u64>> {
        Ok(self.position())
    }
    fn measured(&mut self) -> Result<Option<u64>> {
        // Before the first preroll a seek only replaces the wish that waits for it.
        let landed = self.preroll || self.seeking.is_none();
        Ok(self.position().filter(|_| landed))
    }
    // `HeadStart` needs the app's own HTTP source.
    fn prepared_from(&self, ms: u64) -> u64 {
        if cfg!(target_os = "linux") { ms } else { 0 }
    }
    fn volume(&mut self, volume: u8, muted: bool) -> Result<()> {
        self.audio(volume, muted);
        Ok(())
    }
    fn ready(&self) -> bool {
        !self.preroll
    }
    fn playback_ready(&self) -> bool {
        self.ready() && self.seeking.is_none() && !self.buffering && self.info.presented_frames > 0
    }
    fn caption(&self) -> Option<String> {
        let position = self.info.position_ms;
        match &self.subtitle {
            Subtitle::Off => None,
            Subtitle::Embedded(index) => self.embedded.at(*index, position),
            Subtitle::Sidecar(captions) => captions.at(position),
        }
    }
    fn hurried(&self) -> bool {
        self.pending_seek.is_some()
            || self.seeking.is_some()
            || !matches!(self.subtitle, Subtitle::Off)
    }
    fn external(&mut self, session: &crate::net::Session, key: &str) -> crate::net::Result<()> {
        let captions = Captions::default();
        if !captions.sidecar(&session.subtitle_text(key)?) {
            return Err(PlaybackError::SubtitleFormat.into());
        }
        self.subtitle = Subtitle::Sidecar(captions);
        Ok(())
    }
    fn configure(&mut self, setting: Setting) -> Result<()> {
        match setting {
            Setting::Audio(i) => self.audio_track(i),
            Setting::Subtitle(i) => self.subtitle(i),
            Setting::Speed(speed) => self.set_rate(speed.rate()),
            _ => Err(PlaybackError::Pipeline("apply that setting")),
        }
    }
}
impl LivePlayer for crate::playback::MpvIpcBackend {
    fn playback_ready(&self) -> bool {
        self.can_play()
    }
    fn external(&mut self, session: &crate::net::Session, key: &str) -> crate::net::Result<()> {
        Ok(self.add_subtitle(session.stream(key)?.as_str())?)
    }
    fn sample(&mut self) -> Result<Option<u64>> {
        self.sample_position()
    }
    fn measured(&mut self) -> Result<Option<u64>> {
        let position = self.sample_position()?;
        Ok(position.filter(|_| self.can_play()))
    }
    fn volume(&mut self, volume: u8, muted: bool) -> Result<()> {
        self.set_audio(volume, muted)
    }
    fn configure(&mut self, setting: Setting) -> Result<()> {
        match setting {
            Setting::Audio(i) => self.audio_track(i as u32 + 1),
            Setting::Subtitle(i) => self.subtitle_track(i.map(|idx| idx as u32 + 1)),
            Setting::Speed(speed) => self.set_rate(speed.rate()),
            _ => Err(PlaybackError::Rejected("setting")),
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};

    #[test]
    fn negotiated_hdr_and_sdr_keep_their_transfer()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        use rune::image::{Matrix, Transfer};
        gst::init()?;
        for (name, transfer, matrix) in [
            ("bt2100-pq", Transfer::Pq, Matrix::Bt2020),
            ("bt2100-hlg", Transfer::Hlg, Matrix::Bt2020),
            ("bt709", Transfer::Bt709, Matrix::Bt709),
        ] {
            let info = color_info(name.parse()?);
            assert_eq!((info.transfer, info.matrix), (transfer, matrix));
        }
        Ok(())
    }
    #[test]
    fn p010_keeps_ten_bit_samples_and_hdr_metadata()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        gst::init()?;
        let info = VideoInfo::builder(VideoFormat::P01010le, 4, 2)
            .colorimetry(&"bt2100-pq".parse()?)
            .build()?;
        let negotiated = info.to_caps()?;
        assert!(caps().can_intersect(&negotiated));
        let data: Vec<u8> = (65_u16..77).flat_map(|v| (v << 6).to_le_bytes()).collect();
        let buffer = gst::Buffer::from_slice(data.clone());
        let sample = gst::Sample::builder()
            .caps(&negotiated)
            .buffer(&buffer)
            .build();
        let surface = NativeSurface::new();
        present(&Arc::new(FramePool::default()), &surface, sample)?;
        let frame = surface.latest().ok_or("missing HDR frame")?;
        let bytes = frame.bytes().ok_or("missing HDR planes")?;
        assert_eq!(bytes.format, Format::P010Video);
        assert_eq!(bytes.color.transfer, rune::image::Transfer::Pq);
        assert_eq!(bytes.planes[0], data[..16]);
        assert_eq!(bytes.planes[1], data[16..]);
        Ok(())
    }

    #[test]
    fn pool_reuses_planes_only_after_release() -> std::result::Result<(), &'static str> {
        let pool = FramePool::default();
        let mut first = pool.take().ok_or("missing frame buffer")?;
        first[0].resize(4096, 0);
        first[1].resize(2048, 0);
        let ptrs = first.each_ref().map(|p| p.as_ptr());
        let _second = pool.take().ok_or("missing frame buffer")?;
        let _third = pool.take().ok_or("missing frame buffer")?;
        assert!(pool.take().is_none());
        pool.recycle(first);
        let recycled = pool.take().ok_or("missing frame buffer")?;
        assert_eq!(recycled.each_ref().map(|p| p.as_ptr()), ptrs);
        Ok(())
    }
    #[test]
    fn ffmpeg_clip_reaches_rune_and_obeys_transport()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("clip.mp4");
        let sub = dir.path().join("embedded.srt");
        std::fs::write(
            &sub,
            "1\n00:00:00,200 --> 00:00:00,950\nEmbedded subtitle\n\n2\n00:00:01,200 --> 00:00:02,900\nAfter seek\n\n",
        )?;
        assert!(
            std::process::Command::new("ffmpeg")
                .args([
                    "-loglevel",
                    "error",
                    "-f",
                    "lavfi",
                    "-i",
                    "testsrc2=size=1344x756:rate=24",
                    "-i",
                ])
                .arg(sub)
                .args([
                    "-c:s",
                    "mov_text",
                    "-preset",
                    "ultrafast",
                    "-t",
                    "3",
                    "-c:v",
                    "libx264"
                ])
                .arg(&path)
                .status()?
                .success()
        );
        let surface = NativeSurface::new();
        let mut player = InWindowPlayer::new(surface.clone())?;
        let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
        player.load(url.as_str(), MediaKind::Movie, 3000)?;
        assert!(!player.playback_ready());
        let start = std::time::Instant::now();
        while player.telemetry().presented_frames < 4 {
            assert!(start.elapsed().as_secs() < 6);
            std::thread::sleep(std::time::Duration::from_millis(15));
            player.tick(0)?;
        }
        assert!(player.playback_ready());
        player.subtitle(Some(0))?;
        player.seek_ms(250)?;
        assert!(!player.playback_ready());
        let cue_start = std::time::Instant::now();
        while player.caption().is_none() || !player.playback_ready() {
            assert!(cue_start.elapsed().as_secs() < 6, "no embedded cue");
            std::thread::sleep(std::time::Duration::from_millis(15));
            player.tick(0)?;
        }
        assert_eq!(player.caption().as_deref(), Some("Embedded subtitle"));
        player.pause()?;
        let frame = surface.latest().ok_or("no Rune frame")?;
        let bytes = frame.bytes().ok_or("missing pixel planes")?;
        assert_eq!((bytes.width, bytes.height), (1344, 756));
        assert_eq!(bytes.format, Format::Nv12Video);
        let pixels = bytes.planes[1]
            .as_chunks::<2>()
            .0
            .iter()
            .enumerate()
            .map(|(i, uv)| {
                let width = bytes.width as usize;
                let y = bytes.planes[0][i / (width / 2) * 2 * width + i % (width / 2) * 2];
                rune_media_surface::native_surface::nv12_reference(
                    y,
                    uv[0],
                    uv[1],
                    bytes.format,
                    bytes.color,
                )
            });
        assert!(pixels.clone().any(|[r, g, _]| r > 0.5 && g < 0.1));
        assert!(pixels.clone().any(|[r, g, _]| g > 0.5 && r < 0.1));
        let sub = dir.path().join("external.srt");
        std::fs::write(
            &sub,
            "1\n00:00:00,000 --> 00:00:02,900\nExternal subtitle\n\n",
        )?;
        let captions = Captions::default();
        assert!(captions.sidecar(&std::fs::read_to_string(sub)?));
        player.subtitle = Subtitle::Sidecar(captions);
        assert_eq!(player.caption().as_deref(), Some("External subtitle"));
        player.load(url.as_str(), MediaKind::Movie, 3000)?;
        assert!(player.caption().is_none(), "sidecar leaked across loads");
        let (tel, cue) = crate::headless::capture_frame(&mut player, 1000, Some(0))?;
        assert_eq!(tel.state, TransportState::Paused);
        assert!(tel.position_ms >= 1200);
        assert_eq!(cue.as_deref(), Some("After seek"));
        player.subtitle(None)?;
        player.set_rate(1.5)?;
        assert_eq!(player.telemetry().playback_rate, 1.5);
        player.seek_ms(1500)?;
        player.set_rate(1.015)?;
        player.play()?;
        let seek_start = std::time::Instant::now();
        while !player.playback_ready() || player.telemetry().position_ms < 1500 {
            assert!(
                seek_start.elapsed().as_secs() < 6,
                "post-seek playback never settled: {:?}",
                player.telemetry()
            );
            std::thread::sleep(std::time::Duration::from_millis(15));
            player.tick(0)?;
        }
        assert!(
            (1500..2900).contains(&player.telemetry().position_ms),
            "unexpected post-seek position: {:?}",
            player.telemetry()
        );
        assert!(surface.latest().is_some_and(|f| f.size == [1344, 756]));
        Ok(())
    }

    type TestResult = std::result::Result<(), Box<dyn std::error::Error>>;

    /// Up to `max`, different on every call.
    fn random(max: u64) -> u64 {
        use std::hash::{BuildHasher, RandomState};
        RandomState::new().hash_one(()) % (max + 1)
    }

    fn run_for(player: &mut InWindowPlayer, wait: Duration) -> Result<()> {
        let start = Instant::now();
        loop {
            player.tick(0)?;
            let left = wait.saturating_sub(start.elapsed());
            if left.is_zero() {
                return Ok(());
            }
            std::thread::sleep(left.min(Duration::from_millis(2)));
        }
    }

    /// Loads `url` again and again, pausing and resuming at random moments from the first
    /// instant on, and changing tracks while paused. Every resume has to move the playhead.
    fn pause_and_resume_at_random(url: &str, rounds: u32) -> TestResult {
        let mut player = InWindowPlayer::new(NativeSurface::new())?;
        let sink = gst::ElementFactory::make("fakesink")
            .property("sync", true)
            .build()?;
        player.pipeline.set_property("audio-sink", &sink);
        for round in 0..rounds {
            player.load(url, MediaKind::Movie, 20_000)?;
            let at_once = round % 2 == 0;
            if at_once {
                let start = Instant::now();
                while !player.ready() {
                    assert!(start.elapsed().as_secs() < 20, "preroll timed out");
                    player.tick(0)?;
                    std::thread::yield_now();
                }
            }
            for pause in 0..4 {
                // The moment preroll ends is the one that used to hang.
                if pause > 0 || !at_once {
                    run_for(&mut player, Duration::from_millis(random(40)))?;
                }
                player.pause()?;
                if player.ready() {
                    let count = |name| player.pipeline.property::<i32>(name);
                    let (audio, text) = (count("n-audio"), count("n-text"));
                    if audio > 0 {
                        player.audio_track(i32::try_from(random(9))? % audio)?;
                    }
                    if text > 0 {
                        player.subtitle((random(1) == 0).then_some(0))?;
                    }
                }
                run_for(&mut player, Duration::from_millis(random(20)))?;
                let held = player.telemetry().position_ms;
                player.play()?;
                let start = Instant::now();
                while player.telemetry().position_ms <= held {
                    assert!(
                        start.elapsed().as_secs() < 20,
                        "round {round}, pause {pause}: stuck at {held} ms, {:?}",
                        player.pipeline.state(ClockTime::ZERO)
                    );
                    run_for(&mut player, Duration::from_millis(5))?;
                }
            }
        }
        Ok(())
    }

    #[test]
    fn a_nudge_seeks_nowhere_and_leaves_files_alone() -> TestResult {
        let dir = tempfile::tempdir()?;
        let sub = dir.path().join("lines.srt");
        // Long enough that the file is still being read when the speed changes, with lines to come.
        let lines = (10..30).map(|s| format!("{s}\n00:00:{s},000 --> 00:00:{s},900\nLine\n\n"));
        std::fs::write(&sub, lines.collect::<String>())?;
        let files = ["lines.mkv", "stream.m3u8"].map(|name| dir.path().join(name));
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64"])
                .arg("-i")
                .arg(sub)
                .args([
                    "-map", "0", "-map", "1", "-c:v", "libx264", "-c:s", "srt", "-t", "30"
                ])
                .arg(&files[0])
                .args(["-map", "0", "-c:v", "libx264", "-g", "25", "-t", "30"])
                .args(["-hls_time", "1", "-hls_list_size", "0"])
                .arg(&files[1])
                .status()?
                .success()
        );
        for path in files {
            let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
            let mut player = InWindowPlayer::new(NativeSurface::new())?;
            player.load(url.as_str(), MediaKind::Movie, 30_000)?;
            for rate in [1.0, 1.03, 1.0] {
                player.nudge(rate)?;
                let file = url.path().ends_with(".mkv");
                let expected = if file { 1.0 } else { rate };
                assert_eq!(player.telemetry().playback_rate, expected);
                assert!(player.seeking.is_none(), "it started over");
                let (start, from) = (Instant::now(), player.telemetry().position_ms);
                while !player.playback_ready() || player.telemetry().position_ms < from + 700 {
                    assert!(start.elapsed().as_secs() < 20, "{url} stopped at {rate}");
                    run_for(&mut player, Duration::from_millis(5))?;
                }
            }
        }
        Ok(())
    }

    /// Serves a whole HLS stream the way PMS does when asked to begin at `starts_at`, and says which
    /// pieces are asked for. For one that is not there it answers as a server that is starting.
    #[cfg(target_os = "linux")]
    fn stream_from(
        dir: std::path::PathBuf,
        starts_at: f64,
    ) -> std::io::Result<(String, std::sync::mpsc::Receiver<String>)> {
        stream_until(dir, starts_at, Arc::new(Outage::from(usize::MAX, HANGS_UP)))
    }

    /// A server goes away when it is asked for a certain piece, so what a player has by then is known
    /// however slow the machine is.
    #[cfg(target_os = "linux")]
    struct Outage {
        piece: usize,
        /// The status it answers with then, or [`HANGS_UP`].
        how: u16,
        is_gone: AtomicBool,
        is_over: AtomicBool,
    }

    #[cfg(target_os = "linux")]
    impl Outage {
        fn from(piece: usize, how: u16) -> Self {
            Self {
                piece,
                how,
                is_gone: AtomicBool::new(false),
                is_over: AtomicBool::new(false),
            }
        }
        /// How to answer a request for `name`, if not with what it asks for.
        fn refuses(&self, name: &str) -> Option<u16> {
            let piece = name.strip_suffix(".ts").and_then(|n| n.parse().ok());
            if piece.is_some_and(|piece: usize| piece >= self.piece) {
                self.is_gone.store(true, Ordering::Release);
            }
            let is_gone = self.is_gone.load(Ordering::Acquire);
            (is_gone && !self.is_over.load(Ordering::Acquire)).then_some(self.how)
        }
    }

    /// As `stream_from`, from a server that goes away.
    #[cfg(target_os = "linux")]
    fn stream_until(
        dir: std::path::PathBuf,
        starts_at: f64,
        outage: Arc<Outage>,
    ) -> std::io::Result<(String, std::sync::mpsc::Receiver<String>)> {
        use std::io::{BufRead, BufReader, Write};
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let address = format!(
            "http://{}/start.m3u8?offset={starts_at}",
            listener.local_addr()?
        );
        let (tx, asked) = std::sync::mpsc::channel();
        std::thread::spawn(move || -> std::io::Result<()> {
            for socket in listener.incoming() {
                let mut socket = socket?;
                let (dir, tx, outage) = (dir.clone(), tx.clone(), outage.clone());
                std::thread::spawn(move || -> std::io::Result<()> {
                    let mut lines = BufReader::new(socket.try_clone()?).lines();
                    while let Some(request) = lines.next() {
                        let request = request?;
                        for line in lines.by_ref() {
                            if line?.is_empty() {
                                break;
                            }
                        }
                        let path = request.split(' ').nth(1).unwrap_or_default();
                        let name = path.split('?').next().unwrap_or_default();
                        let name = name.trim_start_matches('/');
                        match outage.refuses(name) {
                            None => {}
                            Some(HANGS_UP) => return Ok(()),
                            Some(status) => {
                                write!(
                                    socket,
                                    "HTTP/1.1 {status} Gone\r\nContent-Length: 0\r\n\r\n"
                                )?;
                                continue;
                            }
                        }
                        let Ok(mut body) = std::fs::read(dir.join(name)) else {
                            let starting = "HTTP/1.1 503 Starting\r\nContent-Length: 0\r\n\r\n";
                            socket.write_all(starting.as_bytes())?;
                            continue;
                        };
                        if name == "start.m3u8" {
                            let start = format!("#EXTM3U\n#EXT-X-START:TIME-OFFSET={starts_at}");
                            let text = String::from_utf8_lossy(&body);
                            body = text.replacen("#EXTM3U", &start, 1).into_bytes();
                        } else {
                            let _ = tx.send(name.to_owned());
                        }
                        let size = body.len();
                        write!(socket, "HTTP/1.1 200 OK\r\nContent-Length: {size}\r\n\r\n")?;
                        socket.write_all(&body)?;
                    }
                    Ok(())
                });
            }
            Ok(())
        });
        Ok((address, asked))
    }

    const HANGS_UP: u16 = 1;

    /// A film of a minute in pieces of two seconds, with its time stamps where Plex begins them.
    #[cfg(target_os = "linux")]
    fn minute(dir: &std::path::Path) -> TestResult {
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64:rate=24"])
                .args(["-c:v", "libx264", "-g", "48", "-sc_threshold", "0"])
                .args(["-t", "60", "-hls_time", "2", "-hls_playlist_type", "vod"])
                .args(["-muxdelay", "0", "-output_ts_offset", "10"])
                .args(["-hls_segment_filename"])
                .arg(dir.join("%05d.ts"))
                .arg(dir.join("start.m3u8"))
                .status()?
                .success()
        );
        Ok(())
    }

    /// Runs `test` for every case at once, as most of what these tests do is wait for a film.
    #[cfg(target_os = "linux")]
    fn side_by_side<T: Copy + Send + std::fmt::Debug, const N: usize>(
        cases: [T; N],
        test: impl Fn(T) -> TestResult + Sync,
    ) -> TestResult {
        std::thread::scope(|scope| {
            let run = cases.map(|case| {
                let test = &test;
                scope.spawn(move || test(case).map_err(|e| format!("{case:?}: {e}")))
            });
            for (case, run) in cases.into_iter().zip(run) {
                run.join().map_err(|_| format!("{case:?} failed"))??;
            }
            Ok(())
        })
    }

    /// Ticks `player` until `done`.
    #[cfg(target_os = "linux")]
    fn run_until(
        player: &mut InWindowPlayer,
        done: impl Fn(&InWindowPlayer) -> bool,
    ) -> TestResult {
        let start = Instant::now();
        while !done(player) {
            assert!(start.elapsed().as_secs() < 30, "{:?}", player.telemetry());
            run_for(player, Duration::from_millis(5))?;
        }
        Ok(())
    }

    /// What `level` says of each of the player's queues of this kind. How much is loaded cannot be told
    /// from what a server has sent: some of that is still on its way, and a reset can lose it.
    #[cfg(target_os = "linux")]
    fn queues(
        player: &InWindowPlayer,
        kind: &str,
        level: fn(gst::Element) -> u64,
    ) -> impl Iterator<Item = u64> {
        let playbin = player.playbin();
        let bin = playbin.downcast_ref::<gst::Bin>();
        let queues = bin.map(|bin| bin.iterate_all_by_element_factory_name(kind));
        queues.into_iter().flatten().flatten().map(level)
    }

    /// How many ms of a stream in pieces wait in the player.
    #[cfg(target_os = "linux")]
    fn pieces_ahead(player: &InWindowPlayer) -> u64 {
        let time = |queue: gst::Element| {
            let pads = queue.sink_pads().into_iter();
            let levels = pads.map(|pad| pad.property::<u64>("current-level-time"));
            levels.max().unwrap_or(0) / 1_000_000
        };
        queues(player, "multiqueue", time).max().unwrap_or(0)
    }

    /// How many bytes of a film that plays as its file wait in the player, before and after it is
    /// taken apart.
    #[cfg(target_os = "linux")]
    fn bytes_ahead(player: &InWindowPlayer) -> u64 {
        let whole = |queue: gst::Element| u64::from(queue.property::<u32>("current-level-bytes"));
        let parts = |queue: gst::Element| {
            let pads = queue.sink_pads().into_iter();
            let levels = pads.map(|pad| u64::from(pad.property::<u32>("current-level-bytes")));
            levels.sum()
        };
        queues(player, "queue2", whole).sum::<u64>()
            + queues(player, "multiqueue", parts).sum::<u64>()
    }

    /// Plays on until the player says that its stream is lost, and says where that was. By then a
    /// decoder can still hold the last second, which comes when the film goes on from there.
    #[cfg(target_os = "linux")]
    fn run_until_lost(player: &mut InWindowPlayer) -> u64 {
        let start = Instant::now();
        while player.tick(0).is_ok() && !player.telemetry().is_cut_short() {
            assert!(start.elapsed().as_secs() < 30, "{:?}", player.telemetry());
            std::thread::sleep(Duration::from_millis(5));
        }
        player.telemetry().position_ms
    }

    #[test]
    #[cfg(target_os = "linux")]
    fn a_converted_film_loads_half_a_minute_ahead_and_shows_all_of_it() -> TestResult {
        let dir = tempfile::tempdir()?;
        minute(dir.path())?;
        let (url, _asked) = stream_from(dir.path().to_owned(), 0.0)?;
        let mut player = InWindowPlayer::new(NativeSurface::new())?;
        player.load(&url, MediaKind::Movie, 60_000)?;
        player.pause()?;
        run_until(&mut player, |player| pieces_ahead(player) >= 30_000)?;
        drop(player);
        side_by_side([HANGS_UP, 503], |how| {
            // The first five pieces are ten seconds.
            let outage = Arc::new(Outage::from(5, how));
            let (url, _asked) = stream_until(dir.path().to_owned(), 0.0, outage)?;
            let mut player = InWindowPlayer::new(NativeSurface::new())?;
            player.load(&url, MediaKind::Movie, 60_000)?;
            run_until(&mut player, |player| player.telemetry().position_ms > 500)?;
            player.nudge(2.0)?;
            let ended = run_until_lost(&mut player);
            assert!(ended >= 8_800, "it ended at {ended} ms");
            Ok(())
        })
    }

    #[test]
    #[cfg(target_os = "linux")]
    fn a_server_that_is_back_in_time_is_never_missed() -> TestResult {
        let dir = tempfile::tempdir()?;
        minute(dir.path())?;
        side_by_side([HANGS_UP, 503], |how| {
            let outage = Arc::new(Outage::from(5, how));
            let (url, _asked) = stream_until(dir.path().to_owned(), 0.0, outage.clone())?;
            let mut player = InWindowPlayer::new(NativeSurface::new())?;
            player.load(&url, MediaKind::Movie, 60_000)?;
            run_until(&mut player, |player| player.telemetry().position_ms > 500)?;
            // Paused, it cannot run out first on a slow machine.
            player.pause()?;
            run_until(&mut player, |_| outage.is_gone.load(Ordering::Acquire))?;
            // GStreamer itself asks again too, but gives up sooner.
            run_for(&mut player, Duration::from_secs(5))?;
            outage.is_over.store(true, Ordering::Release);
            player.play()?;
            player.nudge(4.0)?;
            run_until(&mut player, |player| {
                player.telemetry().position_ms > 14_000
            })
        })
    }

    /// With less left than is loaded ahead, the end of the stream arrives before the first jump.
    #[test]
    #[cfg(target_os = "linux")]
    fn the_last_seconds_of_a_converted_film_are_all_shown() -> TestResult {
        let dir = tempfile::tempdir()?;
        minute(dir.path())?;
        side_by_side(["start", "jump"], |how| {
            let starts_at = if how == "start" { 55.5 } else { 0.0 };
            let (url, _asked) = stream_from(dir.path().to_owned(), starts_at)?;
            let mut player = InWindowPlayer::new(NativeSurface::new())?;
            player.load(&url, MediaKind::Movie, 60_000)?;
            if how == "jump" {
                run_until(&mut player, |player| player.telemetry().position_ms > 500)?;
            }
            player.seek_ms(55_500)?;
            run_until(&mut player, |player| {
                player.telemetry().state == TransportState::Idle
            })?;
            let last = player.telemetry().position_ms;
            assert!(last > 59_000, "it ended at {last} ms");
            Ok(())
        })
    }

    /// Serves a film as its file, as a Plex server does that can be stopped: then it resets every
    /// connection and refuses new ones.
    #[cfg(target_os = "linux")]
    struct Original {
        url: String,
        /// The server ends with this.
        switch: Arc<Switch>,
    }

    #[cfg(target_os = "linux")]
    struct Switch {
        is_stopped: AtomicBool,
        /// How far into the file it sends, except to a request that begins after that: an MP4 has its
        /// index there.
        sends_to: AtomicU64,
    }

    #[cfg(target_os = "linux")]
    impl Original {
        fn serve(path: std::path::PathBuf) -> std::io::Result<Self> {
            let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
            let address = listener.local_addr()?;
            let name = path.file_name().unwrap_or_default().to_string_lossy();
            let url = format!("http://{address}/{name}");
            let switch = Arc::new(Switch {
                is_stopped: AtomicBool::new(false),
                sends_to: AtomicU64::new(u64::MAX),
            });
            let watched = Arc::downgrade(&switch);
            std::thread::spawn(move || -> std::io::Result<()> {
                let mut listener = Some(listener);
                while let Some(switch) = watched.upgrade() {
                    if switch.is_stopped.load(Ordering::Acquire) {
                        listener = None;
                    } else {
                        let open = match listener.take() {
                            Some(open) => open,
                            None => std::net::TcpListener::bind(address)?,
                        };
                        open.set_nonblocking(true)?;
                        if let Ok((socket, _)) = open.accept() {
                            let (path, watched) = (path.clone(), watched.clone());
                            std::thread::spawn(move || Self::answer(socket, &path, &watched));
                        }
                        listener = Some(open);
                    }
                    std::thread::sleep(Duration::from_millis(1));
                }
                Ok(())
            });
            Ok(Self { url, switch })
        }

        fn stop(&self, is_stopped: bool) {
            self.switch.is_stopped.store(is_stopped, Ordering::Release);
        }

        fn send_to(&self, end: u64) {
            self.switch.sends_to.store(end, Ordering::Release);
        }

        fn answer(
            mut socket: std::net::TcpStream,
            path: &std::path::Path,
            switch: &std::sync::Weak<Switch>,
        ) -> std::io::Result<()> {
            use std::io::{Read, Seek, SeekFrom, Write};
            socket.set_nonblocking(false)?;
            // A connection that is closed before all of the request is read is reset, so the last byte
            // stays until the answer is out.
            let mut request = vec![];
            let mut byte = [0];
            while !request.ends_with(b"\r\n\r") {
                socket.read_exact(&mut byte)?;
                request.push(byte[0]);
            }
            let request = String::from_utf8_lossy(&request).to_lowercase();
            let from = request.split("range: bytes=").nth(1);
            let from = from.and_then(|range| range.split('-').next()?.parse().ok());
            let mut file = std::fs::File::open(path)?;
            let size = file.metadata()?.len();
            let start = from.unwrap_or(0);
            let status = if from.is_some() {
                format!(
                    "206 Partial Content\r\nContent-Range: bytes {start}-{}/{size}",
                    size - 1
                )
            } else {
                "200 OK\r\nAccept-Ranges: bytes".to_owned()
            };
            let length = size - start;
            write!(
                socket,
                "HTTP/1.1 {status}\r\nConnection: close\r\nContent-Length: {length}\r\n\r\n"
            )?;
            file.seek(SeekFrom::Start(start))?;
            socket.set_write_timeout(Some(Duration::from_millis(20)))?;
            let mut at = start;
            let mut block = vec![0; 64 * 1024];
            let mut rest = 0..0;
            while at < size {
                let Some(switch) = switch.upgrade() else {
                    return Ok(());
                };
                if switch.is_stopped.load(Ordering::Acquire) {
                    return Ok(());
                }
                let end = switch.sends_to.load(Ordering::Acquire);
                if start < end && at >= end {
                    std::thread::sleep(Duration::from_millis(1));
                    continue;
                }
                if rest.is_empty() {
                    rest = 0..file.read(&mut block)?;
                }
                match socket.write(&block[rest.clone()]) {
                    Ok(written) => {
                        rest.start += written;
                        at += written as u64;
                    }
                    Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {}
                    Err(e) => return Err(e),
                }
            }
            socket.read_exact(&mut byte)
        }
    }

    /// A film of 42 seconds that really has so many Mbit/s: a small one lasts long in any buffer. An
    /// MP4 keeps its index at the end. Also says how many bytes a millisecond takes.
    #[cfg(target_os = "linux")]
    fn heavy(
        dir: &std::path::Path,
        name: &str,
        mbits: u64,
    ) -> std::result::Result<(std::path::PathBuf, u64), Box<dyn std::error::Error>> {
        let ffmpeg = |args: String| -> TestResult {
            let args = args.split(' ');
            let status = std::process::Command::new("ffmpeg")
                .current_dir(dir)
                .args(args)
                .status()?;
            assert!(status.success());
            Ok(())
        };
        // With a larger one so short a clip has far more than it is told to.
        let burst = mbits / 4;
        let encoder = if name.starts_with("hevc") {
            format!(
                "libx265 -tag:v hvc1 -x265-params \
                 log-level=error:keyint=24:vbv-maxrate={mbits}000:vbv-bufsize={burst}000"
            )
        } else {
            format!("libx264 -g 24 -minrate {mbits}M -maxrate {mbits}M -bufsize {burst}M")
        };
        ffmpeg(format!(
            "-loglevel error -f lavfi -i testsrc2=size=640x360:rate=24,noise=alls=80:allf=t \
             -f lavfi -i sine=sample_rate=48000 -t 1 -pix_fmt yuv420p -b:v {mbits}M \
             -c:v {encoder} -preset ultrafast -c:a aac part-{name}"
        ))?;
        ffmpeg(format!(
            "-loglevel error -stream_loop 41 -i part-{name} -map 0 -c copy {name}"
        ))?;
        let film = dir.join(name);
        let per_ms = std::fs::metadata(&film)?.len() / 42_000;
        assert!(per_ms > mbits * 100, "{per_ms} bytes in a millisecond");
        Ok((film, per_ms))
    }

    #[test]
    #[cfg(target_os = "linux")]
    fn an_original_film_loads_half_a_minute_ahead_and_shows_all_of_it() -> TestResult {
        let dir = tempfile::tempdir()?;
        let films = [
            ("h264.mkv", 25),
            ("hevc.mp4", 25),
            ("hevc.mkv", 12),
            ("h264.mp4", 12),
        ];
        side_by_side(films, |(name, mbits)| {
            let (film, per_ms) = heavy(dir.path(), name, mbits)?;
            let served = Original::serve(film)?;
            let mut player = InWindowPlayer::new(NativeSurface::new())?;
            player.load(&served.url, MediaKind::Movie, 42_000)?;
            player.pause()?;
            // On a slow machine all of that can be there before the first picture is.
            run_until(&mut player, |player| {
                player.playback_ready() && bytes_ahead(player) >= 30_000 * per_ms
            })?;

            // After a jump it gets the film up to 10 s, and then the server is stopped.
            served.send_to(10_000 * per_ms);
            player.seek_ms(4_000)?;
            run_until(&mut player, |player| {
                player.playback_ready() && bytes_ahead(player) >= 5_000 * per_ms
            })?;
            served.stop(true);
            player.play()?;
            let ended = run_until_lost(&mut player);
            assert!(ended >= 8_000, "it ended at {ended} ms");
            Ok(())
        })
    }

    #[test]
    #[cfg(target_os = "linux")]
    fn an_original_film_goes_on_loading_when_its_server_is_back() -> TestResult {
        let dir = tempfile::tempdir()?;
        let (film, per_ms) = heavy(dir.path(), "h264.mkv", 12)?;
        let served = Original::serve(film)?;
        served.send_to(10_000 * per_ms);
        let mut player = InWindowPlayer::new(NativeSurface::new())?;
        player.load(&served.url, MediaKind::Movie, 42_000)?;
        run_until(&mut player, |player| player.telemetry().position_ms > 500)?;
        // Paused, it cannot run out first on a slow machine.
        player.pause()?;
        run_until(&mut player, |player| bytes_ahead(player) >= 5_000 * per_ms)?;
        served.stop(true);
        run_for(&mut player, Duration::from_millis(2_500))?;
        served.send_to(u64::MAX);
        served.stop(false);
        run_until(&mut player, |player| bytes_ahead(player) >= 30_000 * per_ms)
    }

    /// In a room everybody waits for a player that is not ready.
    #[test]
    fn a_player_is_ready_long_before_all_of_it_is_loaded() {
        assert!(!fills(true, true, ENOUGH - 1) && fills(true, true, ENOUGH));
        // It plays on until it really runs out.
        assert!(fills(true, false, NEARLY_OUT) && !fills(true, false, NEARLY_OUT - 1));
        assert!(!fills(false, false, 99));
    }

    /// A Plex server starts over for a piece from before the place it was told to begin at.
    #[test]
    #[cfg(target_os = "linux")]
    fn a_stream_opens_where_it_resumes_and_still_goes_back() -> TestResult {
        let dir = tempfile::tempdir()?;
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64:rate=24"])
                .args(["-c:v", "libx264", "-g", "48", "-sc_threshold", "0"])
                .args(["-t", "60", "-hls_time", "2", "-hls_playlist_type", "vod"])
                // FFmpeg starts the time stamps at 1.4 s, and Plex at 10 s.
                .args(["-output_ts_offset", "8.6"])
                .args(["-hls_segment_filename"])
                .arg(dir.path().join("%05d.ts"))
                .arg(dir.path().join("start.m3u8"))
                .status()?
                .success()
        );
        let (url, asked) = stream_from(dir.path().to_owned(), 40.5)?;
        let mut player = InWindowPlayer::new(NativeSurface::new())?;
        let settle = |player: &mut InWindowPlayer, at: u64| -> TestResult {
            let start = Instant::now();
            while !player.playback_ready() {
                assert!(start.elapsed().as_secs() < 20, "never reached {at} ms");
                assert!((at..at + 1000).contains(&player.telemetry().position_ms));
                run_for(player, Duration::from_millis(5))?;
            }
            let landed = player.telemetry().position_ms;
            assert!((at..at + 1000).contains(&landed), "{at} landed at {landed}");
            Ok(())
        };
        player.load(&url, MediaKind::Movie, 60_000)?;
        player.pause()?;
        player.seek_ms(40_500)?;
        settle(&mut player, 40_500)?;
        assert_eq!(player.telemetry().duration_ms, 60_000);
        let pieces: Vec<_> = asked.try_iter().collect();
        assert!(!pieces.is_empty());
        assert!(
            pieces.iter().all(|name| **name >= *"00020.ts"),
            "{pieces:?}"
        );
        player.seek_ms(1_000)?;
        settle(&mut player, 1_000)?;
        assert!(asked.try_iter().any(|name| name == "00000.ts"));
        Ok(())
    }

    /// GStreamer passes a piece that the server refuses off as the end of the stream.
    #[test]
    #[cfg(target_os = "linux")]
    fn a_stream_whose_pieces_are_refused_was_cut_short() -> TestResult {
        let dir = tempfile::tempdir()?;
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64:rate=24"])
                .args(["-c:v", "libx264", "-g", "24", "-sc_threshold", "0"])
                .args(["-t", "8", "-hls_time", "1", "-hls_playlist_type", "vod"])
                .args(["-hls_segment_filename"])
                .arg(dir.path().join("%05d.ts"))
                .arg(dir.path().join("start.m3u8"))
                .status()?
                .success()
        );
        side_by_side([usize::MAX, 4], |refused_from| {
            let outage = Arc::new(Outage::from(refused_from, 503));
            let (url, _asked) = stream_until(dir.path().to_owned(), 0.0, outage)?;
            let mut player = InWindowPlayer::new(NativeSurface::new())?;
            player.load(&url, MediaKind::Movie, 8_000)?;
            run_until(&mut player, |player| {
                player.telemetry().state == TransportState::Idle
            })?;
            let ended = player.telemetry();
            assert_eq!(ended.is_cut_short(), refused_from == 4, "{ended:?}");
            Ok(())
        })
    }

    /// Video that a server keeps as it is can only be cut at some pictures, yet the playlist says
    /// that every piece has ten seconds. The pictures here are the numbers of their own frames.
    #[test]
    #[cfg(target_os = "linux")]
    fn the_position_is_the_films_own_time_when_pieces_are_uneven() -> TestResult {
        const RATE: u64 = 24;
        let dir = tempfile::tempdir()?;
        let film = dir.path().join("film.mkv");
        let ffmpeg = |args: &[&str]| -> TestResult {
            let mut command = std::process::Command::new("ffmpeg");
            command.current_dir(dir.path()).args(["-loglevel", "error"]);
            assert!(command.args(args).status()?.success());
            Ok(())
        };
        let stripes =
            "format=yuv420p,geq=lum='if(mod(floor(N/pow(2,floor(X/16))),2),235,16)':cb=128:cr=128";
        #[rustfmt::skip]
        ffmpeg(&[
            "-f", "lavfi", "-i", "color=size=192x64:rate=24", "-f", "lavfi", "-i", "sine=sample_rate=48000",
            "-vf", stripes, "-c:v", "libx264", "-preset", "veryfast", "-g", "9999", "-sc_threshold", "0",
            "-force_key_frames", "0,7.5,13.25,21,28.75,34.375,47.5,52.25,63,66.5,74.25,83",
            "-c:a", "aac", "-t", "90", "film.mkv",
        ])?;
        // Plex's muxer starts its time stamps at 10 s and its clock at half of that.
        let cut = |first: &str, from: &str| {
            #[rustfmt::skip]
            let args = [
                "-y", "-ss", from, "-noaccurate_seek", "-i", "film.mkv", "-c", "copy", "-copyts",
                "-max_delay", "5000000", "-avoid_negative_ts", "disabled", "-f", "segment",
                "-segment_times", "10,20,30,40,50,60,70,80", "-segment_start_number", first,
                "-segment_format", "mpegts", "%05d.ts",
            ];
            ffmpeg(&args)
        };
        cut("0", "0")?;
        // Asked to begin at 40.5 s, it begins with the last such picture before that, at 34.375 s.
        cut("4", "40.5")?;
        std::fs::remove_file(film)?;
        let pieces: String = (0..9)
            .map(|i| format!("#EXTINF:10.000,\n{i:05}.ts\n"))
            .collect();
        std::fs::write(
            dir.path().join("start.m3u8"),
            format!("#EXTM3U\n#EXT-X-TARGETDURATION:10\n{pieces}#EXT-X-ENDLIST\n"),
        )?;
        let (url, _) = stream_from(dir.path().to_owned(), 40.5)?;
        let surface = NativeSurface::new();
        let mut player = InWindowPlayer::new(surface.clone())?;
        let sink = gst::ElementFactory::make("fakesink")
            .property("sync", true)
            .build()?;
        player.pipeline.set_property("audio-sink", &sink);
        // The time of the picture on screen.
        let shown = || -> std::result::Result<u64, &'static str> {
            let frame = surface.latest().ok_or("no picture")?;
            let bytes = frame.bytes().ok_or("no pixels")?;
            let row = bytes.planes[0]
                .as_chunks::<192>()
                .0
                .get(32)
                .ok_or("no row")?;
            let bit = |i: usize| u64::from(row[i * 16 + 8] > 126) << i;
            Ok((0..12).map(bit).sum::<u64>() * 1000 / RATE)
        };
        let settle = |player: &mut InWindowPlayer, at: u64| -> TestResult {
            let start = Instant::now();
            while !player.playback_ready() {
                assert!(start.elapsed().as_secs() < 20, "never reached {at} ms");
                assert_eq!(player.telemetry().position_ms, at);
                run_for(player, Duration::from_millis(5))?;
            }
            let (landed, picture) = (player.telemetry().position_ms, shown()?);
            assert!(
                landed.abs_diff(at) < 100 && picture.abs_diff(at) < 100,
                "{at} landed at {landed}, where the picture is of {picture}"
            );
            Ok(())
        };
        player.load(&url, MediaKind::Movie, 90_000)?;
        player.pause()?;
        player.seek_ms(40_500)?;
        settle(&mut player, 40_500)?;
        // 61 s lies before the piece that the playlist says it is in, and 50.5 s in the one after.
        for at in [52_000, 64_000, 61_000, 45_000, 50_500, 1_000] {
            player.seek_ms(at)?;
            settle(&mut player, at)?;
        }
        // From one piece into the next.
        player.seek_ms(46_500)?;
        settle(&mut player, 46_500)?;
        player.play()?;
        let start = Instant::now();
        while player.telemetry().position_ms < 48_500 {
            assert!(start.elapsed().as_secs() < 20, "it stands still");
            run_for(&mut player, Duration::from_millis(5))?;
        }
        let (at, picture) = (player.telemetry().position_ms, shown()?);
        assert!(at.abs_diff(picture) < 250, "{picture} shown at {at}");
        Ok(())
    }

    #[test]
    fn a_slow_seek_keeps_its_place_and_its_subtitle() -> TestResult {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("lines.mkv");
        let sub = dir.path().join("lines.srt");
        std::fs::write(
            &sub,
            "1\n00:00:01,000 --> 00:00:02,500\nFirst\n\n2\n00:00:03,000 --> 00:00:07,000\nSecond\n\n",
        )?;
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64"])
                .arg("-i")
                .arg(sub)
                .args(["-c:v", "libx264", "-c:s", "srt", "-t", "8"])
                .arg(&path)
                .status()?
                .success()
        );
        let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
        let mut player = InWindowPlayer::new(NativeSurface::new())?;
        let video = player
            .pipeline
            .property::<Option<gst::Element>>("video-sink")
            .and_then(|sink| sink.static_pad("sink"))
            .ok_or("video sink pad")?;
        player.load(url.as_str(), MediaKind::Movie, 8000)?;
        let start = Instant::now();
        while !player.playback_ready() {
            assert!(start.elapsed().as_secs() < 20, "preroll timed out");
            run_for(&mut player, Duration::from_millis(5))?;
        }
        player.subtitle(Some(0))?;
        run_for(&mut player, Duration::from_millis(200))?;
        player.hold(true)?;
        run_for(&mut player, Duration::from_millis(100))?;
        let still = player.sample()?;
        run_for(&mut player, Duration::from_millis(300))?;
        assert_eq!(player.sample()?, still);
        assert_eq!(player.telemetry().state, TransportState::Playing);
        player.hold(false)?;
        run_for(&mut player, Duration::from_millis(300))?;
        assert!(player.sample()? > still);
        // Subtitles arrive at once, the picture long after the second line would have started.
        video.add_probe(gst::PadProbeType::BUFFER, |_, _| {
            std::thread::sleep(Duration::from_millis(2300));
            gst::PadProbeReturn::Remove
        });
        player.seek_ms(1000)?;
        let start = Instant::now();
        while !player.playback_ready() {
            assert!(start.elapsed().as_secs() < 20, "the seek never landed");
            assert_eq!(player.telemetry().position_ms, 1000);
            assert_eq!(player.measured()?, None);
            assert_ne!(player.caption().as_deref(), Some("Second"));
            run_for(&mut player, Duration::from_millis(5))?;
        }
        let landed = player.telemetry().position_ms;
        assert!((1000..2000).contains(&landed), "landed at {landed} ms");
        assert_eq!(player.caption().as_deref(), Some("First"));
        Ok(())
    }

    /// Runs until the playhead reaches `until`, and lists each line shown with when it appeared.
    fn lines_until(
        player: &mut InWindowPlayer,
        until: u64,
    ) -> std::result::Result<Vec<(u64, String)>, Box<dyn std::error::Error>> {
        let start = Instant::now();
        let mut lines: Vec<(u64, String)> = Vec::new();
        while player.telemetry().position_ms < until {
            assert!(start.elapsed().as_secs() < 20, "never reached {until} ms");
            run_for(player, Duration::from_millis(5))?;
            if let Some(line) = player.caption()
                && lines.last().is_none_or(|(_, last)| *last != line)
            {
                lines.push((player.telemetry().position_ms, line));
            }
        }
        Ok(lines)
    }

    #[test]
    fn changing_subtitles_shows_only_the_chosen_track_and_at_once() -> TestResult {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("languages.mkv");
        for language in ["en", "fr"] {
            let lines = (0..9)
                .map(|i| format!("{i}\n00:00:0{i},000 --> 00:00:0{i},900\n{language}{i}\n\n"));
            std::fs::write(dir.path().join(language), lines.collect::<String>())?;
        }
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64"])
                .args(["-f", "srt", "-i"])
                .arg(dir.path().join("en"))
                .args(["-f", "srt", "-i"])
                .arg(dir.path().join("fr"))
                .args(["-map", "0", "-map", "1", "-map", "2"])
                .args([
                    "-c:v", "libx264", "-c:s:0", "srt", "-c:s:1", "ass", "-t", "10"
                ])
                .arg(&path)
                .status()?
                .success()
        );
        let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
        let mut player = InWindowPlayer::new(NativeSurface::new())?;
        let text = |lines: Vec<(u64, String)>| -> Vec<String> {
            lines.into_iter().map(|(_, line)| line).collect()
        };
        player.load(url.as_str(), MediaKind::Movie, 10_000)?;
        assert!(lines_until(&mut player, 1300)?.is_empty());
        // Turned on in the middle of a line.
        player.subtitle(Some(0))?;
        assert_eq!(player.caption().as_deref(), Some("en1"));
        let lines = lines_until(&mut player, 3300)?;
        assert!(
            lines[1..].iter().all(|(at, _)| at % 1000 < 500),
            "{lines:?}"
        );
        assert_eq!(text(lines), ["en1", "en2", "en3"]);
        player.subtitle(Some(1))?;
        assert_eq!(text(lines_until(&mut player, 4300)?), ["fr3", "fr4"]);
        player.pause()?;
        player.subtitle(Some(0))?;
        assert_eq!(player.caption().as_deref(), Some("en4"));
        player.play()?;
        assert_eq!(text(lines_until(&mut player, 5300)?), ["en4", "en5"]);
        player.subtitle(None)?;
        assert!(lines_until(&mut player, 7300)?.is_empty());
        player.subtitle(Some(1))?;
        player.seek_ms(2300)?;
        assert_eq!(player.caption().as_deref(), Some("fr2"));
        assert_eq!(text(lines_until(&mut player, 3300)?), ["fr2", "fr3"]);
        Ok(())
    }

    /// A held arrow key repeats about 30 times a second.
    #[test]
    fn many_quick_seeks_become_a_few_and_end_at_the_last() -> TestResult {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("long.mkv");
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64"])
                .args(["-c:v", "libx264", "-t", "60"])
                .arg(&path)
                .status()?
                .success()
        );
        let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
        let mut player = InWindowPlayer::new(NativeSurface::new())?;
        let video = player
            .pipeline
            .property::<Option<gst::Element>>("video-sink")
            .and_then(|sink| sink.static_pad("sink"))
            .ok_or("video sink pad")?;
        let settle = |player: &mut InWindowPlayer| -> TestResult {
            let start = Instant::now();
            while !player.playback_ready() {
                assert!(start.elapsed().as_secs() < 20, "never settled");
                run_for(player, Duration::from_millis(5))?;
            }
            Ok(())
        };
        player.load(url.as_str(), MediaKind::Movie, 60_000)?;
        settle(&mut player)?;
        // Every seek takes 200 ms to land, and flushes the pipeline once.
        let flushes = Arc::new(Mutex::new(0));
        let count = flushes.clone();
        let kinds = gst::PadProbeType::EVENT_FLUSH | gst::PadProbeType::BUFFER;
        let slow = Mutex::new(false);
        video.add_probe(kinds, move |_, info| {
            let lock = |e: std::sync::PoisonError<_>| e.into_inner();
            if info
                .event()
                .is_some_and(|e| e.type_() == gst::EventType::FlushStart)
            {
                *count.lock().unwrap_or_else(|e| e.into_inner()) += 1;
                *slow.lock().unwrap_or_else(lock) = true;
            } else if info.buffer().is_some()
                && std::mem::take(&mut *slow.lock().unwrap_or_else(lock))
            {
                std::thread::sleep(Duration::from_millis(200));
            }
            gst::PadProbeReturn::Ok
        });
        for step in 1..=40 {
            player.seek_ms(step * 1000)?;
            // The playhead follows every press, whatever has been sent.
            assert_eq!(player.telemetry().position_ms, step * 1000);
            run_for(&mut player, Duration::from_millis(15))?;
        }
        settle(&mut player)?;
        let landed = player.telemetry().position_ms;
        assert!((40_000..41_000).contains(&landed), "landed at {landed}");
        let sent = *flushes.lock().unwrap_or_else(|e| e.into_inner());
        assert!((2..=6).contains(&sent), "sent {sent} seeks");
        // The end still counts after a seek to it.
        player.seek_ms(59_500)?;
        let start = Instant::now();
        while player.telemetry().state != TransportState::Idle {
            assert!(start.elapsed().as_secs() < 20, "never ended");
            run_for(&mut player, Duration::from_millis(5))?;
        }
        Ok(())
    }

    /// `MPX_TEST_ROUNDS` repeats the test for longer than a normal run needs.
    fn rounds() -> std::result::Result<u32, std::num::ParseIntError> {
        std::env::var("MPX_TEST_ROUNDS").map_or(Ok(12), |rounds| rounds.parse())
    }

    #[test]
    fn a_pause_at_any_moment_can_be_resumed() -> TestResult {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("tracks.mkv");
        let sub = dir.path().join("cues.srt");
        std::fs::write(&sub, "1\n00:00:00,000 --> 00:00:19,000\nCue\n\n")?;
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64"])
                .args(["-f", "lavfi", "-i", "sine=frequency=440"])
                .args(["-f", "lavfi", "-i", "sine=frequency=880"])
                .arg("-i")
                .arg(sub)
                .args(["-map", "0:v", "-map", "1:a", "-map", "2:a", "-map", "3:s"])
                .args(["-c:v", "libx264", "-c:a", "aac", "-c:s", "srt", "-t", "20"])
                .arg(&path)
                .status()?
                .success()
        );
        let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
        pause_and_resume_at_random(url.as_str(), rounds()?)
    }

    #[test]
    #[ignore = "requires a running @multiplex/emulate specified by MPX_TEST_EMULATOR"]
    fn a_pause_at_any_moment_of_an_hls_stream_can_be_resumed() -> TestResult {
        let origin = std::env::var("MPX_TEST_EMULATOR")?;
        let url = format!("{origin}/video/:/transcode/universal/start.m3u8");
        pause_and_resume_at_random(&url, rounds()?)
    }
}
