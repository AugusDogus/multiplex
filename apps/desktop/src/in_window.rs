//! The GStreamer sink releases frames on the audio clock. Rune's one-frame mailbox
//! wakes the compositor directly, independent of the lower-frequency Plex worker.
use crate::playback::{
    PlaybackBackend, PlaybackError, PlaybackTelemetry, TransportState, ZeroCopyInteropHandle,
};
use gstreamer::{self as gst, ClockTime, prelude::*};
use gstreamer_app::{AppSink, AppSinkCallbacks};
use gstreamer_video::{VideoFrameRef, VideoInfo, prelude::*};
use mpx_protocol::MediaKind;
use rune::{
    NativeSurface,
    native_surface::{ByteFrame, ColorInfo, Format},
};

type Result<T> = std::result::Result<T, PlaybackError>;

fn caps(height: i32) -> gst::Caps {
    gst::Caps::builder("video/x-raw")
        .field("format", "BGRA")
        .field("width", gst::IntRange::new(1, height * 16 / 9))
        .field("height", gst::IntRange::new(1, height))
        .field("pixel-aspect-ratio", gst::Fraction::new(1, 1))
        .build()
}

fn present(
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
    let mut bytes = Vec::with_capacity(row * height as usize);
    for pixels in frame
        .plane_data(0)
        .map_err(|_| err)?
        .chunks_exact(stride)
        .take(height as usize)
    {
        bytes.extend_from_slice(pixels.get(..row).ok_or(err)?);
    }
    let id = surface.latest().map_or(1, |f| f.id + 1);
    surface
        .push_bytes(
            ByteFrame {
                width,
                height,
                format: Format::Bgra,
                color: ColorInfo::default(),
                planes: [bytes, Vec::new()],
            },
            id,
        )
        .map_err(|_| err)?;
    Ok(gst::FlowSuccess::Ok)
}

pub struct InWindowPlayer {
    pipeline: gst::Element,
    sink: AppSink,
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
        let first = surface.clone();
        let next = surface.clone();
        let sink = AppSink::builder()
            .caps(&caps(720))
            .sync(true)
            .max_buffers(2)
            .callbacks(
                AppSinkCallbacks::builder()
                    .new_preroll(move |sink| {
                        present(
                            &first,
                            sink.pull_preroll().map_err(|_| gst::FlowError::Eos)?,
                        )
                    })
                    .new_sample(move |sink| {
                        present(&next, sink.pull_sample().map_err(|_| gst::FlowError::Eos)?)
                    })
                    .build(),
            )
            .build();
        let pipeline = gst::ElementFactory::make("playbin")
            .property("video-sink", &sink)
            .build()
            .map_err(|_| PlaybackError::Pipeline("create playbin"))?;
        let mut player = Self {
            pipeline,
            sink,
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
            return Err(PlaybackError::Pipeline("find that embedded track"));
        }
        self.pipeline
            .set_property(&format!("current-{name}"), index);
        Ok(())
    }
    pub(crate) fn subtitle(&mut self, index: Option<i32>) -> Result<()> {
        if let Some(i) = index {
            self.track(false, i)?;
        }
        self.pipeline.set_property_from_str(
            "flags",
            if index.is_some() {
                "video+audio+text+soft-volume+deinterlace+soft-colorbalance"
            } else {
                "video+audio+soft-volume+deinterlace+soft-colorbalance"
            },
        );
        Ok(())
    }
    pub(crate) fn quality(&self, height: i32) {
        self.sink.set_caps(Some(&caps(height)));
        self.sink.send_event(gst::event::Reconfigure::new());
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
        self.pipeline.set_property("uri", key);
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
                rate.clamp(0.97, 1.03),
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
    Quality(i32),
}

pub(crate) trait LivePlayer: PlaybackBackend {
    fn sample(&mut self) -> Result<Option<u64>>;
    fn volume(&mut self, volume: u8, muted: bool) -> Result<()>;
    fn configure(&mut self, setting: Setting) -> Result<()>;
}
impl LivePlayer for InWindowPlayer {
    fn sample(&mut self) -> Result<Option<u64>> {
        Ok(self.position())
    }
    fn volume(&mut self, volume: u8, muted: bool) -> Result<()> {
        self.audio(volume, muted);
        Ok(())
    }
    fn configure(&mut self, setting: Setting) -> Result<()> {
        match setting {
            Setting::Audio(i) => self.track(true, i),
            Setting::Subtitle(i) => self.subtitle(i),
            Setting::Quality(h) => {
                self.quality(h);
                Ok(())
            }
        }
    }
}
impl LivePlayer for crate::playback::MpvIpcBackend {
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
            Setting::Quality(_) => Err(PlaybackError::Rejected("in-window resolution")),
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn ffmpeg_clip_reaches_rune_and_obeys_transport()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let dir = tempfile::tempdir()?;
        let path = dir.path().join("clip.mp4");
        assert!(
            std::process::Command::new("ffmpeg")
                .args([
                    "-loglevel",
                    "error",
                    "-f",
                    "lavfi",
                    "-i",
                    "testsrc2=size=320x180:rate=24",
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
        player.pause()?;
        let frame = surface.latest().ok_or("no Rune frame")?;
        let bytes = frame.bytes().ok_or("missing pixel planes")?;
        let mut rgba = bytes.planes[0].clone();
        for px in rgba.as_chunks_mut::<4>().0 {
            px.swap(0, 2);
        }
        let pixels = rune::Pixels::from_rgba(bytes.width, bytes.height, rgba);
        assert_eq!(pixels.size(), (320, 180));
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
        player.configure(Setting::Quality(144))?;
        player.seek_ms(1500)?;
        player.set_rate(1.015)?;
        player.play()?;
        std::thread::sleep(std::time::Duration::from_millis(180));
        player.tick(0)?;
        assert!((1500..2500).contains(&player.telemetry().position_ms));
        assert!(surface.latest().is_some_and(|f| f.size[1] <= 144));
        Ok(())
    }
}
