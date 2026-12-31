//! Reading the library off the worker's thread: lists, grids, search and artwork.
use super::{ListSource, Look, Notify, Update, Worker};
use crate::{
    artwork::ArtRequest,
    catalog::Page,
    net::{Error, PinnedSource, Result, Session},
};
use mpx_core_rs::LibraryQuery;
use std::{
    sync::{Arc, Mutex, Weak},
    thread,
    time::{Duration, Instant},
};

/// Servers without a feature answer 403 or 404 for it, which means there is nothing to list.
pub(super) fn or_empty<T>(result: Result<Vec<T>>) -> Result<Vec<T>> {
    match result {
        Err(Error::Status(_, 403 | 404)) => Ok(vec![]),
        result => result,
    }
}

/// Every page of a list that was kept, as one, up to the first that is missing.
fn all_kept(read: impl Fn(usize) -> Result<Page>) -> Option<Page> {
    let mut all = read(0).ok()?;
    while all.sent < all.total {
        match read(all.sent) {
            Ok(page) if page.sent > 0 => all = joined(all, page),
            _ => break,
        }
    }
    Some(all)
}

fn joined(mut all: Page, next: Page) -> Page {
    all.items.extend(next.items);
    all.sent += next.sent;
    all.total = next.total;
    all
}

/// How long it may take at most to tell a lost request from a server that is gone.
const VERDICT: Duration = Duration::from_secs(4);
/// How often to look whether that is known.
const LOOK: Duration = Duration::from_millis(50);

/// Reads once more what one lost request was to bring, if the server turns out to be there.
pub(super) fn patiently<T>(session: &Session, read: impl Fn(&Session) -> Result<T>) -> Result<T> {
    let was_gone = session.is_on_disk() || session.pulse().is_gone();
    match read(session) {
        Err(error) if error.is_lost() && !was_gone => {
            let asked = Instant::now();
            let pulse = session.pulse();
            while pulse.is_lost() && !pulse.is_gone() && asked.elapsed() < VERDICT {
                thread::sleep(LOOK);
            }
            if pulse.is_lost() {
                // The notice about the server comes first.
                thread::sleep(LOOK);
                Err(error)
            } else {
                read(session)
            }
        }
        answer => answer,
    }
}

/// How long typing must pause before a search is sent.
const SEARCH_DELAY: Duration = Duration::from_millis(300);

impl Worker {
    /// Runs one request off the worker, so a slow server never holds up playback or SyncPlay.
    /// Its answer is dropped if the view that asked has moved on.
    pub(super) fn ask(
        &self,
        request: Weak<()>,
        ask: impl FnOnce(&Session, Weak<()>) -> Update + Send + 'static,
    ) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            if request.strong_count() > 0 {
                send(ask(&session, request));
            }
        });
    }

    /// Reads something for a view, off the worker. What was kept of it comes first, if nothing of it
    /// shows yet. It stays when the server does not answer.
    pub(super) fn read<T: 'static>(
        &self,
        request: Weak<()>,
        look: Look,
        read: impl Fn(&Session) -> Result<T> + Send + 'static,
        wrap: impl Fn(Weak<()>, Result<T>) -> Update + Send + 'static,
    ) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            let kept = session.as_kept().filter(|_| look == Look::First);
            let kept = kept.and_then(|kept| read(&kept).ok());
            let is_shown = kept.is_some();
            if let Some(kept) = kept {
                send(wrap(request.clone(), Ok(kept)));
            }
            if request.strong_count() == 0 {
                return;
            }
            match patiently(&session, read) {
                Err(error) if is_shown && error.is_lost() => {}
                answer => send(wrap(request, answer)),
            }
        });
    }

    /// Reads a list page by page until it ends, fails, or nobody is looking at it. The `held` titles
    /// that show already stay until there are as many to take their place.
    fn page_through(
        send: &Notify,
        request: &Weak<()>,
        (session, mut held): (&Session, usize),
        wrap: fn(Weak<()>, Result<Page>) -> Update,
        read: impl Fn(&Session, usize) -> Result<Page>,
    ) {
        let kept = session.as_kept().filter(|_| held == 0);
        let kept = kept.and_then(|kept| all_kept(|start| read(&kept, start)));
        let is_kept = kept.is_some();
        if let Some(kept) = kept {
            held = kept.sent;
            send(wrap(request.clone(), Ok(kept)));
        }
        let mut start = 0;
        let mut gathered: Option<Page> = None;
        while request.strong_count() > 0 {
            let page = match patiently(session, |session| read(session, start)) {
                Ok(page) => page,
                Err(error) if is_kept && error.is_lost() => break,
                Err(error) => {
                    send(wrap(request.clone(), Err(error)));
                    break;
                }
            };
            start += page.sent;
            let more = page.sent > 0 && start < page.total;
            let page = match gathered.take() {
                Some(all) => joined(all, page),
                None => page,
            };
            if start >= held || !more {
                send(wrap(request.clone(), Ok(page)));
            } else {
                gathered = Some(page);
            }
            if !more {
                break;
            }
        }
    }

    pub(super) fn list(&self, request: Weak<()>, source: ListSource, held: usize) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            let path = match source {
                ListSource::Path(path) => path,
                ListSource::Collection(key) => format!("/library/collections/{key}/children"),
                ListSource::Playlist(key) => format!("/playlists/{key}/items"),
            };
            let from = (&session, held);
            Self::page_through(&send, &request, from, Update::List, |session, start| {
                session.list(&path, start)
            });
        });
    }

    pub(super) fn grid(
        &self,
        request: Weak<()>,
        source: Arc<PinnedSource>,
        query: Option<LibraryQuery>,
        held: usize,
    ) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            let section = &source.directory_id;
            let query = match query {
                Some(query) => query,
                None => {
                    let kept = session.as_kept().filter(|_| held == 0);
                    let kept = kept.and_then(|kept| kept.library_meta(section).ok());
                    let meta = match (kept, patiently(&session, |s| s.library_meta(section))) {
                        // What the library offers hardly ever changes.
                        (Some(kept), Err(error)) if error.is_lost() => kept,
                        (None, Err(error)) if error.is_lost() => {
                            return send(Update::Grid(request, Err(error)));
                        }
                        // A server without `Meta` still lists its titles by name.
                        (_, meta) => meta.unwrap_or_default(),
                    };
                    let query = meta.default_query().unwrap_or_else(|| {
                        let number = crate::catalog::item_type(&source).unwrap_or(1);
                        LibraryQuery::new(number, None)
                    });
                    send(Update::Meta(request.clone(), meta));
                    query
                }
            };
            let from = (&session, held);
            Self::page_through(&send, &request, from, Update::Grid, |session, start| {
                session.library_page(section, &query, start)
            });
        });
    }

    /// Asks every connected server at once. Each answers in its own time, and one that fails does
    /// not hide the others.
    pub(super) fn search(&self, request: Weak<()>, query: String) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            thread::sleep(SEARCH_DELAY);
            if request.strong_count() == 0 {
                return;
            }
            thread::scope(|scope| {
                for (index, server) in session.servers.iter().enumerate() {
                    let (session, send, request, query) = (&session, &send, &request, &query);
                    scope.spawn(move || {
                        let found = session.switched(index).and_then(|s| s.search(query));
                        let machine = server.endpoint.machine_identifier.clone();
                        send(Update::Found(request.clone(), machine, found));
                    });
                }
            });
            send(Update::SearchDone(request));
        });
    }

    /// Loads images off the worker, a few at a time, until the server they are for is left. Each is
    /// shown as it arrives, so a slow one holds up no other.
    pub(super) fn fetch_artwork(&self, request: Weak<()>, wanted: Vec<ArtRequest>) {
        let lanes = crate::net::PARALLEL_REQUESTS.min(wanted.len());
        let wanted = Arc::new(Mutex::new(wanted.into_iter()));
        for _ in 0..lanes {
            let (session, send) = (self.session.clone(), self.send.clone());
            let (request, wanted) = (request.clone(), wanted.clone());
            thread::spawn(move || {
                while request.strong_count() > 0 {
                    let Some(image) = wanted.lock().ok().and_then(|mut left| left.next()) else {
                        break;
                    };
                    let art = crate::artwork::fetch(&session, &[image]);
                    send(Update::Artwork(request.clone(), art));
                }
            });
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        artwork::ArtworkCache,
        live::tests::{TestResult, with_fixture},
    };
    use mpx_protocol::MediaKind;

    #[test]
    fn a_page_waits_until_the_server_is_known_to_be_gone() -> TestResult {
        use std::sync::atomic::{AtomicBool, Ordering};
        let is_starting = Arc::new(AtomicBool::new(false));
        let starts = is_starting.clone();
        let origin = crate::live::tests::plex(move |_, _| {
            let starts = starts.load(Ordering::Acquire);
            starts.then(|| (503, serde_json::json!({})))
        })?;
        let session = crate::net::Client::new(Some(&origin))?.connect_with_token("account")?;
        is_starting.store(true, Ordering::Release);

        // Looking for it can take longer than usual.
        let looking = session.clone();
        let verdict = thread::spawn(move || {
            thread::sleep(Duration::from_millis(1_900));
            looking.pulse().found(false);
        });
        assert!(patiently(&session, Session::home_hubs).is_err());
        assert!(verdict.is_finished());
        Ok(())
    }

    #[test]
    fn a_stuck_image_holds_up_no_other() -> TestResult {
        use std::io::{BufRead, BufReader, Write};
        with_fixture(|worker, fixture| {
            // Answers every image but the first one asked for, which stays open until the end.
            let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
            worker.session.endpoint.connection.uri = format!("http://{}", listener.local_addr()?);
            let mut png = std::io::Cursor::new(vec![]);
            image::DynamicImage::new_rgb8(2, 3).write_to(&mut png, image::ImageFormat::Png)?;
            let server = thread::spawn(move || -> std::io::Result<()> {
                let mut stuck = vec![];
                for _ in 0..9 {
                    let (mut stream, _) = listener.accept()?;
                    let mut lines = BufReader::new(stream.try_clone()?).lines();
                    let request = lines.next().transpose()?.unwrap_or_default();
                    while lines
                        .next()
                        .transpose()?
                        .is_some_and(|line| !line.is_empty())
                    {}
                    if request.contains("stuck") {
                        stuck.push(stream);
                        continue;
                    }
                    let body = png.get_ref();
                    write!(
                        stream,
                        "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                        body.len()
                    )?;
                    stream.write_all(body)?;
                }
                Ok(())
            });
            let image = |key: String| ArtRequest {
                path: format!("/{key}"),
                key,
                kind: MediaKind::Movie,
                slot: crate::artwork::ArtSlot::Tile,
                source: crate::artwork::ArtSource::Server,
            };
            let mut wanted = vec![image("stuck".into())];
            wanted.extend((0..8).map(|i| image(format!("poster-{i}"))));
            let request = Arc::new(());
            worker.fetch_artwork(Arc::downgrade(&request), wanted);
            // The server hangs up on the stuck one only after it has answered all the others.
            server.join().map_err(|_| "image server")??;
            let shown = ArtworkCache::default();
            let arrived = |i: i32| {
                let poster = shown.loaded(&format!("poster-{i}"), crate::artwork::ArtSlot::Tile);
                poster.is_some()
            };
            // The stuck one ends as an update without an image, in no particular place.
            while !(0..8).all(arrived) {
                if let Update::Artwork(_, art) =
                    fixture.updates.recv_timeout(Duration::from_secs(5))?
                {
                    shown.extend(art);
                }
            }
            Ok(())
        })
    }

    /// Every file below `dir`, with what is in it.
    fn files(dir: &std::path::Path) -> std::io::Result<Vec<Vec<u8>>> {
        let mut found = vec![];
        for entry in std::fs::read_dir(dir)? {
            let entry = entry?;
            if entry.file_type()?.is_dir() {
                found.extend(files(&entry.path())?);
            } else {
                found.push(std::fs::read(entry.path())?);
            }
        }
        Ok(found)
    }

    #[test]
    fn a_library_opens_as_it_was_while_nobody_answers() -> TestResult {
        use crate::{
            downloads::{Login, Scope},
            live::{Command, Look, SectionContent, Worker, tests::plex},
            net::Client,
        };
        use std::sync::atomic::{AtomicBool, Ordering};
        const TOKEN: &str = "account-token-of-anna";
        let dir = tempfile::tempdir()?;
        let is_off = Arc::new(AtomicBool::new(false));
        let off = is_off.clone();
        let origin = plex(move |_, path| {
            let item = |key: &str, title: &str| {
                serde_json::json!({"ratingKey": key, "type": "movie", "title": title,
                    "thumb": format!("/library/metadata/{key}/thumb/1?X-Plex-Token={TOKEN}")})
            };
            let list = |items: Vec<serde_json::Value>| serde_json::json!({"MediaContainer": {"totalSize": items.len(), "Metadata": items}});
            if off.load(Ordering::Acquire) {
                return Some((503, serde_json::json!({})));
            }
            let answer = match path {
                "/library/sections" => serde_json::json!({"MediaContainer": {"Directory": [
                    {"key": "1", "type": "movie", "title": "Films"}]}}),
                "/library/metadata/7" => list(vec![item("7", "Heat")]),
                "/library/sections/1/all" => list(vec![item("7", "Heat"), item("8", "Ronin")]),
                _ => return None,
            };
            Some((200, answer))
        })?;
        let client = Client::new(Some(&origin))?.with_cache_in(dir.path());
        let session = client.connect_with_token(TOKEN)?;
        session.remember_downloads()?;
        session.launch_catalog()?;
        session.item_page("7")?;
        let query = LibraryQuery::new(1, None);
        session.library_page("1", &query, 0)?;
        let written = files(dir.path())?;
        assert!(!written.is_empty());
        for file in &written {
            let text = String::from_utf8_lossy(file).to_lowercase();
            assert!(!text.contains(TOKEN) && !text.contains("token"), "{text}");
        }

        is_off.store(true, Ordering::Release);
        let login = |scope| Login {
            scope,
            server_name: None,
            user_name: None,
        };
        let kept = client.open_kept(TOKEN, &login(Scope::new(&session)));
        let kept = kept.ok_or("nothing was kept")?;
        let catalog = kept.launch_catalog()?;
        assert_eq!(catalog.shelves[0].title, "Films");
        assert_eq!(kept.user.name(), "Viewer");
        assert_eq!(kept.item_page("7")?.item.title, "Heat");
        assert!(kept.item_page("8").is_err_and(|error| error.is_lost()));
        // It asks nobody, and tells nobody anything. Nor is it taken for what the server has now.
        assert!(kept.title_there("7").is_err_and(|error| error.is_lost()));
        assert!(kept.timeline("7", "stopped", 1, 2).is_err());

        // A page of it comes from there, and nothing else is said while the server is away.
        let (notify, updates) = std::sync::mpsc::channel();
        let send: Notify = Arc::new(move |update| {
            let _ = notify.send(update);
        });
        let source = catalog.sections.get("1").ok_or("no library")?.clone();
        let mut worker = Worker::new(session.clone(), catalog, send, false);
        let request = Arc::new(());

        // That nothing was kept of a library says nothing about the server, which is asked next.
        is_off.store(false, Ordering::Release);
        let (section, asked) = (source.clone(), Arc::downgrade(&request));
        worker.handle(Command::Section(
            section,
            MediaKind::Movie,
            asked,
            Look::First,
        ))?;
        for _ in 0..4 {
            let update = updates.recv_timeout(Duration::from_secs(5))?;
            assert!(
                matches!(
                    &update,
                    Update::Section(
                        _,
                        SectionContent::Hubs(Ok(_))
                            | SectionContent::Collections(Ok(_))
                            | SectionContent::Playlists(Ok(_))
                            | SectionContent::Categories(Ok(_))
                    )
                ),
                "a failure before the server was asked"
            );
        }
        is_off.store(true, Ordering::Release);
        worker.session.pulse().found(false);
        worker.grid(Arc::downgrade(&request), source, Some(query), 0);
        let wait = Duration::from_secs(5);
        let Update::Grid(_, Ok(page)) = updates.recv_timeout(wait)? else {
            return Err("no grid".into());
        };
        assert_eq!((page.start, page.items.len()), (0, 2));
        worker.read(
            Arc::downgrade(&request),
            Look::First,
            |session| session.item_page("7").map(Box::new),
            |request, page| Update::Item(request, "7".into(), page),
        );
        assert!(matches!(
            updates.recv_timeout(wait)?,
            Update::Item(_, _, Ok(_))
        ));
        assert!(updates.recv_timeout(Duration::from_millis(500)).is_err());

        // Signing out leaves nothing of it.
        client.forget()?;
        session.remember_downloads()?;
        assert!(files(dir.path())?.is_empty());
        let scope = Scope::new(&session);
        assert!(client.open_kept(TOKEN, &login(scope)).is_none());
        Ok(())
    }

    #[test]
    fn a_long_list_makes_way_only_for_as_many_titles() {
        use crate::{live::tests::plex, metadata::Kind};
        let read = |_: &Session, start: usize| {
            let titles = (start..start + 2).map(|i| i.to_string());
            Ok(Page {
                start,
                items: titles
                    .map(|key| crate::metadata::Metadata::named(Kind::Movie, &key, &key))
                    .collect(),
                sent: 2,
                total: 8,
            })
        };
        let session = plex(|_, _| None).ok().and_then(|origin| {
            let client = crate::net::Client::new(Some(&origin)).ok()?;
            client.connect_with_token("account").ok()
        });
        let Some(session) = session else {
            panic!("no session");
        };
        for (held, pages) in [(0, vec![2, 2, 2, 2]), (5, vec![6, 2]), (90, vec![8])] {
            let (notify, updates) = std::sync::mpsc::channel();
            let send: Notify = Arc::new(move |update| {
                let _ = notify.send(update);
            });
            let request = Arc::new(());
            Worker::page_through(
                &send,
                &Arc::downgrade(&request),
                (&session, held),
                Update::List,
                read,
            );
            drop(send);
            let arrived = updates.iter().filter_map(|update| match update {
                Update::List(_, Ok(page)) => Some(page.items.len()),
                _ => None,
            });
            assert_eq!(arrived.collect::<Vec<_>>(), pages);
        }
    }

    #[test]
    fn a_poster_that_failed_is_asked_for_again_later() -> TestResult {
        use crate::artwork::{ArtSlot, ArtSource, RETRY_AFTER, fetch};
        with_fixture(|worker, _| {
            // The fixture refuses this one.
            let poster = ArtRequest {
                key: "102".into(),
                kind: MediaKind::Movie,
                slot: ArtSlot::Tile,
                path: "/thumb/1".into(),
                source: ArtSource::Server,
            };
            let cache = ArtworkCache::default();
            let now = Instant::now();
            assert!(cache.want_at(poster.clone(), now).is_none());
            cache.extend(fetch(&worker.session, &cache.take_wanted()));
            cache.want_at(poster.clone(), now + RETRY_AFTER / 2);
            assert_eq!(cache.take_wanted(), []);
            cache.want_at(poster.clone(), now + RETRY_AFTER * 2);
            assert_eq!(cache.take_wanted(), [poster]);
            Ok(())
        })
    }
}
