//! Reading the library off the worker's thread: lists, grids, search and artwork.
use super::{ListSource, Notify, Update, Worker};
use crate::{
    artwork::ArtRequest,
    catalog::Page,
    net::{Error, PinnedSource, Result, Session},
};
use mpx_core_rs::LibraryQuery;
use std::{
    sync::{Arc, Mutex, Weak},
    thread,
    time::Duration,
};

/// Servers without a feature answer 403 or 404 for it, which means there is nothing to list.
pub(super) fn or_empty<T>(result: Result<Vec<T>>) -> Result<Vec<T>> {
    match result {
        Err(Error::Status(_, 403 | 404)) => Ok(vec![]),
        result => result,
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

    /// Reads a list page by page until it ends, fails, or nobody is looking at it.
    fn page_through(
        send: &Notify,
        request: &Weak<()>,
        wrap: fn(Weak<()>, Result<Page>) -> Update,
        read: impl Fn(usize) -> Result<Page>,
    ) {
        let mut start = 0;
        while request.strong_count() > 0 {
            let page = read(start);
            let more = page.as_ref().is_ok_and(|page| {
                start += page.items.len();
                !page.items.is_empty() && start < page.total
            });
            send(wrap(request.clone(), page));
            if !more {
                break;
            }
        }
    }

    pub(super) fn list(&self, request: Weak<()>, source: ListSource) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            let path = match source {
                ListSource::Path(path) => path,
                ListSource::Collection(key) => format!("/library/collections/{key}/children"),
                ListSource::Playlist(key) => format!("/playlists/{key}/items"),
            };
            Self::page_through(&send, &request, Update::List, |start| {
                session.list(&path, start)
            });
        });
    }

    pub(super) fn grid(
        &self,
        request: Weak<()>,
        source: Arc<PinnedSource>,
        query: Option<LibraryQuery>,
    ) {
        let session = self.session.clone();
        let send = self.send.clone();
        thread::spawn(move || {
            let section = &source.directory_id;
            let query = match query {
                Some(query) => query,
                None => {
                    // A server without `Meta` still lists its titles by name.
                    let meta = session.library_meta(section).unwrap_or_default();
                    let query = meta.default_query().unwrap_or_else(|| {
                        let number = crate::catalog::item_type(&source).unwrap_or(1);
                        LibraryQuery::new(number, None)
                    });
                    send(Update::Meta(request.clone(), meta));
                    query
                }
            };
            Self::page_through(&send, &request, Update::Grid, |start| {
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
    use std::time::Instant;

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
