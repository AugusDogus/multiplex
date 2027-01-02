//! What outlives the app: appearance, themes, playback, caption size, and the last searches.
//!
//! Only the interactive binary opts into disk storage, as with [`crate::credentials`].
use std::{
    collections::BTreeMap,
    fs, io,
    path::{Path, PathBuf},
};

use serde::{Deserialize, Serialize};

use crate::{
    playback_defaults::{Picks, PlaybackDefaults},
    themes::{Scheme, Themes},
};

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "kebab-case")]
pub enum CaptionSize {
    Small,
    #[default]
    Medium,
    Large,
    ExtraLarge,
}

impl CaptionSize {
    pub const ALL: [Self; 4] = [Self::Small, Self::Medium, Self::Large, Self::ExtraLarge];

    pub const fn label(self) -> &'static str {
        match self {
            Self::Small => "Small",
            Self::Medium => "Medium",
            Self::Large => "Large",
            Self::ExtraLarge => "Extra Large",
        }
    }
}

/// How many searches are remembered for each profile.
const SEARCHES: usize = 5;

/// What each Plex profile searched for last on this computer, the newest first.
#[derive(Clone, Debug, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(transparent)]
pub struct Searches(BTreeMap<String, Vec<String>>);

impl Searches {
    pub fn of(&self, profile: &str) -> &[String] {
        self.0.get(profile).map_or(&[], Vec::as_slice)
    }

    /// Words searched for before move to the front, however they were written.
    pub(crate) fn remember(&mut self, profile: &str, words: &str) {
        let words = words.trim();
        if words.is_empty() {
            return;
        }
        let list = self.0.entry(profile.to_owned()).or_default();
        list.retain(|known| known.to_lowercase() != words.to_lowercase());
        list.insert(0, words.to_owned());
        list.truncate(SEARCHES);
    }

    pub(crate) fn forget(&mut self, profile: &str, words: &str) {
        if let Some(list) = self.0.get_mut(profile) {
            list.retain(|known| known != words);
        }
    }

    pub(crate) fn forget_profile(&mut self, profile: &str) {
        self.0.remove(profile);
    }

    pub(crate) fn clear(&mut self) {
        self.0.clear();
    }

    pub(crate) fn is_empty(&self) -> bool {
        self.0.is_empty()
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Prefs {
    pub scheme: Scheme,
    pub themes: Themes,
    /// Whether the next episode starts by itself.
    pub auto_play: bool,
    pub caption_size: CaptionSize,
    pub playback: PlaybackDefaults,
    pub picks: Picks,
    pub searches: Searches,
}

impl Default for Prefs {
    fn default() -> Self {
        Self {
            scheme: Scheme::System,
            themes: Themes::default(),
            auto_play: true,
            caption_size: CaptionSize::Medium,
            playback: PlaybackDefaults::default(),
            picks: Picks::default(),
            searches: Searches::default(),
        }
    }
}

/// Where preferences are kept. A file that cannot be read is left alone until the viewer changes
/// something.
#[derive(Clone)]
pub(crate) struct Store {
    path: PathBuf,
}

impl Store {
    pub fn new(dir: &Path) -> Self {
        Self {
            path: dir.join("preferences.json"),
        }
    }

    pub fn load(&self) -> Result<Prefs, String> {
        match fs::read(&self.path) {
            Ok(bytes) => serde_json::from_slice(&bytes).map_err(|_| {
                format!(
                    "Saved preferences in {} could not be read, so Multiplex is using its defaults. Changing a setting replaces that file.",
                    self.path.display()
                )
            }),
            Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(Prefs::default()),
            Err(error) => Err(format!(
                "Saved preferences in {} could not be opened: {error}. Multiplex is using its defaults.",
                self.path.display()
            )),
        }
    }

    pub fn save(&self, prefs: &Prefs) -> Result<(), String> {
        let write = || -> io::Result<()> {
            let dir = self.path.parent().unwrap_or(Path::new("."));
            fs::create_dir_all(dir)?;
            let file = tempfile::NamedTempFile::new_in(dir)?;
            serde_json::to_writer(file.as_file(), prefs)?;
            file.persist(&self.path)?;
            Ok(())
        };
        write().map_err(|error| {
            format!("This setting applies now but could not be saved for next time: {error}.")
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_profile_keeps_its_last_five_searches_without_repeating_one() {
        let mut searches = Searches::default();
        for words in [
            "one", "two", "three", "four", "five", "six", " Three ", "  ",
        ] {
            searches.remember("anna", words);
        }
        assert_eq!(searches.of("anna"), ["Three", "six", "five", "four", "two"]);
        assert!(searches.of("ben").is_empty());
        searches.forget("anna", "six");
        assert_eq!(searches.of("anna").len(), 4);
        searches.forget_profile("anna");
        assert!(searches.is_empty());
    }

    #[test]
    fn preferences_round_trip_and_survive_a_damaged_file() -> Result<(), Box<dyn std::error::Error>>
    {
        let dir = tempfile::tempdir()?;
        let store = Store::new(&dir.path().join("multiplex"));
        assert_eq!(store.load()?, Prefs::default());
        assert!(Prefs::default().auto_play);
        let mut prefs = Prefs {
            scheme: Scheme::Light,
            auto_play: false,
            caption_size: CaptionSize::ExtraLarge,
            ..Default::default()
        };
        let mine = crate::themes::Theme {
            id: "mine".into(),
            ..crate::themes::built_in()[0].dark.clone()
        };
        prefs.themes.install(vec![mine])?;
        prefs.playback.quality_away = crate::quality::Quality::P720;
        prefs.playback.audio = Some("ja".into());
        prefs.picks.remember(crate::playback_defaults::Pick {
            video: "den/7".into(),
            audio: Some(2),
            subtitle: None,
        });
        prefs.searches.remember("anna", "blue exorcist");
        store.save(&prefs)?;
        assert_eq!(store.load()?, prefs);

        // An older file without newer settings keeps their defaults.
        fs::write(&store.path, r#"{"scheme":"dark"}"#)?;
        let older = store.load()?;
        assert_eq!((older.scheme, older.auto_play), (Scheme::Dark, true));

        fs::write(&store.path, "{")?;
        assert!(store.load().is_err());
        assert_eq!(fs::read_to_string(&store.path)?, "{");
        Ok(())
    }
}
