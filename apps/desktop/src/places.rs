//! Where the viewer was in titles whose server could not be told, until it is known to have it.
use crate::{
    downloads::{self, DownloadError, Scope},
    metadata::Metadata,
    net::{Error, Result, Session},
};
use serde::{Deserialize, Serialize};
use std::{
    collections::HashMap,
    fs, io,
    path::{Path, PathBuf},
    sync::{
        Arc, Mutex, MutexGuard, PoisonError,
        atomic::{AtomicBool, Ordering},
    },
};

/// How much two reports of one place can differ, and how much the clocks of two machines. The web app
/// has the same.
const SAME_PLACE_MS: u64 = 1_000;
const CLOCKS_MS: u64 = 60_000;

/// The last that the server is known to have had of the viewer's own.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Known {
    pub offset_ms: u64,
    pub view_count: u64,
}

impl From<&Metadata> for Known {
    fn from(item: &Metadata) -> Self {
        Self {
            offset_ms: item.view_offset.unwrap_or_default(),
            view_count: item.view_count.unwrap_or_default(),
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq, Serialize, Deserialize)]
pub struct Place {
    pub key: String,
    pub offset_ms: u64,
    pub duration_ms: u64,
    /// Whether that is far enough for Plex to count a view.
    pub watched: bool,
    /// When the viewer was there, by this computer's clock.
    pub at_ms: u64,
    pub known: Option<Known>,
}

#[derive(Debug, PartialEq, Eq)]
enum Verdict {
    Send,
    /// The server has this place already.
    Arrived,
    /// The title was watched or marked elsewhere since.
    Newer,
}

impl Place {
    /// What to do about this place, now that the server says what it has of the title.
    fn verdict(&self, now: &Metadata) -> Verdict {
        let near = |a: u64, b: u64| a.abs_diff(b) <= SAME_PLACE_MS;
        let there = Known::from(now);
        let has_it = if self.watched {
            let known = self.known.map(|known| known.view_count);
            known.is_some_and(|views| there.view_count > views)
        } else {
            there.offset_ms > 0 && near(there.offset_ms, self.offset_ms)
        };
        if has_it {
            return Verdict::Arrived;
        }
        let known = self.known.unwrap_or(Known {
            offset_ms: 0,
            view_count: 0,
        });
        if there.view_count == known.view_count && near(there.offset_ms, known.offset_ms) {
            return Verdict::Send;
        }
        // Without a time, or with one that is as good as the same, what the server has counts as the
        // newer one: a place lost is better than one overwritten.
        match now.last_viewed_at {
            Some(at) if at.saturating_mul(1000) + CLOCKS_MS < self.at_ms => Verdict::Send,
            _ => Verdict::Newer,
        }
    }

    #[cfg(test)]
    pub(crate) fn is_news_to(&self, now: &Metadata) -> bool {
        self.verdict(now) == Verdict::Send
    }

    /// Tells the server, unless it has this place already or something newer. Answers what it has of
    /// the title now, if that is still there.
    pub(crate) fn settle(&self, session: &Session) -> Result<Option<Known>> {
        let now = match session.title_there(&self.key) {
            Err(Error::Status(_, 404) | Error::Media) => return Ok(None),
            now => now?,
        };
        let there = Known::from(&now);
        if self.verdict(&now) != Verdict::Send {
            return Ok(Some(there));
        }
        // One request: a mark is one view, and a report from the end could count another.
        if self.watched {
            session.scrobble(&self.key)?;
            Ok(Some(Known {
                offset_ms: 0,
                view_count: there.view_count + 1,
            }))
        } else {
            session.timeline(&self.key, "stopped", self.offset_ms, self.duration_ms)?;
            Ok(Some(Known {
                offset_ms: self.offset_ms,
                ..there
            }))
        }
    }

    /// `item` as it will be once the server has been told.
    fn onto(&self, item: &mut Metadata) {
        if self.watched {
            item.view_offset = None;
            let before = self.known.map_or(0, |known| known.view_count);
            item.view_count = Some(before + 1);
        } else {
            item.view_offset = Some(self.offset_ms);
        }
    }

    fn file(&self, dir: &Path) -> PathBuf {
        dir.join(format!("{}.json", downloads::identifier(&[&self.key])))
    }
}

/// The unsent places of one profile on one server.
#[derive(Default)]
pub(crate) struct Places {
    /// Nothing is written without it, as in tests and snapshots.
    dir: Option<PathBuf>,
    held: Mutex<HashMap<String, Place>>,
    /// Whether their sign-in is over. What a player that closes then has to say is not kept.
    is_over: AtomicBool,
}

impl Places {
    fn open(dir: Option<PathBuf>) -> Self {
        let mut held = HashMap::new();
        let files = dir.as_ref().and_then(|dir| fs::read_dir(dir).ok());
        for file in files.into_iter().flatten().flatten() {
            let place = fs::read(file.path())
                .ok()
                .and_then(|text| serde_json::from_slice::<Place>(&text).ok());
            if let Some(place) = place {
                held.insert(place.key.clone(), place);
            }
        }
        Self {
            dir,
            held: Mutex::new(held),
            is_over: AtomicBool::new(false),
        }
    }

    fn held(&self) -> MutexGuard<'_, HashMap<String, Place>> {
        self.held.lock().unwrap_or_else(PoisonError::into_inner)
    }

    pub(crate) fn get(&self, key: &str) -> Option<Place> {
        self.held().get(key).cloned()
    }

    pub(crate) fn all(&self) -> Vec<Place> {
        self.held().values().cloned().collect()
    }

    pub(crate) fn is_empty(&self) -> bool {
        self.held().is_empty()
    }

    /// Keeps `place` in place of an older one of its title, also over an exit of the app.
    pub(crate) fn keep(&self, place: Place) -> downloads::LocalResult<()> {
        let mut held = self.held();
        if self.is_over.load(Ordering::Acquire) {
            return Ok(());
        }
        let written = self.dir.as_ref().map_or(Ok(()), |dir| {
            downloads::private_dir(dir)?;
            downloads::write_json(&place.file(dir), &place)
        });
        held.insert(place.key.clone(), place);
        written
    }

    /// Lets go of the place in a title, unless the viewer has gone on since `at_ms`.
    pub(crate) fn forget(&self, key: &str, at_ms: u64) -> downloads::LocalResult<()> {
        let mut held = self.held();
        let Some(place) = held.get(key).filter(|place| place.at_ms <= at_ms) else {
            return Ok(());
        };
        let removed = self
            .dir
            .as_ref()
            .map(|dir| fs::remove_file(place.file(dir)));
        held.remove(key);
        match removed {
            Some(Err(e)) if e.kind() != io::ErrorKind::NotFound => Err(DownloadError::from(e)),
            _ => Ok(()),
        }
    }

    /// Lets go of all of them, and keeps none from now on.
    fn end(&self) {
        let mut held = self.held();
        self.is_over.store(true, Ordering::Release);
        held.clear();
    }

    pub(crate) fn onto(&self, item: &mut Metadata) {
        if let Some(place) = self.held().get(&item.rating_key) {
            place.onto(item);
        }
    }
}

type Opened = (Scope, Arc<Places>);

/// Every [`Places`] that was opened, so all copies of a session share them.
#[derive(Clone, Default)]
pub(crate) struct Shelf(Arc<Mutex<Vec<Opened>>>);

impl Shelf {
    pub(crate) fn of(&self, scope: &Scope, is_kept: bool) -> Arc<Places> {
        let mut shelf = self.0.lock().unwrap_or_else(PoisonError::into_inner);
        if let Some((_, places)) = shelf.iter().find(|(known, _)| known == scope) {
            return places.clone();
        }
        let dir = is_kept.then(|| scope.places_dir().ok()).flatten();
        let places = Arc::new(Places::open(dir));
        shelf.push((scope.clone(), places.clone()));
        places
    }

    /// Removes the places of every profile, also from `dir`, which holds those of their sign-in.
    pub(crate) fn forget(&self, dir: Option<&Path>) -> downloads::LocalResult<()> {
        let mut shelf = self.0.lock().unwrap_or_else(PoisonError::into_inner);
        for (_, places) in shelf.drain(..) {
            places.end();
        }
        match dir.map(fs::remove_dir_all) {
            Some(Err(e)) if e.kind() != io::ErrorKind::NotFound => Err(e.into()),
            _ => Ok(()),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{live::tests::TestResult, metadata::Kind};

    fn place(offset_ms: u64, at_ms: u64) -> Place {
        Place {
            key: "101".into(),
            offset_ms,
            duration_ms: 120_000,
            watched: false,
            at_ms,
            known: Some(Known {
                offset_ms: 30_000,
                view_count: 0,
            }),
        }
    }

    fn there(offset: u64, views: u64, viewed_at: Option<u64>) -> Metadata {
        let mut item = Metadata::named(Kind::Movie, "101", "Heat");
        item.view_offset = (offset > 0).then_some(offset);
        item.view_count = Some(views);
        item.last_viewed_at = viewed_at;
        item
    }

    #[test]
    fn an_old_place_never_overwrites_a_newer_one() {
        let ours = place(60_000, 1_000_000_000);
        for (now, verdict) in [
            // As it was left. The clock of the server can say anything.
            (there(30_000, 0, Some(9_000_000)), Verdict::Send),
            // The last report did arrive.
            (there(60_400, 0, Some(1_000_000)), Verdict::Arrived),
            // Watched further on another device meanwhile, or marked there.
            (there(90_000, 0, Some(1_000_900)), Verdict::Newer),
            (there(0, 1, Some(1_000_900)), Verdict::Newer),
            // At as good as the same time, or at one nobody knows.
            (there(90_000, 0, Some(999_990)), Verdict::Newer),
            (there(90_000, 0, None), Verdict::Newer),
            // Watched elsewhere, and after that here.
            (there(45_000, 0, Some(900_000)), Verdict::Send),
        ] {
            assert_eq!(ours.verdict(&now), verdict, "{:?}", Known::from(&now));
        }
        let end = Place {
            watched: true,
            ..place(119_000, 1_000_000_000)
        };
        assert_eq!(end.verdict(&there(30_000, 0, Some(1))), Verdict::Send);
        // One viewing is one view.
        assert_eq!(end.verdict(&there(0, 1, Some(1_000_000))), Verdict::Arrived);
    }

    #[test]
    fn signing_out_removes_them_for_good() -> TestResult {
        let root = tempfile::tempdir()?;
        let dir = root.path().join("anna");
        let places = Arc::new(Places::open(Some(dir.clone())));
        places.keep(place(50_000, 1))?;
        let shelf = Shelf::default();
        let scope = serde_json::from_value(serde_json::json!({
            "profile": "anna", "server": "den", "origin": "plex.tv"
        }))?;
        shelf
            .0
            .lock()
            .map_err(|_| "shelf")?
            .push((scope, places.clone()));
        shelf.forget(Some(root.path()))?;
        assert!(places.is_empty() && !root.path().exists());
        // The player closes after that.
        places.keep(place(60_000, 2))?;
        assert!(places.is_empty() && !dir.exists());
        // Nothing to remove is no failure.
        shelf.forget(Some(root.path()))?;
        Ok(())
    }

    #[test]
    fn places_outlive_the_app_until_the_server_has_them() -> TestResult {
        let root = tempfile::tempdir()?;
        let dir = root.path().join("places");
        let places = Places::open(Some(dir.clone()));
        places.keep(place(50_000, 1))?;
        places.keep(place(60_000, 2))?;
        fs::write(dir.join("damaged.json"), "{")?;
        let next = Places::open(Some(dir.clone()));
        assert_eq!(next.all(), [place(60_000, 2)]);
        // It arrived, but the viewer has gone on since.
        next.keep(place(70_000, 4))?;
        next.forget("101", 3)?;
        assert!(next.get("101").is_some());
        next.forget("101", 4)?;
        assert!(Places::open(Some(dir)).is_empty());
        Ok(())
    }
}
