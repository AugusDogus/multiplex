//! A download on its way. What has arrived stays on disk when the connection is lost or the app is
//! closed, and the rest follows once the server answers, if it is still the same file there.
use super::{
    About, BLOCK, DownloadError, LocalResult, STALL, Saved, Scope, Transfer, Version, identifier,
    incoming, write_json,
};
use crate::{
    artwork::ArtSlot,
    net::{Error, Result, Session},
    reach::delay,
    state::{media_item_duration_ms, media_item_title},
};
use mpx_protocol::{MediaItem, MediaKind};
use ring::digest::{Context, SHA256};
use serde::{Deserialize, Serialize};
use std::{
    fs::{self, File},
    io::{self, Read, Seek, SeekFrom, Write},
    path::{Path, PathBuf},
    sync::{
        Arc,
        atomic::{AtomicU8, Ordering},
        mpsc,
    },
    thread,
    time::{Duration, Instant},
};

/// How often it is made certain that what has arrived is on disk. After a crash or a power cut only
/// that is gone on from.
const CERTAIN_EVERY: Duration = Duration::from_secs(5);
/// How often a download that waits looks whether it was stopped.
const LOOKS_EVERY: Duration = Duration::from_millis(250);

const RUNS: u8 = 0;
const PAUSED: u8 = 1;
const CANCELED: u8 = 2;

/// Stops a download from another thread.
#[derive(Clone, Default)]
pub struct Control(Arc<AtomicU8>);

impl Control {
    /// Ends it, and removes what has arrived.
    pub fn cancel(&self) {
        self.0.store(CANCELED, Ordering::Release);
    }
    /// Ends it for now. What has arrived stays.
    pub(crate) fn pause(&self) {
        // The viewer may have canceled it a moment ago.
        let _ = self
            .0
            .compare_exchange(RUNS, PAUSED, Ordering::AcqRel, Ordering::Acquire);
    }
    fn check(&self) -> LocalResult<()> {
        match self.0.load(Ordering::Acquire) {
            RUNS => Ok(()),
            PAUSED => Err(DownloadError::Paused),
            _ => Err(DownloadError::Canceled),
        }
    }
}

/// How a download stands.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Step {
    pub percent: u8,
    /// Whether nothing comes, and it waits for the server.
    pub is_waiting: bool,
    /// Bytes of the whole file, once the server has said.
    pub size: u64,
}

/// A title that is on its way here, or did not arrive.
#[derive(Clone)]
pub struct Wanted {
    pub key: String,
    pub kind: MediaKind,
    pub title: String,
    pub about: About,
}

#[derive(Clone, Serialize, Deserialize)]
pub(crate) struct Partial {
    scope: Scope,
    key: String,
    title: String,
    kind: MediaKind,
    duration: u64,
    offset: u64,
    part_key: String,
    /// Which file it is, once the server has said.
    version: Option<Version>,
    /// How much of it is certain to be on disk.
    held: u64,
    #[serde(default)]
    about: About,
}

/// Why a file did not arrive, as far as it matters for what comes next.
enum Cut {
    /// The server or the network is gone.
    Lost,
    /// There is another file now.
    Changed,
    Failed(Error),
}

impl From<DownloadError> for Cut {
    fn from(error: DownloadError) -> Self {
        match error {
            DownloadError::Connection => Self::Lost,
            DownloadError::Changed => Self::Changed,
            error => Self::Failed(error.into()),
        }
    }
}

impl From<io::Error> for Cut {
    fn from(error: io::Error) -> Self {
        DownloadError::from(error).into()
    }
}

impl From<Error> for Cut {
    fn from(error: Error) -> Self {
        match error {
            Error::Download(error) => error.into(),
            // It says that the file is not the one it was, or cannot go on in it.
            Error::Invalid(_) | Error::Status(_, 200 | 416) => Self::Changed,
            error if error.is_lost() || matches!(error, Error::Status(_, 500..)) => Self::Lost,
            error => Self::Failed(error),
        }
    }
}

impl Partial {
    pub(crate) fn new(session: &Session, item: &MediaItem) -> Result<Self> {
        let (machine, part_key) = match item {
            MediaItem::Movie(m) => (&m.server_machine_id, &m.part_key),
            MediaItem::Tv(m) => (&m.server_machine_id, &m.part_key),
            _ => return Err(DownloadError::Source.into()),
        };
        let scope = Scope::new(session);
        if *machine != scope.server {
            return Err(DownloadError::Source.into());
        }
        Ok(Self {
            scope,
            key: item.key().into(),
            title: media_item_title(item),
            kind: item.media_kind(),
            duration: media_item_duration_ms(item),
            offset: crate::catalog::resume_ms(item),
            part_key: part_key.clone(),
            version: None,
            held: 0,
            about: About::new(item),
        })
    }

    /// The download of this profile and server that did not finish.
    pub(crate) fn left(scope: &Scope) -> LocalResult<Option<Self>> {
        let dir = scope.path(&super::directory()?);
        if !dir.try_exists()? {
            return Ok(None);
        }
        Self::left_in(scope, &dir)
    }

    fn left_in(scope: &Scope, dir: &Path) -> LocalResult<Option<Self>> {
        for entry in fs::read_dir(dir)? {
            let path = entry?.path();
            if path.extension().is_none_or(|kind| kind != "partial") {
                continue;
            }
            let text = fs::read(&path)?;
            let partial = serde_json::from_slice::<Self>(&text).ok();
            match partial.filter(|p| p.scope == *scope && p.about(dir) == path) {
                Some(partial) => return Ok(Some(partial)),
                // What it was the beginning of is not known any more.
                None => remove(&[path.with_extension("part"), path])?,
            }
        }
        Ok(None)
    }

    /// Which title it is, for as long as it is on its way.
    pub(crate) fn wanted(&self) -> Wanted {
        Wanted {
            key: self.key.clone(),
            kind: self.kind,
            title: self.title.clone(),
            about: self.about.clone(),
        }
    }

    fn about(&self, dir: &Path) -> PathBuf {
        dir.join(format!("{}.partial", identifier(&[&self.key])))
    }

    fn data(&self, dir: &Path) -> PathBuf {
        self.about(dir).with_extension("part")
    }

    pub(crate) fn step(&self, is_waiting: bool) -> Step {
        self.at(self.held, is_waiting)
    }

    fn at(&self, bytes: u64, is_waiting: bool) -> Step {
        let size = self.version.as_ref().map_or(0, |version| version.size);
        let percent = bytes.saturating_mul(100).checked_div(size);
        Step {
            percent: percent.unwrap_or(0).min(100) as u8,
            is_waiting,
            size,
        }
    }

    /// Brings the file here. It goes on by itself after every loss, until it is all there, `control`
    /// stops it, or there is nothing more to get.
    pub(crate) fn download(
        self,
        session: &Session,
        control: &Control,
        tell: impl FnMut(Step),
    ) -> Result<Saved> {
        let dir = self.scope.dir()?;
        let saved = self.download_in(&dir, session, control, tell)?;
        if let Some((_, path)) = &saved.about.poster
            && let Ok(poster) =
                crate::artwork::from_server(session, saved.kind, ArtSlot::Tile, path)
        {
            // The video is what counts. Without its poster it has an icon while the server is away.
            let _ = fs::write(saved.poster(&dir), poster);
        }
        Ok(saved)
    }

    pub(crate) fn download_in(
        mut self,
        dir: &Path,
        session: &Session,
        control: &Control,
        mut tell: impl FnMut(Step),
    ) -> Result<Saved> {
        write_json(&self.about(dir), &self)?;
        let mut tries = 0;
        loop {
            let before = self.held;
            // Whoever looks after the server asks it. This would only be in the way.
            let cut = if session.pulse().is_gone() || session.is_on_disk() {
                Cut::Lost
            } else {
                match self.fetch(dir, session, control, &mut tell) {
                    Ok(saved) => return Ok(saved),
                    Err(cut) => cut,
                }
            };
            let error = match cut {
                Cut::Lost => {
                    tries = if self.held > before { 0 } else { tries + 1 };
                    tell(self.step(true));
                    match wait(session, control, delay(tries)) {
                        Ok(()) => continue,
                        Err(error) => error.into(),
                    }
                }
                Cut::Changed => match self.begin_again(dir, session) {
                    Ok(()) => continue,
                    Err(Cut::Failed(error)) => error,
                    Err(_) => continue,
                },
                Cut::Failed(error) => error,
            };
            if !matches!(error, Error::Download(DownloadError::Paused)) {
                self.remove(dir)?;
            }
            return Err(error);
        }
    }

    fn remove(&self, dir: &Path) -> LocalResult<()> {
        remove(&[self.data(dir), self.about(dir)])
    }

    /// Forgets the beginning of a file that is not there any more, and finds out where the new one is.
    fn begin_again(&mut self, dir: &Path, session: &Session) -> std::result::Result<(), Cut> {
        self.version = None;
        self.held = 0;
        write_json(&self.about(dir), self)?;
        match session.library_item(&self.key)? {
            MediaItem::Movie(film) => self.part_key = film.part_key,
            MediaItem::Tv(episode) => self.part_key = episode.part_key,
            _ => return Err(DownloadError::Source.into()),
        }
        write_json(&self.about(dir), self)?;
        Ok(())
    }

    /// One go at what is missing.
    fn fetch(
        &mut self,
        dir: &Path,
        session: &Session,
        control: &Control,
        tell: &mut impl FnMut(Step),
    ) -> std::result::Result<Saved, Cut> {
        let mut options = File::options();
        options.create(true).truncate(false).read(true).write(true);
        #[cfg(unix)]
        {
            use std::os::unix::fs::OpenOptionsExt;
            options.mode(0o600);
        }
        let path = self.data(dir);
        let mut file = options.open(&path)?;
        if file.metadata()?.len() < self.held {
            self.held = 0;
        }
        // What came after that may be damaged.
        file.set_len(self.held)?;
        let mut hash = Context::new(&SHA256);
        let mut block = vec![0; BLOCK];
        loop {
            control.check()?;
            let len = file.read(&mut block)?;
            if len == 0 {
                break;
            }
            hash.update(&block[..len]);
        }
        file.seek(SeekFrom::Start(self.held))?;

        let (version, body) = match self.version.clone().filter(|_| self.held > 0) {
            Some(version) => (version, None),
            None => {
                let (version, body) = self.first(session, control)?;
                self.version = Some(version.clone());
                write_json(&self.about(dir), self)?;
                (version, Some(body))
            }
        };
        let size = version.size;
        let mut at = self.held;
        let mut certain = Instant::now();
        let rest = Transfer::of(session, &self.part_key, version, at, body);
        let mut source = incoming(rest, STALL);
        tell(self.at(at, false));
        let cut = loop {
            if at >= size {
                break None;
            }
            if let Err(error) = control.check() {
                break Some(Cut::from(error));
            }
            // Also while nothing comes.
            if at > self.held && certain.elapsed() >= CERTAIN_EVERY {
                self.make_certain(dir, &file, at)?;
                certain = Instant::now();
            }
            let len = match source.read(&mut block) {
                Err(e) if e.kind() == io::ErrorKind::WouldBlock => continue,
                Err(e) if e.kind() == io::ErrorKind::ConnectionAborted => break Some(Cut::Lost),
                Err(e) if e.kind() == io::ErrorKind::InvalidData => break Some(Cut::Changed),
                Err(e) => return Err(e.into()),
                // Less than was announced.
                Ok(0) => break Some(Cut::Lost),
                Ok(len) => len,
            };
            hash.update(&block[..len]);
            file.write_all(&block[..len])?;
            at += len as u64;
            tell(self.at(at, false));
        };
        self.make_certain(dir, &file, at)?;
        if let Some(cut) = cut {
            return Err(cut);
        }
        if at != size {
            return Err(DownloadError::Verification.into());
        }
        let hash = hash.finish();
        let hash: String = hash.as_ref().iter().map(|b| format!("{b:02x}")).collect();
        Ok(self.publish(dir, &path, &hash)?)
    }

    fn make_certain(&mut self, dir: &Path, file: &File, at: u64) -> LocalResult<()> {
        file.sync_all()?;
        self.held = at;
        write_json(&self.about(dir), self)
    }

    /// The whole file from its start, asked for in a way that can be stopped.
    fn first(
        &self,
        session: &Session,
        control: &Control,
    ) -> std::result::Result<(Version, ureq::BodyReader<'static>), Cut> {
        let (tx, answer) = mpsc::channel();
        let (session, key) = (session.clone(), self.part_key.clone());
        thread::spawn(move || {
            let _ = tx.send(super::begin(&session, &key));
        });
        loop {
            control.check()?;
            match answer.recv_timeout(LOOKS_EVERY) {
                Ok(answer) => return Ok(answer?),
                Err(mpsc::RecvTimeoutError::Timeout) => {}
                Err(mpsc::RecvTimeoutError::Disconnected) => return Err(Cut::Lost),
            }
        }
    }

    fn publish(&self, dir: &Path, data: &Path, hash: &str) -> LocalResult<Saved> {
        let file = format!("{}-{hash}.video", identifier(&[&self.key]));
        let path = dir.join(&file);
        fs::rename(data, &path)?;
        let saved = Saved {
            scope: self.scope.clone(),
            key: self.key.clone(),
            title: self.title.clone(),
            kind: self.kind,
            file,
            duration: self.duration,
            offset: self.offset,
            watched: false,
            pending: false,
            at_ms: None,
            known: None,
            about: self.about.clone(),
            size: self.held,
        };
        if let Err(error) = write_json(&saved.manifest(dir), &saved) {
            fs::remove_file(&path)?;
            return Err(error);
        }
        remove(&[self.about(dir)])?;
        Ok(saved)
    }
}

fn remove(paths: &[PathBuf]) -> LocalResult<()> {
    for path in paths {
        match fs::remove_file(path) {
            Err(e) if e.kind() != io::ErrorKind::NotFound => return Err(e.into()),
            _ => {}
        }
    }
    Ok(())
}

/// Waits for `pause`, or while the server is known to be gone, until it is back.
fn wait(session: &Session, control: &Control, pause: Duration) -> LocalResult<()> {
    let began = Instant::now();
    let mut was_gone = false;
    loop {
        control.check()?;
        let is_gone = session.pulse().is_gone() || session.is_on_disk();
        if !is_gone && (was_gone || began.elapsed() >= pause) {
            return Ok(());
        }
        was_gone |= is_gone;
        thread::sleep(LOOKS_EVERY);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        http_source::tests::labelled_file,
        live::tests::{TestResult, plex},
        net::Client,
    };
    use std::sync::atomic::AtomicBool;

    const LABELS: &str = "ETag: \"1\"\r\n";

    fn data() -> Vec<u8> {
        (0..1_000_000_u32).map(|i| (i / 7) as u8).collect()
    }

    fn session(file: &str) -> TestResult<Session> {
        let origin = plex(|_, _| None)?;
        let mut session = Client::new(Some(&origin))?.connect_with_token("account")?;
        session.endpoint.connection.uri = url::Url::parse(file)?.origin().ascii_serialization();
        Ok(session)
    }

    fn partial(session: &Session) -> Partial {
        Partial {
            scope: Scope::new(session),
            key: "7".into(),
            title: "Heat".into(),
            kind: MediaKind::Movie,
            duration: 120_000,
            offset: 0,
            part_key: "/library/parts/7/1/film.mp4".into(),
            version: None,
            held: 0,
            about: About::default(),
        }
    }

    /// Downloads until so much has arrived, then closes the app.
    fn begin(dir: &Path, limit: usize) -> TestResult<Partial> {
        let session = session(&labelled_file(data(), limit, [LABELS, LABELS])?)?;
        let control = Control::default();
        let ended = partial(&session).download_in(dir, &session, &control, |step| {
            if step.percent >= 30 {
                control.pause();
            }
        });
        assert!(matches!(ended, Err(Error::Download(DownloadError::Paused))));
        let left = Partial::left_in(&Scope::new(&session), dir)?.ok_or("nothing is left")?;
        assert!(left.held >= 300_000 && left.held < 1_000_000);
        assert_eq!(fs::metadata(left.data(dir))?.len(), left.held);
        Ok(left)
    }

    #[test]
    fn a_download_goes_on_after_the_app_was_closed() -> TestResult {
        let dir = tempfile::tempdir()?;
        let mut left = begin(dir.path(), usize::MAX)?;
        // Bytes that were not certain to be on disk count for nothing.
        let mut file = File::options().append(true).open(left.data(dir.path()))?;
        file.write_all(&[0; 5_000])?;
        let session = session(&labelled_file(data(), usize::MAX, [LABELS, LABELS])?)?;
        left.scope = Scope::new(&session);
        let held = left.step(false);
        let mut first = None;
        let saved = left.download_in(dir.path(), &session, &Control::default(), |step| {
            first.get_or_insert(step);
        })?;
        assert_eq!(first, Some(held));
        assert!(fs::read(dir.path().join(&saved.file))? == data());
        assert_eq!(saved.scope.list_in(dir.path())?.len(), 1);
        assert_eq!(fs::read_dir(dir.path())?.count(), 2);
        Ok(())
    }

    #[test]
    fn a_file_that_was_replaced_meanwhile_is_fetched_from_its_start() -> TestResult {
        let dir = tempfile::tempdir()?;
        let left = begin(dir.path(), usize::MAX)?;
        // As long as the first, and only its label tells. A Plex server ignores `If-Range`.
        let other: Vec<u8> = data().into_iter().map(|b| b ^ 0xff).collect();
        let new = "ETag: \"2\"\r\n";
        let file = labelled_file(other.clone(), usize::MAX, [new, new])?;
        let media = url::Url::parse(&file)?;
        // The library names the part, and the files are elsewhere in this test.
        let session = session(&file)?;
        let mut again = left;
        let cut = again.fetch(dir.path(), &session, &Control::default(), &mut |_| {});
        assert!(matches!(cut, Err(Cut::Changed)));
        (again.version, again.held) = (None, 0);
        let saved = again.fetch(dir.path(), &session, &Control::default(), &mut |_| {});
        let Ok(saved) = saved else {
            return Err(format!("nothing came from {media}").into());
        };
        assert!(fs::read(dir.path().join(&saved.file))? == other);
        Ok(())
    }

    #[test]
    fn a_download_waits_while_the_server_is_gone_and_can_be_canceled() -> TestResult {
        let dir = tempfile::tempdir()?;
        let session = session(&labelled_file(data(), 1_000, [LABELS, LABELS])?)?;
        session.pulse().found(false);
        let (control, waits) = (Control::default(), Arc::new(AtomicBool::new(false)));
        let (going, at) = (session.clone(), dir.path().to_owned());
        let (stop, waiting) = (control.clone(), waits.clone());
        let download = thread::spawn(move || {
            partial(&going).download_in(&at, &going, &stop, |step| {
                waiting.store(step.is_waiting, Ordering::Release);
            })
        });
        let began = Instant::now();
        while !waits.load(Ordering::Acquire) {
            assert!(began.elapsed() < Duration::from_secs(5));
            thread::sleep(Duration::from_millis(5));
        }
        assert!(!download.is_finished());
        control.cancel();
        let ended = download.join().map_err(|_| "download")?;
        assert!(matches!(
            ended,
            Err(Error::Download(DownloadError::Canceled))
        ));
        assert_eq!(fs::read_dir(dir.path())?.count(), 0);
        Ok(())
    }

    #[test]
    fn a_damaged_note_of_a_download_is_dropped_with_its_file() -> TestResult {
        let dir = tempfile::tempdir()?;
        let session = session("http://127.0.0.1:1/")?;
        fs::write(dir.path().join("a.partial"), "{")?;
        fs::write(dir.path().join("a.part"), "abc")?;
        assert!(Partial::left_in(&Scope::new(&session), dir.path())?.is_none());
        assert_eq!(fs::read_dir(dir.path())?.count(), 0);
        Ok(())
    }
}
