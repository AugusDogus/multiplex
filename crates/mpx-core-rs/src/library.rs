//! Library browsing: the types, filters and sorts a server offers, and the query they build.
//!
//! PMS describes them in `Meta` when `/library/sections/:id/all` is asked with `includeMeta=1`.
use std::collections::BTreeMap;

use mpx_protocol::lenient;
use serde::Deserialize;

/// Sort used when the server offers none.
const TITLE_SORT: &str = "titleSort";

#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
#[serde(default)]
pub struct LibraryMeta {
    #[serde(rename = "Type", deserialize_with = "lenient::list")]
    pub types: Vec<LibraryType>,
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
pub struct LibraryType {
    /// `/library/sections/2/all?type=3`. Folder views have no `type` and are not grids.
    #[serde(deserialize_with = "lenient::name")]
    pub key: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub active: bool,
    #[serde(default, rename = "Filter", deserialize_with = "lenient::list")]
    pub filters: Vec<LibraryFilter>,
    #[serde(default, rename = "Sort", deserialize_with = "lenient::list")]
    pub sorts: Vec<LibrarySort>,
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LibraryFilter {
    /// Query parameter this filter sets, such as `genre`.
    #[serde(deserialize_with = "lenient::name")]
    pub filter: String,
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    pub filter_type: String,
    /// Where the filter's values are listed. A switch has none.
    #[serde(default, deserialize_with = "lenient::text_or_empty")]
    pub key: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LibrarySort {
    #[serde(deserialize_with = "lenient::name")]
    pub key: String,
    #[serde(deserialize_with = "lenient::name")]
    pub title: String,
    #[serde(default, deserialize_with = "lenient::word_or_default")]
    pub default_direction: Direction,
    #[serde(default, deserialize_with = "lenient::flag")]
    pub active: bool,
    #[serde(default, deserialize_with = "lenient::word")]
    pub active_direction: Option<Direction>,
}

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum Direction {
    #[default]
    Asc,
    Desc,
}

impl Direction {
    #[must_use]
    pub const fn flipped(self) -> Self {
        match self {
            Self::Asc => Self::Desc,
            Self::Desc => Self::Asc,
        }
    }

    const fn as_str(self) -> &'static str {
        match self {
            Self::Asc => "asc",
            Self::Desc => "desc",
        }
    }
}

impl LibraryMeta {
    /// Types with a grid of their own, in the server's order.
    pub fn grids(&self) -> impl Iterator<Item = (&LibraryType, u32)> {
        self.types
            .iter()
            .filter_map(|entry| Some((entry, entry.number()?)))
    }

    #[must_use]
    pub fn grid(&self, number: u32) -> Option<&LibraryType> {
        self.grids()
            .find_map(|(entry, n)| (n == number).then_some(entry))
    }

    /// Where a library opens: its active type, sorted by title unless the server says otherwise.
    #[must_use]
    pub fn default_query(&self) -> Option<LibraryQuery> {
        let (entry, number) = self
            .grids()
            .find(|(entry, _)| entry.active)
            .or_else(|| self.grids().next())?;
        Some(LibraryQuery::new(number, Some(entry)))
    }
}

impl LibraryType {
    /// Plex's numeric item type, from this type's own key.
    #[must_use]
    pub fn number(&self) -> Option<u32> {
        let (_, query) = self.key.split_once('?')?;
        query
            .split('&')
            .find_map(|pair| pair.strip_prefix("type="))?
            .parse()
            .ok()
    }

    /// On or off filters such as Unwatched, which sit beside All at the top of the menu.
    pub fn switches(&self) -> impl Iterator<Item = &LibraryFilter> {
        self.filters.iter().filter(|f| f.is_switch())
    }

    /// Filters that open a list of values, such as Genre.
    pub fn lists(&self) -> impl Iterator<Item = &LibraryFilter> {
        let lists = |f: &&LibraryFilter| !f.is_switch() && !f.key.is_empty();
        self.filters.iter().filter(lists)
    }
}

impl LibraryFilter {
    #[must_use]
    pub fn is_switch(&self) -> bool {
        self.filter_type == "boolean"
    }
}

/// What a library's grid shows.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LibraryQuery {
    number: u32,
    sort: String,
    direction: Direction,
    filters: BTreeMap<String, String>,
}

impl LibraryQuery {
    #[must_use]
    pub fn new(number: u32, entry: Option<&LibraryType>) -> Self {
        let sorts = entry.map_or(&[][..], |entry| &entry.sorts);
        let sort = sorts
            .iter()
            .find(|sort| sort.active)
            .or_else(|| sorts.iter().find(|sort| sort.key == TITLE_SORT))
            .or_else(|| sorts.first());
        Self {
            number,
            sort: sort.map_or_else(|| TITLE_SORT.into(), |sort| sort.key.clone()),
            direction: sort.map_or(Direction::Asc, |sort| {
                sort.active_direction.unwrap_or(sort.default_direction)
            }),
            filters: BTreeMap::new(),
        }
    }

    #[must_use]
    pub const fn number(&self) -> u32 {
        self.number
    }

    #[must_use]
    pub const fn direction(&self) -> Direction {
        self.direction
    }

    #[must_use]
    pub fn sorts_by(&self, sort: &LibrarySort) -> bool {
        self.sort == sort.key
    }

    #[must_use]
    pub fn is_filtered(&self) -> bool {
        !self.filters.is_empty()
    }

    #[must_use]
    pub fn value(&self, filter: &str) -> Option<&str> {
        self.filters.get(filter).map(String::as_str)
    }

    /// Sorts by `sort`. Choosing the sort already in use flips its direction.
    pub fn choose_sort(&mut self, sort: &LibrarySort) {
        self.direction = if self.sorts_by(sort) {
            self.direction.flipped()
        } else {
            sort.default_direction
        };
        self.sort.clone_from(&sort.key);
    }

    /// Filters by `value`, or drops the filter when that is already its value.
    pub fn toggle_filter(&mut self, filter: &str, value: &str) {
        if self.value(filter) == Some(value) {
            self.filters.remove(filter);
        } else {
            self.filters.insert(filter.into(), value.into());
        }
    }

    pub fn clear_filters(&mut self) {
        self.filters.clear();
    }

    /// Replaces the filters with those in a category's key, `/library/sections/1/all?genre=3`.
    /// Plex controls such as `sort` or `X-Plex-Container-Size` are not filters.
    pub fn filter_by_category(&mut self, pairs: impl IntoIterator<Item = (String, String)>) {
        self.filters = pairs
            .into_iter()
            .filter(|(name, value)| {
                !value.is_empty()
                    && !matches!(name.as_str(), "type" | "sort")
                    && !name.starts_with("X-Plex-")
            })
            .collect();
    }

    /// Query pairs for `/library/sections/:id/all`, before paging.
    #[must_use]
    pub fn pairs(&self) -> Vec<(String, String)> {
        let sort = format!("{}:{}", self.sort, self.direction.as_str());
        [
            ("type".to_owned(), self.number.to_string()),
            ("sort".to_owned(), sort),
        ]
        .into_iter()
        .chain(self.filters.clone())
        .collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    type TestResult = Result<(), Box<dyn std::error::Error>>;
    use serde_json::json;

    fn shows() -> LibraryMeta {
        serde_json::from_value(json!({"Type": [
            {"key": "/library/sections/2/folder", "title": "Folders"},
            {"key": "/library/sections/2/all?type=2", "title": "TV Shows", "active": true,
             "Filter": [
                {"filter": "genre", "filterType": "string", "title": "Genre",
                 "key": "/library/sections/2/genre?type=2"},
                {"filter": "unwatchedLeaves", "filterType": "boolean", "title": "Unwatched"}],
             "Sort": [
                {"key": "addedAt", "title": "Date Added", "defaultDirection": "desc"},
                {"key": "titleSort", "title": "Title", "defaultDirection": "asc"}]},
            {"key": "/library/sections/2/all?type=4", "title": "Episodes"}
        ]}))
        .unwrap_or_default()
    }

    fn pairs(query: &LibraryQuery) -> String {
        let pairs = query.pairs();
        let pairs: Vec<_> = pairs.iter().map(|(k, v)| format!("{k}={v}")).collect();
        pairs.join("&")
    }

    #[test]
    fn a_library_opens_on_its_active_grid_by_title() -> TestResult {
        let meta = shows();
        let grids: Vec<_> = meta.grids().map(|(entry, n)| (&*entry.title, n)).collect();
        assert_eq!(grids, [("TV Shows", 2), ("Episodes", 4)]);
        let query = meta.default_query().ok_or("no grid")?;
        assert_eq!(pairs(&query), "type=2&sort=titleSort:asc");
        assert!(LibraryMeta::default().default_query().is_none());
        assert_eq!(
            pairs(&LibraryQuery::new(4, meta.grid(4))),
            "type=4&sort=titleSort:asc"
        );
        Ok(())
    }

    #[test]
    fn the_servers_active_sort_wins_over_title() -> TestResult {
        let mut meta = shows();
        meta.types[1].sorts[0].active = true;
        meta.types[1].sorts[0].active_direction = Some(Direction::Asc);
        let query = meta.default_query().ok_or("no grid")?;
        assert_eq!(pairs(&query), "type=2&sort=addedAt:asc");
        Ok(())
    }

    #[test]
    fn choosing_the_active_sort_flips_it() -> TestResult {
        let meta = shows();
        let entry = meta.grid(2).ok_or("no shows")?;
        let mut query = meta.default_query().ok_or("no grid")?;
        let (added, title) = (&entry.sorts[0], &entry.sorts[1]);
        query.choose_sort(title);
        assert_eq!(pairs(&query), "type=2&sort=titleSort:desc");
        query.choose_sort(added);
        assert_eq!(pairs(&query), "type=2&sort=addedAt:desc");
        query.choose_sort(added);
        assert_eq!(query.direction(), Direction::Asc);
        assert!(query.sorts_by(added) && !query.sorts_by(title));
        Ok(())
    }

    #[test]
    fn filters_toggle_and_combine() -> TestResult {
        let meta = shows();
        let entry = meta.grid(2).ok_or("no shows")?;
        assert_eq!(entry.switches().count(), 1);
        assert_eq!(entry.lists().next().ok_or("no lists")?.title, "Genre");
        let mut query = meta.default_query().ok_or("no grid")?;
        query.toggle_filter("genre", "3");
        query.toggle_filter("unwatchedLeaves", "1");
        assert!(query.is_filtered());
        assert_eq!(
            pairs(&query),
            "type=2&sort=titleSort:asc&genre=3&unwatchedLeaves=1"
        );
        query.toggle_filter("genre", "5");
        assert_eq!(query.value("genre"), Some("5"));
        query.toggle_filter("genre", "5");
        assert_eq!(query.value("genre"), None);
        query.clear_filters();
        assert!(!query.is_filtered());
        Ok(())
    }

    #[test]
    fn a_category_cannot_override_plex_controls() -> TestResult {
        let mut query = shows().default_query().ok_or("no grid")?;
        query.toggle_filter("year", "2024");
        let key = [
            ("genre", "3"),
            ("type", "9"),
            ("sort", "random"),
            ("X-Plex-Container-Size", "0"),
            ("studio", ""),
        ];
        query.filter_by_category(key.map(|(k, v)| (k.to_owned(), v.to_owned())));
        assert_eq!(pairs(&query), "type=2&sort=titleSort:asc&genre=3");
        Ok(())
    }
}
