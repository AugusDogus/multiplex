//! Color scheme, themes, and the dialog that adds them.
use std::{path::PathBuf, sync::mpsc};

use rune::TextEdit;

use super::{DesktopState, Panel};
use crate::{
    playback_defaults::PlaybackDefaults,
    prefs::{CaptionSize, Prefs},
    themes::{
        Appearance, Scheme, Skin, Theme,
        open_vsx::{self, Extension},
        vscode,
    },
};

/// What the Add theme dialog's background work reports.
pub(super) enum ThemeWork {
    Found(Result<Vec<Extension>, String>),
    Read(Result<Vec<Theme>, String>),
}

/// Community search in the Add theme dialog.
#[derive(Default)]
pub enum ThemeSearch {
    #[default]
    Idle,
    Searching,
    Found(Vec<Extension>),
    Failed(String),
}

#[derive(Default)]
pub struct AddTheme {
    pub edit: TextEdit,
    pub search: ThemeSearch,
    /// Extension being added, or an empty name while files are read.
    pub adding: Option<String>,
    pub error: Option<String>,
}

impl DesktopState {
    /// Colors to draw with, given whether the device is dark.
    #[must_use]
    pub fn skin(&self, system_dark: bool) -> Skin {
        self.prefs
            .themes
            .skin(self.prefs.scheme.appearance(system_dark))
    }

    pub fn set_scheme(&mut self, scheme: Scheme) {
        self.change_prefs(|prefs| prefs.scheme = scheme);
    }

    pub fn choose_theme(&mut self, appearance: Appearance, id: Option<String>) {
        self.change_prefs(|prefs| prefs.themes.choose(appearance, id));
    }

    pub(crate) fn remove_theme(&mut self, id: &str) {
        self.panel = Panel::Closed;
        self.change_prefs(|prefs| prefs.themes.remove(id));
    }

    pub(crate) fn set_auto_play(&mut self, on: bool) {
        self.change_prefs(|prefs| prefs.auto_play = on);
        self.send_auto_play();
    }

    pub(super) fn send_auto_play(&mut self) {
        self.send_online(crate::live::Command::AutoPlay(self.prefs.auto_play));
    }

    pub(super) fn send_playback_defaults(&mut self) {
        let (defaults, picks) = (self.prefs.playback.clone(), self.prefs.picks.clone());
        self.send_online(crate::live::Command::Defaults(
            Box::new(defaults),
            Box::new(picks),
        ));
    }

    /// Changes what titles start with. One that is playing goes on as it is.
    pub(crate) fn change_playback(&mut self, change: impl FnOnce(&mut PlaybackDefaults)) {
        self.panel = Panel::Closed;
        self.change_prefs(|prefs| change(&mut prefs.playback));
        self.send_playback_defaults();
    }

    pub(crate) fn set_caption_size(&mut self, size: CaptionSize) {
        self.change_prefs(|prefs| prefs.caption_size = size);
    }

    pub(super) fn change_prefs(&mut self, change: impl FnOnce(&mut Prefs)) {
        change(&mut self.prefs);
        if let Some(store) = &self.prefs_store
            && let Err(error) = store.save(&self.prefs)
        {
            self.status = error;
        }
    }

    pub(super) fn load_prefs(&mut self, store: crate::prefs::Store) {
        match store.load() {
            Ok(prefs) => self.prefs = prefs,
            Err(error) => self.status = error,
        }
        self.prefs_store = Some(store);
    }

    fn theme_dialog(&mut self) -> Option<&mut AddTheme> {
        match &mut self.panel {
            Panel::AddTheme(dialog) => Some(dialog),
            _ => None,
        }
    }

    pub(crate) fn theme_error(&mut self, error: String) {
        if let Some(dialog) = self.theme_dialog() {
            dialog.error = Some(error);
        }
    }

    /// Runs theme work off the UI thread. A newer request replaces the one before it.
    fn theme_task(&mut self, work: impl FnOnce() -> ThemeWork + Send + 'static) {
        let (tx, rx) = mpsc::channel();
        let wake = self.wake.clone();
        self.theme_work = Some(rx);
        std::thread::spawn(move || {
            if tx.send(work()).is_ok()
                && let Some(wake) = wake
            {
                wake();
            }
        });
    }

    pub(crate) fn search_themes(&mut self) {
        let Some(dialog) = self.theme_dialog() else {
            return;
        };
        let query = dialog.edit.text.trim().to_owned();
        if query.is_empty() || dialog.adding.is_some() {
            return;
        }
        dialog.search = ThemeSearch::Searching;
        dialog.error = None;
        self.theme_task(move || ThemeWork::Found(open_vsx::search(&query)));
    }

    pub(crate) fn add_extension(&mut self, extension: Extension) {
        if let Some(dialog) = self.theme_dialog() {
            dialog.adding = Some(extension.id());
            dialog.error = None;
            self.theme_task(move || ThemeWork::Read(open_vsx::install(&extension)));
        }
    }

    pub(crate) fn import_theme_files(&mut self, files: Vec<PathBuf>) {
        if let Some(dialog) = self.theme_dialog()
            && !files.is_empty()
        {
            dialog.adding = Some(String::new());
            dialog.error = None;
            self.theme_task(move || {
                ThemeWork::Read(files.iter().map(|path| read_theme(path)).collect())
            });
        }
    }

    /// Applies finished theme work. Closing the dialog drops its result.
    pub(super) fn poll_themes(&mut self) -> bool {
        let Some(work) = self.theme_work.as_ref().and_then(|rx| rx.try_recv().ok()) else {
            return false;
        };
        self.theme_work = None;
        let Some(dialog) = self.theme_dialog() else {
            return true;
        };
        dialog.adding = None;
        match work {
            ThemeWork::Found(Ok(found)) => dialog.search = ThemeSearch::Found(found),
            ThemeWork::Found(Err(error)) => dialog.search = ThemeSearch::Failed(error),
            ThemeWork::Read(Err(error)) => dialog.error = Some(error),
            ThemeWork::Read(Ok(themes)) => {
                let mut next = self.prefs.themes.clone();
                match next.install(themes) {
                    Ok(_) => {
                        self.panel = Panel::Closed;
                        self.change_prefs(|prefs| prefs.themes = next);
                    }
                    Err(error) => {
                        if let Some(dialog) = self.theme_dialog() {
                            dialog.error = Some(error.into());
                        }
                    }
                }
            }
        }
        true
    }
}

fn read_theme(path: &std::path::Path) -> Result<Theme, String> {
    let name = path.file_name().unwrap_or_default().to_string_lossy();
    let unreadable = |error: std::io::Error| {
        format!("{name} could not be opened: {error}. Choose another file.")
    };
    let size = std::fs::metadata(path).map_err(unreadable)?.len();
    if size > vscode::MAX_BYTES as u64 {
        return Err(format!(
            "{name} is larger than 1 MB. Export just the color theme and try again."
        ));
    }
    let source = std::fs::read_to_string(path).map_err(unreadable)?;
    vscode::parse(&source, &name)
}
