use crate::{
    catalog::metadata_path,
    net::{Result, Session},
};
use serde::{Deserialize, Serialize};
use url::Url;

#[derive(Clone, Copy, Default, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub enum Quality {
    #[default]
    #[serde(rename = "original")]
    Original,
    #[serde(rename = "1080p")]
    P1080,
    #[serde(rename = "720p")]
    P720,
    #[serde(rename = "480p")]
    P480,
}

impl Quality {
    pub const ALL: [Self; 4] = [Self::Original, Self::P1080, Self::P720, Self::P480];

    pub fn id(self) -> &'static str {
        match self {
            Self::Original => "original",
            Self::P1080 => "1080",
            Self::P720 => "720",
            Self::P480 => "480",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Original => "Original",
            Self::P1080 => "1080p · 12 Mbps",
            Self::P720 => "720p · 4 Mbps",
            Self::P480 => "480p · 1.5 Mbps",
        }
    }

    fn cap(self) -> Option<(&'static str, &'static str)> {
        match self {
            Self::Original => None,
            Self::P1080 => Some(("12000", "1920x1080")),
            Self::P720 => Some(("4000", "1280x720")),
            Self::P480 => Some(("1500", "720x480")),
        }
    }
}

#[derive(Clone, Copy, PartialEq)]
pub(crate) enum Subtitles {
    Off,
    Burn,
}
impl Subtitles {
    pub fn for_details(details: &crate::catalog::PlaybackDetails) -> Self {
        match details.selected(3) {
            // PMS serves embedded text outside the HLS manifest. Burn it into the video.
            Some(stream) if stream.key.is_none() || stream.bitmap() => Self::Burn,
            _ => Self::Off,
        }
    }
}
/// The transcode session `url` opens, if it asks for one.
pub(crate) fn transcode_session(url: &Url) -> Option<uuid::Uuid> {
    let (_, id) = url.query_pairs().find(|(name, _)| name == "session")?;
    uuid::Uuid::parse_str(&id).ok()
}
/// Where the server was told to begin preparing the stream at `address`.
#[cfg(test)]
pub(crate) fn begins_ms(address: &str) -> u64 {
    let url = Url::parse(address).ok();
    let offset = url.as_ref().and_then(|url| {
        let (_, offset) = url.query_pairs().find(|(name, _)| name == "offset")?;
        offset.parse::<f64>().ok()
    });
    (offset.unwrap_or(0.0) * 1000.0).round() as u64
}
impl Session {
    /// Original here means uncapped fallback after a failed direct decode.
    pub fn transcode_url(&self, key: &str, quality: Quality) -> Result<Url> {
        self.hls(key, quality, uuid::Uuid::new_v4(), Subtitles::Off, 0)
    }
    /// PMS prepares the stream from `at_ms`. The playlist still covers the whole title and its clock
    /// stays the same, so the player has to seek there as well.
    pub(crate) fn hls(
        &self,
        key: &str,
        quality: Quality,
        session: uuid::Uuid,
        subtitles: Subtitles,
        at_ms: u64,
    ) -> Result<Url> {
        let mut url = self.hls_path(&metadata_path(key)?, quality, session, subtitles)?;
        if at_ms > 0 {
            let seconds = (at_ms as f64 / 1000.0).to_string();
            url.query_pairs_mut().append_pair("offset", &seconds);
        }
        Ok(url)
    }
    /// Transcodes whatever PMS serves at `path`: a library item or a tuned live session.
    pub(crate) fn hls_path(
        &self,
        path: &str,
        quality: Quality,
        session: uuid::Uuid,
        subtitles: Subtitles,
    ) -> Result<Url> {
        let mut url = self.stream("/video/:/transcode/universal/start.m3u8")?;
        url.query_pairs_mut().extend_pairs([
            ("path", path),
            ("protocol", "hls"),
            ("directPlay", "0"),
            (
                "directStream",
                if quality == Quality::Original && subtitles != Subtitles::Burn {
                    "1"
                } else {
                    "0"
                },
            ),
            ("directStreamAudio", "1"),
            (
                "subtitles",
                match subtitles {
                    Subtitles::Off => "none",
                    Subtitles::Burn => "burn",
                },
            ),
            ("mediaIndex", "0"),
            ("partIndex", "0"),
            ("session", &session.to_string()),
            ("X-Plex-Product", "Multiplex"),
            // Live PMS rejects "linux"/"macos" on universal transcodes with HTTP 400;
            // "Web" is universally recognized for HLS across Linux, macOS, and Windows.
            ("X-Plex-Platform", "Web"),
            ("X-Plex-Device", "Desktop"),
            ("X-Plex-Device-Name", "Multiplex Desktop"),
            ("X-Plex-Version", env!("CARGO_PKG_VERSION")),
        ]);
        if subtitles == Subtitles::Burn {
            url.query_pairs_mut().append_pair("subtitleSize", "100");
        }
        if let Some((bitrate, resolution)) = quality.cap() {
            url.query_pairs_mut().extend_pairs([
                ("maxVideoBitrate", bitrate),
                ("videoResolution", resolution),
                ("videoQuality", "100"),
            ]);
        }
        Ok(url)
    }

    /// Primes PMS `/video/:/transcode/universal/decision?hasMDE=1` before opening
    /// `start.m3u8`. Live PMS requires a decision for fresh client sessions; a 404
    /// from minimal emulators is ignored.
    pub(crate) fn prime_transcode(&self, hls_url: &Url) -> Result<()> {
        let Some(query) = hls_url.query() else {
            return Ok(());
        };
        let path = format!("/video/:/transcode/universal/decision?hasMDE=1&{query}");
        match self.pms::<serde_json::Value>(&path) {
            Ok(_) | Err(crate::net::Error::Status(_, 404)) => Ok(()),
            Err(err) => Err(err),
        }
    }
}

#[derive(Clone, Copy, PartialEq)]
pub(crate) struct Speed(f64);
impl Speed {
    pub const RATES: [f64; 7] = [0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0];
    pub fn new(rate: f64) -> Option<Self> {
        Self::RATES.contains(&rate).then_some(Self(rate))
    }
    pub fn rate(self) -> f64 {
        self.0
    }
}
