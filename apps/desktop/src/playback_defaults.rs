//! What titles start with on this computer: quality, audio and subtitles, as every Multiplex app
//! has them. Never sent to Plex as a setting. A pick in the player wins for that video.
use std::sync::LazyLock;

use serde::{Deserialize, Serialize};

use crate::{
    catalog::{PlaybackDetails, Stream},
    quality::Quality,
};

pub const SET_BY_PLEX: &str = "Set by Plex";

/// A language a viewer can prefer, with every code Plex writes it as.
#[derive(Deserialize)]
pub struct Language {
    pub tag: String,
    pub name: String,
    codes: Vec<String>,
}

static LANGUAGES: LazyLock<Vec<Language>> = LazyLock::new(|| {
    serde_json::from_str(include_str!("../assets/languages.json")).unwrap_or_default()
});

impl Language {
    pub fn all() -> &'static [Self] {
        &LANGUAGES
    }

    /// The language of any code for it: `ger`, `deu`, `de`, `de-AT` or `de_AT`.
    pub fn of(code: &str) -> Option<&'static Self> {
        let code = code.to_lowercase();
        let base = code.split(['-', '_', '.']).next()?;
        Self::all()
            .iter()
            .find(|language| language.tag == base || language.codes.iter().any(|c| c == base))
    }

    /// The language this computer is set to.
    pub fn of_device() -> Option<&'static Self> {
        Self::of(&sys_locale::get_locale()?)
    }

    fn of_stream(stream: &Stream) -> Option<&'static Self> {
        let named = || {
            let name = stream.language.as_deref()?;
            Self::all()
                .iter()
                .find(|language| language.name.eq_ignore_ascii_case(name))
        };
        stream
            .language_code
            .as_deref()
            .and_then(Self::of)
            .or_else(named)
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum SubtitleMode {
    #[default]
    Plex,
    Always,
    Foreign,
    Never,
}

impl SubtitleMode {
    pub const ALL: [Self; 4] = [Self::Plex, Self::Always, Self::Foreign, Self::Never];

    pub const fn label(self) -> &'static str {
        match self {
            Self::Plex => SET_BY_PLEX,
            Self::Always => "Always",
            Self::Foreign => "With Foreign Audio",
            Self::Never => "Never",
        }
    }
}

/// `None` for a language is Plex's own choice. Languages are tags of `languages.json`.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct PlaybackDefaults {
    pub quality_at_home: Quality,
    pub quality_away: Quality,
    pub audio: Option<String>,
    pub subtitles: Option<String>,
    pub show_subtitles: SubtitleMode,
}

impl PlaybackDefaults {
    /// Home is where the server's connection is local.
    pub const fn quality(&self, local: bool) -> Quality {
        if local {
            self.quality_at_home
        } else {
            self.quality_away
        }
    }

    /// The audio and subtitle a title starts with. Where it has none in a preferred language,
    /// Plex's choice stays. Audio is foreign when it is not in the preferred language, or without
    /// one in the device's. `playback-preferences.vectors.json` has the cases for every app.
    pub(crate) fn tracks(
        &self,
        details: &PlaybackDetails,
        device: Option<&str>,
    ) -> (Option<u64>, Option<u64>) {
        let of_kind = |kind: u8| -> Vec<&Stream> {
            let streams = details.streams.iter();
            streams.filter(|s| s.stream_type == kind).collect()
        };
        let (spoken, written) = (of_kind(2), of_kind(3));
        let plex_audio = details.effective_audio();
        let audio = pick(&spoken, self.audio.as_deref(), plex_audio).or(plex_audio);
        let plex_subtitle = details.selected(3);
        let wanted = pick(&written, self.subtitles.as_deref(), plex_subtitle);
        let any = || {
            wanted
                .or(plex_subtitle)
                .or_else(|| pick(&written, device, None))
                .or_else(|| written.iter().copied().find(|s| s.default))
                .or_else(|| written.iter().copied().find(|s| !s.is_forced()))
        };
        let subtitle = match self.show_subtitles {
            SubtitleMode::Plex => plex_subtitle.map(|plex| wanted.unwrap_or(plex)),
            SubtitleMode::Never => None,
            SubtitleMode::Always => any(),
            SubtitleMode::Foreign => {
                let heard = audio.and_then(Language::of_stream);
                let own = self.audio.as_deref().or(device);
                match (heard, own) {
                    (Some(heard), Some(own)) if heard.tag != own => any(),
                    // Forced subtitles translate only what is foreign in the film.
                    _ => plex_subtitle.filter(|s| s.is_forced()),
                }
            }
        };
        (audio.map(|s| s.id), subtitle.map(|s| s.id))
    }
}

/// The selected track if it is in `language`, else a plain one before SDH, forced or commentary.
fn pick<'a>(
    streams: &[&'a Stream],
    language: Option<&str>,
    selected: Option<&Stream>,
) -> Option<&'a Stream> {
    let language = language?;
    let commentary = |s: &Stream| {
        [&s.title, &s.extended_display_title, &s.display_title]
            .into_iter()
            .flatten()
            .any(|title| title.to_lowercase().contains("commentary"))
    };
    streams
        .iter()
        .copied()
        .filter(|s| Language::of_stream(s).is_some_and(|l| l.tag == language))
        .min_by_key(|s| {
            if selected.is_some_and(|selected| selected.id == s.id) {
                0
            } else if s.is_forced() || commentary(s) {
                3
            } else if s.is_sdh() {
                2
            } else {
                1
            }
        })
}

/// One setting of the Playback page. Every Multiplex app has them under these names, in this order.
/// Auto Play, which is a switch, follows them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PlaybackSetting {
    QualityAtHome,
    QualityAway,
    AudioLanguage,
    SubtitleLanguage,
    ShowSubtitles,
}

/// One choice of a setting, and the defaults it leads to.
pub struct Choice {
    pub label: &'static str,
    pub selected: bool,
    pub result: PlaybackDefaults,
}

impl PlaybackSetting {
    pub const ALL: [Self; 5] = [
        Self::QualityAtHome,
        Self::QualityAway,
        Self::AudioLanguage,
        Self::SubtitleLanguage,
        Self::ShowSubtitles,
    ];

    pub const fn key(self) -> &'static str {
        match self {
            Self::QualityAtHome => "playback-quality-home",
            Self::QualityAway => "playback-quality-away",
            Self::AudioLanguage => "playback-audio",
            Self::SubtitleLanguage => "playback-subtitles",
            Self::ShowSubtitles => "playback-show-subtitles",
        }
    }

    pub const fn label(self) -> &'static str {
        match self {
            Self::QualityAtHome => "Quality at Home",
            Self::QualityAway => "Quality Away",
            Self::AudioLanguage => "Audio Language",
            Self::SubtitleLanguage => "Subtitle Language",
            Self::ShowSubtitles => "Show Subtitles",
        }
    }

    pub const fn detail(self) -> Option<&'static str> {
        match self {
            Self::QualityAtHome => Some("On the same network as your server"),
            Self::QualityAway => Some("Everywhere else"),
            _ => None,
        }
    }

    pub fn choices(self, now: &PlaybackDefaults) -> Vec<Choice> {
        let with = |change: &dyn Fn(&mut PlaybackDefaults)| {
            let mut result = now.clone();
            change(&mut result);
            result
        };
        let languages = |set: &dyn Fn(&mut PlaybackDefaults, Option<String>)| {
            let named = Language::all()
                .iter()
                .map(|language| (language.name.as_str(), Some(language.tag.clone())));
            std::iter::once((SET_BY_PLEX, None))
                .chain(named)
                .map(|(label, tag)| (label, with(&|to| set(to, tag.clone()))))
                .collect()
        };
        let choices: Vec<(&'static str, PlaybackDefaults)> = match self {
            Self::QualityAtHome => Quality::ALL
                .map(|quality| (quality.label(), with(&|to| to.quality_at_home = quality)))
                .into(),
            Self::QualityAway => Quality::ALL
                .map(|quality| (quality.label(), with(&|to| to.quality_away = quality)))
                .into(),
            Self::AudioLanguage => languages(&|to, tag| to.audio = tag),
            Self::SubtitleLanguage => languages(&|to, tag| to.subtitles = tag),
            Self::ShowSubtitles => SubtitleMode::ALL
                .map(|mode| (mode.label(), with(&|to| to.show_subtitles = mode)))
                .into(),
        };
        choices
            .into_iter()
            .map(|(label, result)| Choice {
                label,
                selected: result == *now,
                result,
            })
            .collect()
    }

    /// What it is set to now.
    pub fn value(self, now: &PlaybackDefaults) -> &'static str {
        self.choices(now)
            .into_iter()
            .find(|choice| choice.selected)
            .map_or(SET_BY_PLEX, |choice| choice.label)
    }
}

/// Tracks a viewer picked in the player for one video, which the defaults then leave alone.
#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Pick {
    /// The server and the part, since every server numbers its own.
    pub video: String,
    pub audio: Option<u64>,
    pub subtitle: Option<u64>,
}

/// Videos to remember picks for, newest last.
const MAX_PICKS: usize = 500;

#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(transparent)]
pub struct Picks(Vec<Pick>);

impl Picks {
    pub fn get(&self, video: &str) -> Option<&Pick> {
        self.0.iter().find(|pick| pick.video == video)
    }

    pub fn remember(&mut self, pick: Pick) {
        self.0.retain(|known| known.video != pick.video);
        self.0.push(pick);
        let extra = self.0.len().saturating_sub(MAX_PICKS);
        self.0.drain(..extra);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    type TestResult = Result<(), Box<dyn std::error::Error>>;

    #[derive(Deserialize)]
    struct Vectors {
        cases: Vec<Case>,
    }
    #[derive(Deserialize)]
    struct Case {
        name: String,
        device: Option<String>,
        preferences: Preferences,
        streams: Vec<Stream>,
        expect: Expected,
    }
    #[derive(Deserialize)]
    struct Preferences {
        audio: Option<String>,
        subtitles: Option<String>,
        show: SubtitleMode,
    }
    #[derive(Deserialize)]
    struct Expected {
        audio: Option<u64>,
        subtitle: Option<u64>,
    }

    #[test]
    fn titles_start_with_the_same_tracks_as_in_every_app() -> TestResult {
        let vectors: Vectors = serde_json::from_str(include_str!(
            "../../../spec/conformance/playback-preferences.vectors.json"
        ))?;
        assert!(vectors.cases.len() > 20);
        for case in vectors.cases {
            let defaults = PlaybackDefaults {
                audio: case.preferences.audio,
                subtitles: case.preferences.subtitles,
                show_subtitles: case.preferences.show,
                ..Default::default()
            };
            let details = PlaybackDetails {
                streams: case.streams,
                ..Default::default()
            };
            assert_eq!(
                defaults.tracks(&details, case.device.as_deref()),
                (case.expect.audio, case.expect.subtitle),
                "{}",
                case.name
            );
        }
        Ok(())
    }

    #[test]
    fn the_web_offers_the_same_languages() -> TestResult {
        let web: serde_json::Value =
            serde_json::from_str(include_str!("../../web/src/client/languages.json"))?;
        let desktop: serde_json::Value =
            serde_json::from_str(include_str!("../assets/languages.json"))?;
        assert_eq!(web, desktop);
        assert_eq!(Language::all().len(), 45);
        let tag = |code: &str| Language::of(code).map(|language| language.tag.as_str());
        assert_eq!(tag("pt-BR"), Some("pt"));
        assert_eq!(tag("nb_NO.UTF-8"), Some("no"));
        assert_eq!(tag("und"), None);
        Ok(())
    }

    #[test]
    fn every_app_has_the_same_settings_in_the_same_order() {
        let none = PlaybackDefaults::default();
        let settings = PlaybackSetting::ALL.map(|s| (s.label(), s.value(&none)));
        assert_eq!(
            settings,
            [
                ("Quality at Home", "Original"),
                ("Quality Away", "Original"),
                ("Audio Language", "Set by Plex"),
                ("Subtitle Language", "Set by Plex"),
                ("Show Subtitles", "Set by Plex"),
            ]
        );
        for setting in PlaybackSetting::ALL {
            for choice in setting.choices(&none) {
                assert_eq!(setting.value(&choice.result), choice.label);
            }
        }
    }

    #[test]
    fn picks_are_kept_for_the_last_500_videos() {
        let pick = |part: usize| Pick {
            video: format!("den/{part}"),
            audio: Some(1),
            subtitle: None,
        };
        let mut picks = Picks::default();
        for part in 1..=MAX_PICKS {
            picks.remember(pick(part));
        }
        // Picked again, so it is the newest now.
        picks.remember(pick(1));
        picks.remember(pick(501));
        let known = [1, 2, 3, 501].map(|part| picks.get(&format!("den/{part}")).is_some());
        assert_eq!(known, [true, false, true, true]);
    }
}
