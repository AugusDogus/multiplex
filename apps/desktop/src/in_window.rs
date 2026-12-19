//! The GStreamer sink releases frames on the audio clock. Rune's one-frame mailbox
//! wakes the compositor directly, independent of the lower-frequency Plex worker.
use crate::playback::{
    PlaybackBackend, PlaybackError, PlaybackTelemetry, TransportState, ZeroCopyInteropHandle,
};
use crate::subtitles::Captions;
use gstreamer::{self as gst, ClockTime, prelude::*};
use gstreamer_app::{AppSink, AppSinkCallbacks};
use gstreamer_video::{VideoFrameRef, VideoInfo, prelude::*};
use mpx_protocol::MediaKind;
use rune::{
    NativeSurface,
    native_surface::{ByteFrame, ColorInfo, Format, PlaneRecycler},
};
use std::sync::{Arc, Mutex};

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
    gst::Caps::builder("video/x-raw")
        .field("format", "BGRA")
        .field("pixel-aspect-ratio", gst::Fraction::new(1, 1))
        .build()
}

// Rune holds each plane until the last renderer reference drops. Keep three
// reusable slots and drop a late frame rather than grow the queue under load.
struct FramePool(Mutex<Vec<Vec<u8>>>);
impl Default for FramePool {
    fn default() -> Self {
        Self(Mutex::new(vec![Vec::new(); 3]))
    }
}
impl PlaneRecycler for FramePool {
    fn recycle(&self, [bytes, _]: [Vec<u8>; 2]) {
        self.0.lock().unwrap_or_else(|e| e.into_inner()).push(bytes);
    }
}
impl FramePool {
    fn take(&self, size: usize) -> Option<Vec<u8>> {
        let mut bytes = self.0.lock().unwrap_or_else(|e| e.into_inner()).pop()?;
        bytes.resize(size, 0);
        Some(bytes)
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
    let stride = usize::try_from(frame.plane_stride()[0]).map_err(|_| err)?;
    let row = width as usize * 4;
    let size = row * height as usize;
    let data = frame.plane_data(0).map_err(|_| err)?;
    if stride < row || data.len() < stride * height as usize {
        return Err(err);
    }
    let Some(mut bytes) = pool.take(size) else {
        return Ok(gst::FlowSuccess::Ok);
    };
    if stride == row {
        bytes.copy_from_slice(&data[..size]);
    } else {
        for (dest, pixels) in bytes.chunks_exact_mut(row).zip(data.chunks_exact(stride)) {
            dest.copy_from_slice(&pixels[..row]);
        }
    }
    let id = surface.latest().map_or(1, |f| f.id + 1);
    surface
        .push_bytes_with_recycler(
            ByteFrame {
                width,
                height,
                format: Format::Bgra,
                color: color_info(info.colorimetry()),
                planes: [bytes, Vec::new()],
            },
            id,
            pool.clone(),
        )
        .map_err(|_| err)?;
    Ok(gst::FlowSuccess::Ok)
}

pub struct InWindowPlayer {
    pipeline: gst::Element,
    captions: Captions,
    external: Option<Captions>,
    surface: NativeSurface,
    info: PlaybackTelemetry,
    pending_seek: Option<u64>,
    preroll: bool,
}

impl InWindowPlayer {
    pub fn new(surface: NativeSurface) -> Result<Self> {
        gst::init().map_err(|_| PlaybackError::Pipeline("initialize"))?;
        // Diagnostic strings from network elements may contain signed PMS URLs.
        gst::log::set_active(false);
        prefer_hardware();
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
        let captions = Captions::default();
        let pipeline = gst::ElementFactory::make("playbin")
            .property("video-sink", &sink)
            .property("text-sink", captions.sink())
            .build()
            .map_err(|_| PlaybackError::Pipeline("create playbin"))?;
        let mut player = Self {
            pipeline,
            captions,
            external: None,
            surface,
            pending_seek: None,
            preroll: false,
            info: PlaybackTelemetry {
                backend_name: "GStreamer",
                state: TransportState::Idle,
                media_key: String::new(),
                media_kind: MediaKind::Movie,
                position_ms: 0,
                duration_ms: 0,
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
        };
        player.subtitle(None)?;
        Ok(player)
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
    pub(crate) fn track(&self, audio: bool, index: i32) -> Result<()> {
        let name = if audio { "audio" } else { "text" };
        if !(0..self.pipeline.property::<i32>(&format!("n-{name}"))).contains(&index) {
            return Err(PlaybackError::MissingTrack);
        }
        self.pipeline
            .set_property(&format!("current-{name}"), index);
        Ok(())
    }
    pub(crate) fn subtitle(&mut self, index: Option<i32>) -> Result<()> {
        if let Some(i) = index {
            self.track(false, i)?;
        }
        self.external = None;
        self.captions.clear();
        self.text_enabled(index.is_some());
        Ok(())
    }
    fn text_enabled(&self, enabled: bool) {
        self.pipeline.set_property_from_str(
            "flags",
            if enabled {
                "video+audio+text+soft-volume+deinterlace+soft-colorbalance"
            } else {
                "video+audio+soft-volume+deinterlace+soft-colorbalance"
            },
        );
    }
    fn position(&self) -> Option<u64> {
        self.pending_seek.or_else(|| {
            self.pipeline
                .query_position::<ClockTime>()
                .map(|t| t.mseconds())
        })
    }
    fn seek(&mut self, ms: u64, rate: f64) -> Result<()> {
        if ms > ClockTime::MAX.mseconds() {
            return Err(PlaybackError::Pipeline("seek beyond the clock range"));
        }
        if self.preroll {
            self.pending_seek = Some(ms);
        } else {
            self.pipeline
                .seek(
                    rate,
                    gst::SeekFlags::FLUSH | gst::SeekFlags::ACCURATE,
                    gst::SeekType::Set,
                    ClockTime::from_mseconds(ms),
                    gst::SeekType::None,
                    ClockTime::NONE,
                )
                .map_err(|_| PlaybackError::Pipeline("seek"))?;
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
        self.surface.clear();
        self.info.media_kind = kind;
        self.info.duration_ms = duration_ms;
        self.info.position_ms = 0;
        self.info.playback_rate = 1.;
        self.preroll = true;
        self.pending_seek = None;
        self.info.presented_frames = 0;
        self.pipeline.set_property("uri", key);
        self.captions.clear();
        self.play()
    }
    fn play(&mut self) -> Result<()> {
        self.state(gst::State::Playing)?;
        self.info.state = TransportState::Playing;
        Ok(())
    }
    fn pause(&mut self) -> Result<()> {
        self.state(gst::State::Paused)?;
        self.info.state = TransportState::Paused;
        Ok(())
    }
    fn seek_ms(&mut self, ms: u64) -> Result<()> {
        self.seek(ms, self.info.playback_rate)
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
    fn tick(&mut self, _: u64) -> Result<()> {
        let bus = self
            .pipeline
            .bus()
            .ok_or(PlaybackError::Pipeline("read playback events"))?;
        while let Some(message) = bus.pop() {
            match message.view() {
                gst::MessageView::Error(_) => {
                    return Err(PlaybackError::Pipeline("decode this item"));
                }
                gst::MessageView::Eos(_) if self.info.media_kind != MediaKind::Photo => {
                    self.info.state = TransportState::Idle
                }
                gst::MessageView::AsyncDone(_) if self.preroll => {
                    self.preroll = false;
                    if matches!(self.info.media_kind, MediaKind::Movie | MediaKind::Tv)
                        && self.pipeline.property::<i32>("n-video") == 0
                    {
                        return Err(PlaybackError::Pipeline("decode the video track"));
                    }
                    if let Some(pos) = self.pending_seek.take() {
                        self.seek_ms(pos)?;
                    }
                }
                _ => {}
            }
        }
        if let Some(pos) = self.position() {
            self.info.position_ms = pos;
        }
        if let Some(duration) = self.pipeline.query_duration::<ClockTime>() {
            self.info.duration_ms = duration.mseconds();
        }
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
        Ok(())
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
    fn sample(&mut self) -> Result<Option<u64>>;
    fn volume(&mut self, volume: u8, muted: bool) -> Result<()>;
    fn configure(&mut self, setting: Setting) -> Result<()>;
    fn external(&mut self, session: &crate::net::Session, key: &str) -> crate::net::Result<()>;
    fn caption(&self) -> Option<String> {
        None
    }
    fn ready(&self) -> bool {
        true
    }
}
impl LivePlayer for InWindowPlayer {
    fn sample(&mut self) -> Result<Option<u64>> {
        Ok(self.position())
    }
    fn volume(&mut self, volume: u8, muted: bool) -> Result<()> {
        self.audio(volume, muted);
        Ok(())
    }
    fn ready(&self) -> bool {
        !self.preroll
    }
    fn caption(&self) -> Option<String> {
        self.external
            .as_ref()
            .unwrap_or(&self.captions)
            .at(self.info.position_ms)
    }
    fn external(&mut self, session: &crate::net::Session, key: &str) -> crate::net::Result<()> {
        let captions = Captions::default();
        if !captions.sidecar(&session.subtitle_text(key)?) {
            return Err(PlaybackError::Pipeline("read the subtitle file").into());
        }
        self.subtitle(None)?;
        self.external = Some(captions);
        Ok(())
    }
    fn configure(&mut self, setting: Setting) -> Result<()> {
        match setting {
            Setting::Audio(i) => self.track(true, i),
            Setting::Subtitle(i) => self.subtitle(i),
            Setting::Speed(speed) => self.set_rate(speed.rate()),
            _ => Err(PlaybackError::Pipeline("apply that setting")),
        }
    }
}
impl LivePlayer for crate::playback::MpvIpcBackend {
    fn external(&mut self, session: &crate::net::Session, key: &str) -> crate::net::Result<()> {
        Ok(self.add_subtitle(session.stream(key)?.as_str())?)
    }
    fn sample(&mut self) -> Result<Option<u64>> {
        self.sample_position()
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
    fn pool_reuses_planes_only_after_release() -> std::result::Result<(), &'static str> {
        let pool = FramePool::default();
        let first = pool.take(4096).ok_or("missing frame buffer")?;
        let ptr = first.as_ptr();
        let _second = pool.take(4096).ok_or("missing frame buffer")?;
        let _third = pool.take(4096).ok_or("missing frame buffer")?;
        assert!(pool.take(4096).is_none());
        pool.recycle([first, vec![]]);
        let recycled = pool.take(4096).ok_or("missing frame buffer")?;
        assert_eq!(recycled.as_ptr(), ptr);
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
            "1\n00:00:00,200 --> 00:00:02,900\nEmbedded subtitle\n\n",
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
        player.load(
            url::Url::from_file_path(path)
                .map_err(|_| "clip path")?
                .as_str(),
            MediaKind::Movie,
            3000,
        )?;
        let start = std::time::Instant::now();
        while player.telemetry().presented_frames < 4 {
            assert!(start.elapsed().as_secs() < 6);
            std::thread::sleep(std::time::Duration::from_millis(15));
            player.tick(0)?;
        }
        player.subtitle(Some(0))?;
        player.seek_ms(250)?;
        while player.caption().is_none() {
            assert!(start.elapsed().as_secs() < 4, "no embedded cue");
            std::thread::sleep(std::time::Duration::from_millis(15));
            player.tick(0)?;
        }
        assert_eq!(player.caption().as_deref(), Some("Embedded subtitle"));
        player.pause()?;
        let frame = surface.latest().ok_or("no Rune frame")?;
        let bytes = frame.bytes().ok_or("missing pixel planes")?;
        let mut rgba = bytes.planes[0].clone();
        for px in rgba.as_chunks_mut::<4>().0 {
            px.swap(0, 2);
        }
        let pixels = rune::Pixels::from_rgba(bytes.width, bytes.height, rgba);
        assert_eq!(pixels.size(), (1344, 756));
        let data = pixels.rgba();
        assert!(
            data.as_chunks::<4>()
                .0
                .iter()
                .any(|p| p[0] > 180 && p[1] < 80)
        );
        assert!(
            data.as_chunks::<4>()
                .0
                .iter()
                .any(|p| p[1] > 180 && p[0] < 80)
        );
        let sub = dir.path().join("external.srt");
        std::fs::write(
            &sub,
            "1\n00:00:00,000 --> 00:00:02,900\nExternal subtitle\n\n",
        )?;
        let captions = Captions::default();
        assert!(captions.sidecar(&std::fs::read_to_string(sub)?));
        player.subtitle(None)?;
        player.external = Some(captions);
        assert_eq!(player.caption().as_deref(), Some("External subtitle"));
        player.subtitle(None)?;
        player.set_rate(1.5)?;
        assert_eq!(player.telemetry().playback_rate, 1.5);
        player.seek_ms(1500)?;
        player.set_rate(1.015)?;
        player.play()?;
        std::thread::sleep(std::time::Duration::from_millis(180));
        player.tick(0)?;
        assert!((1500..2500).contains(&player.telemetry().position_ms));
        assert!(surface.latest().is_some_and(|f| f.size == [1344, 756]));
        Ok(())
    }
}
