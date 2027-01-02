//! The search palette: app actions and titles from every connected server.
use std::sync::Arc;

use rune::TextEdit;

use super::{DesktopState, Panel, Screen, SettingsPage};
use crate::{
    catalog::{Person, SearchPage},
    live::{Command, Opening, Update},
    metadata::{Kind, Metadata},
    themes::Scheme,
};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Action {
    Home,
    Watchlist,
    Appearance,
    Playback,
    Scheme(Scheme),
}

impl Action {
    const ALL: [Self; 7] = [
        Self::Home,
        Self::Watchlist,
        Self::Appearance,
        Self::Playback,
        Self::Scheme(Scheme::Light),
        Self::Scheme(Scheme::Dark),
        Self::Scheme(Scheme::System),
    ];

    pub const fn label(self) -> &'static str {
        match self {
            Self::Home => "Go to Home",
            Self::Watchlist => "Open Watchlist",
            Self::Appearance => "Appearance settings",
            Self::Playback => "Playback settings",
            Self::Scheme(Scheme::Light) => "Use light mode",
            Self::Scheme(Scheme::Dark) => "Use dark mode",
            Self::Scheme(Scheme::System) => "Use system theme",
        }
    }

    const fn keywords(self) -> &'static str {
        match self {
            Self::Home => "navigation library",
            Self::Watchlist => "navigation saved watch later",
            Self::Appearance => "preferences colors themes install",
            Self::Playback => "preferences quality audio subtitles language auto play",
            Self::Scheme(Scheme::System) => "mode appearance automatic device",
            Self::Scheme(_) => "theme appearance",
        }
    }

    /// Actions whose name or keywords contain every word typed. An empty query lists them all.
    pub fn matching(query: &str) -> Vec<Self> {
        let query = query.to_lowercase();
        let matches = |action: &Self| {
            let text = format!("{} {}", action.label(), action.keywords()).to_lowercase();
            query.split_whitespace().all(|word| text.contains(word))
        };
        Self::ALL.into_iter().filter(matches).collect()
    }
}

/// A search result and the server it is on.
pub struct Hit {
    pub machine: String,
    pub server: String,
    pub what: Found,
}

pub enum Found {
    Title(Box<Metadata>),
    Person(Person),
}

/// Headings results are listed under, in order, with how many each shows.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Group {
    Movies,
    Tv,
    Music,
    People,
    Collections,
}

impl Group {
    pub const ALL: [Self; 5] = [
        Self::Movies,
        Self::Tv,
        Self::Music,
        Self::People,
        Self::Collections,
    ];

    pub const fn label(self) -> &'static str {
        match self {
            Self::Movies => "Movies",
            Self::Tv => "TV Shows & Episodes",
            Self::Music => "Music",
            Self::People => "People",
            Self::Collections => "Collections",
        }
    }

    const fn limit(self) -> usize {
        match self {
            Self::Movies | Self::Tv | Self::Music | Self::People => 10,
            Self::Collections => 5,
        }
    }

    fn of(what: &Found) -> Option<Self> {
        match what {
            Found::Person(_) => Some(Self::People),
            Found::Title(item) => match item.kind() {
                Kind::Movie => Some(Self::Movies),
                Kind::Show | Kind::Season | Kind::Episode => Some(Self::Tv),
                Kind::Artist | Kind::Album | Kind::Track => Some(Self::Music),
                Kind::Collection => Some(Self::Collections),
                _ => None,
            },
        }
    }
}

/// One row the cursor can rest on.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Row {
    /// Index in [`Palette::recent`].
    Recent(usize),
    Action(Action),
    /// Index in [`Palette::hits`].
    Hit(usize),
}

#[derive(Default)]
pub struct Palette {
    pub edit: TextEdit,
    /// What this profile searched for last, offered before anything is typed.
    pub recent: Vec<String>,
    pub cursor: usize,
    pub hits: Vec<Hit>,
    /// Whether some server has yet to answer.
    pub searching: bool,
    /// Why nothing was found, when every server failed.
    pub failed: bool,
    answered: bool,
    request: Arc<()>,
}

impl Palette {
    pub fn query(&self) -> &str {
        self.edit.text.trim()
    }

    /// How many of the last searches are listed.
    pub fn recent_shown(&self) -> usize {
        if self.query().is_empty() {
            self.recent.len()
        } else {
            0
        }
    }

    pub fn actions(&self) -> Vec<Action> {
        Action::matching(self.query())
    }

    /// Results under `group`, as indices in [`Self::hits`].
    pub fn group(&self, group: Group) -> Vec<usize> {
        let hits = self.hits.iter().enumerate();
        hits.filter(|(_, hit)| Group::of(&hit.what) == Some(group))
            .map(|(i, _)| i)
            .take(group.limit())
            .collect()
    }

    /// Every row in the order it is shown.
    pub fn rows(&self) -> Vec<Row> {
        (0..self.recent_shown())
            .map(Row::Recent)
            .chain(self.actions().into_iter().map(Row::Action))
            .chain(
                Group::ALL
                    .into_iter()
                    .flat_map(|group| self.group(group))
                    .map(Row::Hit),
            )
            .collect()
    }

    #[cfg(test)]
    pub(super) fn request(&self) -> std::sync::Weak<()> {
        Arc::downgrade(&self.request)
    }

    pub fn step(&mut self, down: bool) {
        let last = self.rows().len().saturating_sub(1);
        self.cursor = if down {
            (self.cursor + 1).min(last)
        } else {
            self.cursor.saturating_sub(1)
        };
    }

    /// Adds one server's results. Until a server answers the new query, the last one's stay away.
    fn found(&mut self, machine: &str, server: &str, page: crate::net::Result<SearchPage>) {
        let Ok(page) = page else {
            return;
        };
        self.answered = true;
        let selected = self.rows().get(self.cursor).copied();
        let titles = page.items.into_iter().map(|i| Found::Title(Box::new(i)));
        let people = page.people.into_iter().map(Found::Person);
        self.hits.extend(titles.chain(people).map(|what| Hit {
            machine: machine.to_owned(),
            server: server.to_owned(),
            what,
        }));
        // Results can land above the selected row, which must stay the one Enter opens.
        if let Some(place) = self.rows().iter().position(|row| Some(*row) == selected) {
            self.cursor = place;
        }
    }
}

impl DesktopState {
    /// Whether there is a server to search, or will be.
    pub(crate) fn can_search(&self) -> bool {
        self.server_name.is_some() || self.is_arriving()
    }

    pub(crate) fn begin_search(&mut self) {
        self.panel = Panel::Search(Box::new(Palette {
            recent: self.recent_searches().to_vec(),
            ..Default::default()
        }));
    }

    /// Whose searches are remembered.
    fn searcher(&self) -> Option<String> {
        let account = self.account.as_ref()?;
        Some(
            account
                .uuid
                .clone()
                .unwrap_or_else(|| account.id.to_string()),
        )
    }

    pub(crate) fn recent_searches(&self) -> &[String] {
        self.searcher()
            .map_or(&[], |profile| self.prefs.searches.of(&profile))
    }

    fn remember_search(&mut self, words: &str) {
        if let Some(profile) = self.searcher() {
            self.change_prefs(|prefs| prefs.searches.remember(&profile, words));
        }
    }

    /// Takes one of the last searches off the list, or all of them.
    pub(crate) fn forget_search(&mut self, index: Option<usize>) {
        let Some(profile) = self.searcher() else {
            return;
        };
        let words = index.and_then(|i| self.recent_searches().get(i).cloned());
        self.change_prefs(|prefs| match words {
            Some(words) => prefs.searches.forget(&profile, &words),
            None => prefs.searches.forget_profile(&profile),
        });
        let recent = self.recent_searches().to_vec();
        if let Some(palette) = self.search_palette_mut() {
            palette.recent = recent;
            palette.cursor = palette.cursor.min(palette.rows().len().saturating_sub(1));
        }
    }

    pub(crate) fn search_palette(&self) -> Option<&Palette> {
        match &self.panel {
            Panel::Search(palette) => Some(palette),
            _ => None,
        }
    }

    pub(crate) fn search_palette_mut(&mut self) -> Option<&mut Palette> {
        match &mut self.panel {
            Panel::Search(palette) => Some(palette),
            _ => None,
        }
    }

    /// Opens the palette on `query`, as typing it would.
    pub fn search_for(&mut self, query: &str) {
        self.begin_search();
        if let Some(palette) = self.search_palette_mut() {
            palette.edit = TextEdit::new(query);
        }
        self.search_changed();
    }

    /// Searches again after typing. Results of the previous query are hidden at once.
    pub(crate) fn search_changed(&mut self) {
        let Panel::Search(palette) = &mut self.panel else {
            return;
        };
        palette.request = Arc::new(());
        palette.hits.clear();
        palette.cursor = 0;
        palette.failed = false;
        palette.answered = false;
        palette.searching = false;
        let query = palette.query().to_owned();
        if query.is_empty() {
            return;
        }
        let request = Arc::downgrade(&palette.request);
        if self.is_online() {
            if let Some(palette) = self.search_palette_mut() {
                palette.searching = true;
            }
            self.send_online(Command::Search(request, query));
        }
    }

    pub(super) fn search_update(&mut self, update: Update) {
        let name = |machine: &str| {
            let server = self.servers.iter().find(|s| s.machine_id == machine);
            server
                .map(|s| s.name.clone())
                .or_else(|| self.server_name.clone())
                .unwrap_or_default()
        };
        match update {
            Update::Found(request, machine, page) if request.upgrade().is_some() => {
                let server = name(&machine);
                if let Some(palette) = self.search_palette_mut() {
                    palette.found(&machine, &server, page);
                }
            }
            Update::SearchDone(request) if request.upgrade().is_some() => {
                if let Some(palette) = self.search_palette_mut() {
                    palette.searching = false;
                    palette.failed = !palette.answered;
                }
            }
            _ => {}
        }
    }

    pub(crate) fn choose_row(&mut self, row: Row) {
        match row {
            Row::Recent(index) => {
                let words = self.recent_searches().get(index).cloned();
                if let Some(words) = words {
                    self.search_for(&words);
                }
            }
            Row::Action(action) => self.run_action(action),
            Row::Hit(index) => {
                let Panel::Search(palette) = std::mem::take(&mut self.panel) else {
                    return;
                };
                let Palette { mut hits, edit, .. } = *palette;
                if index >= hits.len() {
                    return;
                }
                self.remember_search(&edit.text);
                let Hit { machine, what, .. } = hits.swap_remove(index);
                match what {
                    Found::Title(item) => self.open_on(&machine, Opening::Item(item)),
                    Found::Person(person) => self.open_on(&machine, Opening::Person(person)),
                }
            }
        }
    }

    pub(crate) fn choose_cursor(&mut self) {
        let Some(palette) = self.search_palette() else {
            return;
        };
        let words = palette.query().to_owned();
        match palette.rows().get(palette.cursor).copied() {
            Some(row) => self.choose_row(row),
            // Enter was faster than the results.
            None => self.remember_search(&words),
        }
    }

    fn run_action(&mut self, action: Action) {
        self.panel = Panel::Closed;
        match action {
            Action::Home => self.open_home(),
            Action::Watchlist => self.open_watchlist(),
            Action::Appearance => self.open_settings(SettingsPage::Appearance),
            Action::Playback => self.open_settings(SettingsPage::Playback),
            Action::Scheme(scheme) => self.set_scheme(scheme),
        }
    }

    pub(crate) fn open_settings(&mut self, page: SettingsPage) {
        self.pages.clear();
        self.panel = Panel::Closed;
        self.screen = Screen::Settings;
        self.settings_page = page;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn actions_match_every_word_in_any_order() {
        let labels = |query| {
            let actions = Action::matching(query);
            actions.into_iter().map(Action::label).collect::<Vec<_>>()
        };
        assert_eq!(labels("").len(), 7);
        assert_eq!(labels("subtitles"), ["Playback settings"]);
        assert_eq!(labels("light"), ["Use light mode"]);
        assert_eq!(labels("MODE dark"), ["Use dark mode"]);
        assert_eq!(labels("themes"), ["Appearance settings"]);
        assert!(labels("severance").is_empty());
    }

    fn page(titles: &[(&str, &str)]) -> SearchPage {
        SearchPage {
            items: titles
                .iter()
                .map(|(kind, title)| {
                    serde_json::from_value(
                        serde_json::json!({"ratingKey": title, "type": kind, "title": title}),
                    )
                    .unwrap_or_default()
                })
                .collect(),
            people: vec![],
        }
    }

    #[test]
    fn results_from_every_server_are_grouped_and_labelled() {
        let mut palette = Palette {
            edit: TextEdit::new("light"),
            ..Default::default()
        };
        palette.found(
            "a",
            "Local",
            Ok(page(&[("episode", "Lights"), ("movie", "First Light")])),
        );
        palette.found(
            "b",
            "Archive",
            Ok(page(&[("movie", "Light Years"), ("photo", "Lamp")])),
        );
        palette.found("c", "NAS", Err(crate::net::Error::Discovery));
        let servers = |group| -> Vec<_> {
            let hits = palette.group(group).into_iter();
            hits.map(|i| palette.hits[i].server.as_str()).collect()
        };
        assert_eq!(servers(Group::Movies), ["Local", "Archive"]);
        assert_eq!(servers(Group::Tv), ["Local"]);
        // Actions come first, then groups in order. A kind without a group is not listed.
        assert_eq!(
            palette.rows(),
            [
                Row::Action(Action::Scheme(Scheme::Light)),
                Row::Hit(1),
                Row::Hit(2),
                Row::Hit(0)
            ]
        );
        for _ in 0..9 {
            palette.step(true);
        }
        assert_eq!(palette.cursor, 3);
        palette.step(false);
        assert_eq!(palette.cursor, 2);
    }

    #[test]
    fn results_that_arrive_above_the_selected_one_do_not_take_its_place() {
        let mut palette = Palette {
            edit: TextEdit::new("orbit"),
            ..Default::default()
        };
        let shows = page(&[("show", "Orbit"), ("show", "Orbital")]);
        palette.found("a", "Local", Ok(shows));
        palette.step(true);
        let chosen = |palette: &Palette| palette.rows().get(palette.cursor).copied();
        assert_eq!(chosen(&palette), Some(Row::Hit(1)));
        palette.found("b", "Archive", Ok(page(&[("movie", "First Orbit")])));
        assert_eq!(chosen(&palette), Some(Row::Hit(1)));
    }

    #[test]
    fn long_groups_are_cut_to_their_limit() {
        let mut palette = Palette::default();
        let titles: Vec<_> = (0..12).map(|i| ("collection", i.to_string())).collect();
        let titles: Vec<_> = titles.iter().map(|(k, t)| (*k, t.as_str())).collect();
        palette.found("a", "Local", Ok(page(&titles)));
        assert_eq!(palette.group(Group::Collections).len(), 5);
    }
}
