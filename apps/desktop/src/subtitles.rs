//! Timed text shared by the playbin text sink and Plex SRT, WebVTT, ASS and SSA sidecars.
use gstreamer::{self as gst, ClockTime, prelude::*};
use gstreamer_app::AppSink;
use std::sync::{Arc, Mutex, MutexGuard};

#[derive(Default, Clone)]
pub(crate) struct Captions(Arc<Mutex<Timeline>>);

#[derive(Default)]
struct Timeline {
    cues: Vec<Cue>,
    longest_ms: u64,
}

struct Cue {
    start: u64,
    end: u64,
    text: String,
}

fn time(value: &str) -> Option<u64> {
    let (clock, frac) = value.split_whitespace().next()?.split_once([',', '.'])?;
    let mut parts = clock.rsplit(':');
    let seconds = parts.next()?.parse::<u64>().ok()?;
    let minutes = parts.next()?.parse::<u64>().ok()?;
    let hours = parts.next().unwrap_or("0").parse::<u32>().ok()?;
    if parts.next().is_some() || seconds >= 60 || minutes >= 60 || !(1..=3).contains(&frac.len()) {
        return None;
    }
    let ms = frac.parse::<u64>().ok()? * 10_u64.pow(3 - frac.len() as u32);
    Some(((u64::from(hours) * 60 + minutes) * 60 + seconds) * 1000 + ms)
}

fn plain(input: &str) -> String {
    let mut tag = false;
    input
        .trim_matches(char::from(0))
        .chars()
        .filter(|&c| match c {
            '<' => {
                tag = true;
                false
            }
            '>' if tag => {
                tag = false;
                false
            }
            _ => !tag,
        })
        .collect::<String>()
        .replace("&lt;", "<")
        .replace("&gt;", ">")
        .replace("&amp;", "&")
        .trim()
        .to_owned()
}

fn ass_cues(data: &str) -> Vec<Cue> {
    let mut events = false;
    let mut columns = Vec::new();
    let mut cues = Vec::new();
    for line in data.lines().map(str::trim) {
        if line.starts_with('[') {
            events = line.eq_ignore_ascii_case("[Events]");
            columns.clear();
            continue;
        }
        let Some((kind, fields)) = line.split_once(':').filter(|_| events) else {
            continue;
        };
        if kind.eq_ignore_ascii_case("Format") {
            columns = fields.split(',').map(str::trim).collect();
        } else if kind.eq_ignore_ascii_case("Dialogue") {
            // Text is the final ASS/SSA field and may contain unescaped commas.
            let mut start = None;
            let mut end = None;
            let mut text = None;
            for (name, value) in columns.iter().zip(fields.splitn(columns.len(), ',')) {
                if name.eq_ignore_ascii_case("Start") {
                    start = time(value);
                } else if name.eq_ignore_ascii_case("End") {
                    end = time(value);
                } else if name.eq_ignore_ascii_case("Text") {
                    text = Some(value);
                }
            }
            if let (Some(start), Some(end), Some(text)) = (start, end, text) {
                let mut line = String::new();
                let mut rest = text;
                while let Some((before, tag)) = rest.split_once('{')
                    && let Some((_, after)) = tag.split_once('}')
                {
                    line.push_str(before);
                    rest = after;
                }
                line.push_str(rest);
                let text = line.trim().replace(r"\N", "\n").replace(r"\n", "\n");
                if end > start && !text.trim().is_empty() {
                    cues.push(Cue { start, end, text });
                }
            }
        }
    }
    cues
}

fn timed_blocks(data: &str) -> Vec<Cue> {
    data.replace("\r\n", "\n")
        .split("\n\n")
        .filter_map(|block| {
            let mut lines = block.lines();
            let (start, end) = lines.find_map(|line| line.split_once("-->"))?;
            let (start, end) = (time(start)?, time(end)?);
            let text = plain(&lines.collect::<Vec<_>>().join("\n"));
            (end > start && !text.is_empty()).then_some(Cue { start, end, text })
        })
        .collect()
}

impl Captions {
    pub fn at(&self, ms: u64) -> Option<String> {
        let timeline = self.0.lock().unwrap_or_else(|e| e.into_inner());
        let cues = &timeline.cues;
        let first = cues.partition_point(|cue| cue.start.saturating_add(timeline.longest_ms) <= ms);
        let mut lines = Vec::new();
        for cue in cues[first..].iter().take_while(|cue| cue.start <= ms) {
            if ms < cue.end && !lines.contains(&cue.text.as_str()) {
                lines.push(cue.text.as_str());
            }
        }
        (!lines.is_empty()).then(|| lines.join("\n"))
    }
    pub fn sidecar(&self, data: &str) -> bool {
        let data = data.trim_start_matches('\u{feff}');
        let mut cues = if data
            .lines()
            .any(|line| line.trim().eq_ignore_ascii_case("[Events]"))
        {
            ass_cues(data)
        } else {
            timed_blocks(data)
        };
        let Some(longest_ms) = cues.iter().map(|c| c.end - c.start).max() else {
            return false;
        };
        cues.sort_by_key(|cue| cue.start);
        *self.0.lock().unwrap_or_else(|e| e.into_inner()) = Timeline { cues, longest_ms };
        true
    }
    fn receive(&self, buffer: &gst::BufferRef, segment: &gst::FormattedSegment<ClockTime>) {
        let Some(start) = segment.to_stream_time(buffer.pts()) else {
            return;
        };
        let Ok(map) = buffer.map_readable() else {
            return;
        };
        let start = start.mseconds();
        let end = start.saturating_add(buffer.duration().map_or(4000, |d| d.mseconds()));
        let text = plain(&String::from_utf8_lossy(&map));
        let mut timeline = self.0.lock().unwrap_or_else(|e| e.into_inner());
        // A seek reads lines again.
        let known = |cue: &Cue| (cue.start, cue.end, &cue.text) == (start, end, &text);
        if !text.is_empty() && end > start && !timeline.cues.iter().any(known) {
            timeline.longest_ms = timeline.longest_ms.max(end - start);
            let index = timeline.cues.partition_point(|cue| cue.start <= start);
            timeline.cues.insert(index, Cue { start, end, text });
        }
    }
}

/// The lines of every text track in the stream, kept as playbin reads them, which is before
/// their time comes. Turning a track on or off only changes which lines are shown.
///
/// Showing them through playbin's text sink instead loses the lines it has already read when a
/// track is turned on, and still delivers the old track's lines after a change.
#[derive(Default, Clone)]
pub(crate) struct Embedded(Arc<Mutex<Vec<(gst::Pad, Captions)>>>);

impl Embedded {
    /// Never linked. Its caps make playbin decode text tracks to plain text.
    pub fn sink() -> AppSink {
        AppSink::builder()
            .caps(&gst::Caps::builder("text/x-raw").build())
            .build()
    }
    pub fn clear(&self) {
        self.tracks().clear();
    }
    pub fn at(&self, track: i32, ms: u64) -> Option<String> {
        let tracks = self.tracks();
        let (_, captions) = tracks.get(usize::try_from(track).ok()?)?;
        captions.at(ms)
    }
    fn tracks(&self) -> MutexGuard<'_, Vec<(gst::Pad, Captions)>> {
        self.0.lock().unwrap_or_else(|e| e.into_inner())
    }
    fn listen(pad: gst::Pad) -> (gst::Pad, Captions) {
        let captions = Captions::default();
        let lines = captions.clone();
        pad.add_probe(gst::PadProbeType::BUFFER, move |pad, info| {
            let segment = pad.sticky_event::<gst::event::Segment>(0);
            if let (Some(buffer), Some(segment)) = (info.buffer(), segment)
                && let Some(segment) = segment.segment().downcast_ref::<ClockTime>()
            {
                lines.receive(buffer, segment);
            }
            gst::PadProbeReturn::Ok
        });
        (pad, captions)
    }
    pub fn collect(&self, playbin: &gst::Element) {
        let embedded = self.clone();
        // Sent while playbin holds back the new tracks, so no line is missed.
        playbin.connect("text-changed", false, move |values| {
            let playbin = values.first()?.get::<gst::Element>().ok()?;
            let pads = (0..playbin.property::<i32>("n-text")).filter_map(|index| {
                playbin.emit_by_name::<Option<gst::Pad>>("get-text-pad", &[&index])
            });
            let pads: Vec<_> = pads.collect();
            let mut tracks = embedded.tracks();
            let mut known = std::mem::take(&mut *tracks);
            tracks.extend(pads.into_iter().map(|pad| {
                let at = known.iter().position(|(other, _)| *other == pad);
                at.map_or_else(|| Self::listen(pad), |at| known.swap_remove(at))
            }));
            None
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn srt_and_vtt_follow_seeks_and_end_exclusively() {
        let cues = Captions::default();
        assert!(cues.sidecar("WEBVTT\r\n\r\n00:03.5 --> 00:04.000 align:start\r\nLater\r\n\r\n1\r\n00:00:01,000 --> 00:00:02,000\r\n<i>First</i>\r\nline"));
        assert_eq!(cues.at(3500).as_deref(), Some("Later"));
        assert_eq!(cues.at(1000).as_deref(), Some("First\nline"));
        assert!(cues.at(2000).is_none());
    }

    #[test]
    fn ass_and_ssa_respect_event_columns_and_stack_speakers() {
        let cues = Captions::default();
        for first in ["Layer", "Marked"] {
            let data = format!(
                r"[Script Info]
Title: Example
[Events]
Format: {first}, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
Dialogue: 0,1:02:04.50,1:02:05.00,Default,,0,0,0,,Second\nline
Dialogue: 0,1:02:03.01,1:02:06.00,Default,,0,0,0,,{{\i1}}Hello, you{{\i0}}\Nthere
Dialogue: 0,1:02:04.50,1:02:05.00,Default,,0,0,0,,Second\nline
Dialogue: 0,1:02:04.50,1:02:05.00,Default,,0,0,0,,Third
[Fonts]
Dialogue: 0,1:02:04.50,1:02:05.00,Default,,0,0,0,,Ignored"
            );
            assert!(cues.sidecar(&data));
            assert_eq!(
                cues.at(3_724_500).as_deref(),
                Some("Hello, you\nthere\nSecond\nline\nThird")
            );
            assert_eq!(cues.at(3_725_000).as_deref(), Some("Hello, you\nthere"));
            assert!(cues.at(3_723_009).is_none());
        }
    }

    #[test]
    fn decoded_samples_keep_overlapping_speakers() -> Result<(), Box<dyn std::error::Error>> {
        gst::init()?;
        let cues = Captions::default();
        for (start, end, line) in [(100, 500, "A"), (200, 300, "B"), (200, 300, "B")] {
            let mut buffer = gst::Buffer::from_slice(line);
            let b = buffer.get_mut().ok_or("shared test buffer")?;
            b.set_pts(gst::ClockTime::from_mseconds(start));
            b.set_duration(gst::ClockTime::from_mseconds(end - start));
            cues.receive(&buffer, &gst::FormattedSegment::new());
        }
        assert_eq!(cues.at(200).as_deref(), Some("A\nB"));
        assert_eq!(cues.at(300).as_deref(), Some("A"));
        Ok(())
    }
}
