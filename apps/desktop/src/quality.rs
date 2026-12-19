use crate::{
    catalog::metadata_path,
    net::{Result, Session},
};
use url::Url;

#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub enum Quality {
    #[default]
    Original,
    P1080,
    P720,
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

impl Session {
    /// Original here means uncapped fallback after a failed direct decode.
    pub fn transcode_url(&self, key: &str, quality: Quality) -> Result<Url> {
        let path = metadata_path(key)?;
        let mut url = self.stream("/video/:/transcode/universal/start.m3u8")?;
        url.query_pairs_mut().extend_pairs([
            ("path", path.as_str()),
            ("protocol", "hls"),
            ("directPlay", "0"),
            ("directStream", "0"),
            ("mediaIndex", "0"),
            ("partIndex", "0"),
            ("session", &uuid::Uuid::new_v4().to_string()),
            ("X-Plex-Product", "Multiplex"),
            ("X-Plex-Platform", std::env::consts::OS),
            ("X-Plex-Version", env!("CARGO_PKG_VERSION")),
        ]);
        if let Some((bitrate, resolution)) = quality.cap() {
            url.query_pairs_mut().extend_pairs([
                ("maxVideoBitrate", bitrate),
                ("videoResolution", resolution),
                ("videoQuality", "100"),
            ]);
        }
        Ok(url)
    }
}

#[derive(Clone, Copy, PartialEq)]
pub(crate) struct Speed(f64);
impl Speed {
    pub const RATES: [f64; 6] = [0.5, 0.75, 1.0, 1.25, 1.5, 2.0];
    pub fn new(rate: f64) -> Option<Self> {
        Self::RATES.contains(&rate).then_some(Self(rate))
    }
    pub fn rate(self) -> f64 {
        self.0
    }
}
