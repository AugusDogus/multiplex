//! Timed text shared by the playbin text sink and Plex SRT/WebVTT sidecars.
use gstreamer as gst;
use gstreamer_app::{AppSink, AppSinkCallbacks};
use std::sync::{Arc, Mutex};

#[derive(Default, Clone)]
pub(crate) struct Captions(Arc<Mutex<Vec<Cue>>>);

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

impl Captions {
    pub fn clear(&self) {
        self.0.lock().unwrap_or_else(|e| e.into_inner()).clear();
    }
    pub fn at(&self, ms: u64) -> Option<String> {
        let cues = self.0.lock().unwrap_or_else(|e| e.into_inner());
        let end = cues.partition_point(|cue| cue.start <= ms);
        cues.get(end.checked_sub(1)?)
            .filter(|cue| ms < cue.end)
            .map(|cue| cue.text.clone())
    }
    pub fn sidecar(&self, data: &str) -> bool {
        let mut cues: Vec<_> = data
            .trim_start_matches('\u{feff}')
            .replace("\r\n", "\n")
            .split("\n\n")
            .filter_map(|block| {
                let mut lines = block.lines();
                let (start, end) = lines.find_map(|line| line.split_once("-->"))?;
                let (start, end) = (time(start)?, time(end)?);
                let text = plain(&lines.collect::<Vec<_>>().join("\n"));
                (end > start && !text.is_empty()).then_some(Cue { start, end, text })
            })
            .collect();
        if cues.is_empty() {
            return false;
        }
        cues.sort_by_key(|cue| cue.start);
        *self.0.lock().unwrap_or_else(|e| e.into_inner()) = cues;
        true
    }
    fn receive(&self, sample: gst::Sample) -> Result<gst::FlowSuccess, gst::FlowError> {
        let buffer = sample.buffer().ok_or(gst::FlowError::Error)?;
        if let Some(pts) = buffer.pts() {
            let start = pts.mseconds();
            let end = start.saturating_add(buffer.duration().map_or(4000, |d| d.mseconds()));
            let map = buffer.map_readable().map_err(|_| gst::FlowError::Error)?;
            let text = plain(&String::from_utf8_lossy(&map));
            let mut cues = self.0.lock().unwrap_or_else(|e| e.into_inner());
            cues.clear();
            cues.push(Cue { start, end, text });
        }
        Ok(gst::FlowSuccess::Ok)
    }
    pub fn sink(&self) -> AppSink {
        let first = self.clone();
        let next = self.clone();
        AppSink::builder()
            .sync(true)
            .async_(false)
            .wait_on_eos(false)
            .caps(&gst::Caps::builder("text/x-raw").build())
            .callbacks(
                AppSinkCallbacks::builder()
                    .new_preroll(move |s| {
                        first.receive(s.pull_preroll().map_err(|_| gst::FlowError::Eos)?)
                    })
                    .new_sample(move |s| {
                        next.receive(s.pull_sample().map_err(|_| gst::FlowError::Eos)?)
                    })
                    .build(),
            )
            .build()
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
}
