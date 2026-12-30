//! Only complete, verified direct parts are published. No account tokens,
//! remote playlists or PMS URLs are saved with the file.
use crate::{
    net::{Error, Result, Session},
    places::{Known, Place},
    playback::{PlaybackTelemetry, counts_as_watched, reached},
    state::{media_item_duration_ms, media_item_title},
};
use mpx_protocol::{MediaItem, MediaKind};
use ring::digest::{Context, SHA256};
use serde::{Deserialize, Serialize};
use std::{
    env,
    fs::{self, File},
    io::{self, Read, Write},
    path::{Path, PathBuf},
    sync::mpsc::{self, Receiver, RecvTimeoutError},
    time::{Duration, Instant},
};
use thiserror::Error;
use ureq::http::{
    HeaderMap, HeaderValue,
    header::{CONTENT_RANGE, ETAG, LAST_MODIFIED},
};
use url::Url;

#[derive(Debug, Error)]
pub enum DownloadError {
    #[error(
        "Downloads need an original video part from the Plex library. Streaming playlists cannot be saved."
    )]
    Source,
    #[error("Download canceled.")]
    Canceled,
    #[error(
        "The connection was lost before the download finished, so nothing was saved. Check your network and download it again."
    )]
    Connection,
    #[error("Could not verify the download. Check the file or download it again.")]
    Verification,
    #[error(
        "Cannot access Multiplex downloads. Check your home directory, permissions and free space."
    )]
    Storage(#[from] io::Error),
}

fn directory() -> std::result::Result<PathBuf, DownloadError> {
    data("downloads")
}

/// A private folder for what the app keeps.
fn data(name: &str) -> std::result::Result<PathBuf, DownloadError> {
    let home = env::var_os("HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .ok_or(io::ErrorKind::NotFound)
        .map_err(io::Error::from)?;
    let dir = home.join(".local/share/multiplex").join(name);
    private_dir(&dir)?;
    Ok(dir)
}

pub(crate) fn private_dir(dir: &Path) -> io::Result<()> {
    let mut builder = fs::DirBuilder::new();
    builder.recursive(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::DirBuilderExt;
        builder.mode(0o700);
    }
    builder.create(dir)?;
    if !dir.symlink_metadata()?.is_dir() {
        return Err(io::ErrorKind::NotADirectory.into());
    }
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        fs::set_permissions(dir, fs::Permissions::from_mode(0o700))?;
    }
    Ok(())
}

const BLOCK: usize = 64 * 1024;

fn digest(
    mut source: impl Read,
    mut destination: impl Write,
    mut progress: impl FnMut(u64) -> bool,
) -> std::result::Result<(String, u64), DownloadError> {
    let mut hash = Context::new(&SHA256);
    let mut bytes = 0;
    let mut block = [0u8; BLOCK];
    loop {
        if !progress(bytes) {
            return Err(DownloadError::Canceled);
        }
        let len = match source.read(&mut block) {
            Err(e) if e.kind() == io::ErrorKind::WouldBlock => continue,
            Err(e) if e.kind() == io::ErrorKind::ConnectionAborted => {
                return Err(DownloadError::Connection);
            }
            read => read?,
        };
        if len == 0 {
            break;
        }
        hash.update(&block[..len]);
        destination.write_all(&block[..len])?;
        bytes += len as u64;
    }
    let hex = hash
        .finish()
        .as_ref()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect();
    Ok((hex, bytes))
}

fn save(
    dir: &Path,
    title: &str,
    source: impl Read,
    expected: u64,
    progress: impl FnMut(u64) -> bool,
) -> std::result::Result<PathBuf, DownloadError> {
    let mut file = tempfile::NamedTempFile::new_in(dir)?;
    let (hash, len) = digest(source, &mut file, progress)?;
    if len == 0 || len != expected {
        return Err(DownloadError::Verification);
    }
    file.as_file().sync_all()?;
    let name: String = title
        .chars()
        .filter(|c| c.is_alphanumeric() || " -_".contains(*c))
        .take(64)
        .collect();
    let path = dir.join(format!("{name}-{hash}.video"));
    file.persist(&path).map_err(|e| e.error)?;
    Ok(path)
}

pub(crate) type LocalResult<T> = std::result::Result<T, DownloadError>;

pub(crate) fn identifier(parts: &[&str]) -> String {
    let mut hash = Context::new(&SHA256);
    for part in parts {
        hash.update(&(part.len() as u64).to_be_bytes());
        hash.update(part.as_bytes());
    }
    hash.finish()
        .as_ref()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

pub(crate) fn write_json(path: &Path, value: &impl Serialize) -> LocalResult<()> {
    let mut file =
        tempfile::NamedTempFile::new_in(path.parent().ok_or(DownloadError::Verification)?)?;
    serde_json::to_writer(&mut file, value).map_err(io::Error::other)?;
    file.as_file().sync_all()?;
    file.persist(path).map_err(|e| e.error)?;
    Ok(())
}

/// Where the unsent places are of everybody who signed in at `origin`.
pub(crate) fn places_of(origin: &str) -> LocalResult<PathBuf> {
    Ok(data("places")?.join(identifier(&[origin])))
}

/// What is remembered of a login. Files from before the names were kept have none.
#[derive(Clone, Serialize, Deserialize)]
pub struct Login {
    #[serde(flatten)]
    pub scope: Scope,
    #[serde(default)]
    pub server_name: Option<String>,
    #[serde(default)]
    pub user_name: Option<String>,
}

// The remembered scope is bound to the current login. Signing out or changing
// tokens cannot open the previous profile's library on a disconnected launch.
#[derive(Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct Scope {
    profile: String,
    pub server: String,
    origin: String,
}
impl Scope {
    pub fn new(session: &Session) -> Self {
        Self {
            profile: session
                .user
                .uuid
                .clone()
                .filter(|s| !s.is_empty())
                .unwrap_or_else(|| format!("id:{}", session.user.id)),
            server: session.endpoint.machine_identifier.clone(),
            origin: session.emulator_origin().unwrap_or("plex.tv").into(),
        }
    }
    pub(crate) fn path(&self, root: &Path) -> PathBuf {
        root.join(identifier(&[&self.origin, &self.profile, &self.server]))
    }
    fn dir(&self) -> LocalResult<PathBuf> {
        let path = self.path(&directory()?);
        private_dir(&path)?;
        Ok(path)
    }
    /// Where the places are that this profile's server has not heard of.
    pub(crate) fn places_dir(&self) -> LocalResult<PathBuf> {
        Ok(self.path(&places_of(&self.origin)?))
    }
    fn login_path(origin: &str, token: &str) -> LocalResult<PathBuf> {
        Ok(directory()?.join(format!("login-{}.json", identifier(&[origin, token]))))
    }
    /// Keeps where this login opens, and the names to show until its server answers.
    pub fn remember(&self, token: &str, server: &str, user: Option<&str>) -> LocalResult<()> {
        let login = Login {
            scope: self.clone(),
            server_name: Some(server.to_owned()),
            user_name: user.map(str::to_owned),
        };
        write_json(&Self::login_path(&self.origin, token)?, &login)
    }
    pub fn cached(origin: &str, token: &str) -> LocalResult<Option<Login>> {
        match File::open(Self::login_path(origin, token)?) {
            Ok(file) => {
                let login: Login =
                    serde_json::from_reader(file).map_err(|_| DownloadError::Verification)?;
                if login.scope.origin != origin {
                    return Err(DownloadError::Verification);
                }
                Ok(Some(login))
            }
            Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
            Err(e) => Err(e.into()),
        }
    }
    pub fn list(&self) -> LocalResult<Vec<Saved>> {
        // Looking must not create a folder for every account that never saves anything.
        let dir = self.path(&directory()?);
        if !dir.try_exists()? {
            return Ok(Vec::new());
        }
        self.list_in(&dir)
    }
    fn list_in(&self, dir: &Path) -> LocalResult<Vec<Saved>> {
        let mut rows = Vec::new();
        for entry in fs::read_dir(dir)? {
            let entry = entry?;
            let path = entry.path();
            if !entry.file_type()?.is_file() || !path.extension().is_some_and(|v| v == "json") {
                continue;
            }
            let saved: Saved = serde_json::from_reader(File::open(&path)?)
                .map_err(|_| DownloadError::Verification)?;
            if saved.scope != *self || saved.manifest(dir) != path || !saved.valid_filename() {
                return Err(DownloadError::Verification);
            }
            rows.push(saved);
        }
        rows.sort_by(|a, b| a.title.cmp(&b.title));
        Ok(rows)
    }
}

// Each rating key has its own atomic manifest so independent transfers and
// resume checkpoints never replace unrelated records.
#[derive(Clone, Serialize, Deserialize, PartialEq, Eq)]
pub struct Saved {
    pub scope: Scope,
    pub key: String,
    pub title: String,
    pub kind: MediaKind,
    file: String,
    pub duration: u64,
    pub offset: u64,
    pending: bool,
    watched: bool,
    /// When the viewer was there. Files from before this was kept have none.
    #[serde(default)]
    at_ms: Option<u64>,
    #[serde(default)]
    known: Option<Known>,
}
impl Saved {
    #[cfg(test)]
    pub(crate) fn for_tests(key: &str, title: &str) -> serde_json::Result<Self> {
        let file = format!("{}-{}.video", identifier(&[key]), "0".repeat(64));
        serde_json::from_value(serde_json::json!({
            "scope": {"profile": "viewer", "server": "pms", "origin": "plex.tv"},
            "key": key, "title": title, "kind": "movie", "file": file,
            "duration": 120_000, "offset": 0, "pending": false, "watched": false
        }))
    }
    fn manifest(&self, dir: &Path) -> PathBuf {
        dir.join(format!("{}.json", identifier(&[&self.key])))
    }
    fn valid_filename(&self) -> bool {
        self.file
            .strip_prefix(&identifier(&[&self.key]))
            .and_then(|s| s.strip_prefix('-'))
            .and_then(|s| s.strip_suffix(".video"))
            .is_some_and(|h| h.len() == 64 && h.bytes().all(|b| b.is_ascii_hexdigit()))
    }
    pub fn verified(&self) -> LocalResult<Url> {
        Ok(verify(&self.scope.dir()?.join(&self.file))?.1)
    }
    pub fn delete(&self) -> LocalResult<()> {
        self.delete_in(&self.scope.dir()?)
    }
    fn delete_in(&self, dir: &Path) -> LocalResult<()> {
        // The video may already be gone, removed by hand. Its row must still go.
        for path in [dir.join(&self.file), self.manifest(dir)] {
            match fs::remove_file(path) {
                Err(e) if e.kind() != io::ErrorKind::NotFound => return Err(e.into()),
                _ => {}
            }
        }
        Ok(())
    }
    pub fn resume(&self) -> u64 {
        if self.watched || !crate::metadata::keeps_place(self.kind, self.duration) {
            0
        } else {
            self.offset
        }
    }
    pub fn checkpoint(&mut self, t: &PlaybackTelemetry) -> LocalResult<()> {
        let dir = self.scope.dir()?;
        self.duration = t.duration_ms;
        self.offset = reached(t);
        self.watched = counts_as_watched(self.kind, self.offset, self.duration);
        self.pending = true;
        self.at_ms = Some(crate::net::now_ms());
        write_json(&self.manifest(&dir), self)
    }
    /// Tells the server how far this was watched, unless it was watched elsewhere since. Answers what
    /// the server has now.
    pub(crate) fn sync(&self, session: &Session) -> Result<Option<Known>> {
        if !self.pending || self.duration == 0 || self.scope != Scope::new(session) {
            return Err(crate::net::Error::Media);
        }
        self.place().settle(session)
    }
    fn place(&self) -> Place {
        Place {
            key: self.key.clone(),
            offset_ms: self.offset,
            duration_ms: self.duration,
            watched: self.watched,
            at_ms: self.at_ms.unwrap_or(u64::MAX),
            known: self.known,
        }
    }
    /// Notes what the server has of the title, while more of it is still to be told.
    pub(crate) fn heard(&mut self, known: Option<Known>) {
        self.known = known.or(self.known);
    }
    pub(crate) fn synced(&mut self, known: Option<Known>) -> LocalResult<()> {
        let mut saved = self.clone();
        saved.pending = false;
        saved.known = known;
        write_json(&self.manifest(&self.scope.dir()?), &saved)?;
        *self = saved;
        Ok(())
    }
    pub fn pending(&self) -> bool {
        self.pending
    }
}

/// How long a transfer may receive nothing before it is given up.
const STALL: Duration = Duration::from_secs(30);

/// A response body, read on its own thread so a silent server never holds up Cancel.
struct Incoming {
    blocks: Receiver<io::Result<Vec<u8>>>,
    block: io::Cursor<Vec<u8>>,
    heard: Instant,
    stall: Duration,
}

/// Reads from `source` until it ends, fails, or sends nothing for `stall`.
fn incoming(mut source: impl Read + Send + 'static, stall: Duration) -> Incoming {
    let (tx, blocks) = mpsc::sync_channel(4);
    // A read nobody waits for any longer ends with the connection.
    std::thread::spawn(move || {
        loop {
            let mut block = vec![0; BLOCK];
            let read = source.read(&mut block).map(|len| {
                block.truncate(len);
                block
            });
            let done = !read.as_ref().is_ok_and(|block| !block.is_empty());
            if tx.send(read).is_err() || done {
                break;
            }
        }
    });
    Incoming {
        blocks,
        block: io::Cursor::default(),
        heard: Instant::now(),
        stall,
    }
}

impl Read for Incoming {
    /// Answers `WouldBlock` while nothing arrives, and `ConnectionAborted` once nothing will.
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        let left = self.block.read(buf)?;
        if left > 0 {
            return Ok(left);
        }
        match self.blocks.recv_timeout(Duration::from_millis(250)) {
            Ok(Ok(block)) => {
                self.heard = Instant::now();
                self.block = io::Cursor::new(block);
                self.block.read(buf)
            }
            Err(RecvTimeoutError::Timeout) if self.heard.elapsed() < self.stall => {
                Err(io::ErrorKind::WouldBlock.into())
            }
            Ok(Err(_)) | Err(_) => Err(io::ErrorKind::ConnectionAborted.into()),
        }
    }
}

/// Breaks in a row, without a byte in between, before a transfer is given up.
const BREAKS: u32 = 3;

/// A file that goes on where it was when its connection breaks. A Plex server breaks off every file
/// it is sending to an account when it hears that something the account played has stopped.
struct Transfer<R, F> {
    body: R,
    /// Asks for the rest, from this byte on.
    open: F,
    at: u64,
    size: u64,
    breaks: u32,
}

impl<R: Read, F: FnMut(u64) -> Result<R>> Read for Transfer<R, F> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        loop {
            match self.body.read(buf) {
                Ok(len) if len > 0 || self.at >= self.size => {
                    self.at += len as u64;
                    self.breaks = 0;
                    return Ok(len);
                }
                _ if self.breaks == BREAKS => return Err(io::ErrorKind::ConnectionAborted.into()),
                _ => {}
            }
            // At once the first time. A server or network that is gone gets a moment.
            std::thread::sleep(Duration::from_secs(self.breaks.into()));
            self.breaks += 1;
            match (self.open)(self.at) {
                Ok(rest) => self.body = rest,
                // Asking again would not bring the first file back.
                Err(Error::Invalid(_)) => return Err(io::ErrorKind::InvalidData.into()),
                Err(_) => {}
            }
        }
    }
}

/// What a server says of a file, to tell the rest of it from the rest of another. Plex ignores
/// `If-Range`: after a file was replaced, it sends the rest of the new one.
pub(crate) struct Version {
    size: u64,
    etag: Option<HeaderValue>,
    modified: Option<HeaderValue>,
}

impl Version {
    fn of(size: u64, headers: &HeaderMap) -> Self {
        Self {
            size,
            etag: headers.get(ETAG).cloned(),
            modified: headers.get(LAST_MODIFIED).cloned(),
        }
    }

    /// Whether an answer with these headers is the rest of this file from `at` on.
    pub(crate) fn goes_on(&self, at: u64, headers: &HeaderMap) -> bool {
        let range = format!("bytes {at}-{}/{}", self.size.saturating_sub(1), self.size);
        let modified = headers.get(LAST_MODIFIED);
        headers.get(CONTENT_RANGE).is_some_and(|v| *v == range)
            && (self.etag.is_none() || self.etag.as_ref() == headers.get(ETAG))
            // Next to an ETag, an answer may leave the date out.
            && (self.modified.is_none()
                || self.modified.as_ref() == modified
                || (self.etag.is_some() && modified.is_none()))
    }
}

/// Opens the file of a part. Returns its size and what it holds.
pub(crate) fn transfer(session: &Session, key: &str) -> Result<(u64, impl Read + Send + 'static)> {
    let response = session.download_file(key, None)?;
    let size = response
        .body()
        .content_length()
        .filter(|n| *n > 0)
        .ok_or(DownloadError::Verification)?;
    let version = Version::of(size, response.headers());
    let (session, key) = (session.clone(), key.to_owned());
    let transfer = Transfer {
        body: response.into_body().into_reader(),
        open: move |at| {
            let rest = session.download_file(&key, Some((at, &version)))?;
            Ok(rest.into_body().into_reader())
        },
        at: 0,
        size,
        breaks: 0,
    };
    Ok((size, transfer))
}

pub(crate) fn download_with_progress(
    session: &Session,
    item: &MediaItem,
    mut progress: impl FnMut(u8) -> bool,
) -> Result<Saved> {
    let (machine, key) = match item {
        MediaItem::Movie(m) => (&m.server_machine_id, &m.part_key),
        MediaItem::Tv(m) => (&m.server_machine_id, &m.part_key),
        _ => return Err(DownloadError::Source.into()),
    };
    let scope = Scope::new(session);
    if machine != &scope.server {
        return Err(DownloadError::Source.into());
    }
    let dir = scope.dir()?;
    let (size, file) = transfer(session, key)?;
    let path = save(
        &dir,
        &identifier(&[item.key()]),
        incoming(file, STALL),
        size,
        |n| progress((n.saturating_mul(100) / size).min(100) as u8),
    )?;
    let saved = Saved {
        scope,
        key: item.key().into(),
        title: media_item_title(item),
        kind: item.media_kind(),
        file: path
            .file_name()
            .and_then(|v| v.to_str())
            .ok_or(DownloadError::Verification)?
            .into(),
        duration: media_item_duration_ms(item),
        offset: crate::catalog::resume_ms(item),
        watched: false,
        pending: false,
        at_ms: None,
        known: None,
    };
    if let Err(error) = write_json(&saved.manifest(&dir), &saved) {
        fs::remove_file(&path).map_err(DownloadError::from)?;
        return Err(error.into());
    }
    Ok(saved)
}

fn verify(path: &Path) -> std::result::Result<(String, Url), DownloadError> {
    let (title, expected) = path
        .file_stem()
        .and_then(|v| v.to_str())
        .and_then(|v| v.rsplit_once('-'))
        .ok_or(DownloadError::Verification)?;
    if !path.symlink_metadata()?.is_file() || expected.len() != 64 {
        return Err(DownloadError::Verification);
    }
    let (hash, len) = digest(File::open(path)?, io::sink(), |_| true)?;
    if hash != expected || len == 0 {
        return Err(DownloadError::Verification);
    }
    Ok((
        title.into(),
        Url::from_file_path(path).map_err(|_| DownloadError::Verification)?,
    ))
}

pub fn open(path: &Path) -> std::result::Result<(String, Url), DownloadError> {
    let dir = directory()?;
    let path = if path.is_absolute() {
        path.to_owned()
    } else {
        dir.join(path)
    };
    if let Some(parent) = path.parent()
        && parent.parent() == Some(dir.as_path())
        && parent
            .file_name()
            .and_then(|s| s.to_str())
            .is_some_and(|s| s.len() == 64 && s.bytes().all(|c| c.is_ascii_hexdigit()))
        && parent.symlink_metadata()?.is_dir()
        && let Some((key, _)) = path
            .file_name()
            .and_then(|v| v.to_str())
            .and_then(|s| s.split_once('-'))
        && key.len() == 64
        && key.bytes().all(|c| c.is_ascii_hexdigit())
    {
        let saved: Saved = serde_json::from_reader(File::open(parent.join(format!("{key}.json")))?)
            .map_err(|_| DownloadError::Verification)?;
        if saved.scope.path(&dir) == parent
            && saved.valid_filename()
            && parent.join(&saved.file) == path
        {
            return Ok((saved.title, verify(&path)?.1));
        }
    }
    if path.parent() != Some(dir.as_path()) || path.extension().is_none_or(|v| v != "video") {
        return Err(DownloadError::Verification);
    }
    verify(&path)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn atomic_private_download_rejects_short_reads_and_corruption()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let root = tempfile::tempdir()?;
        let dir = root.path().join("downloads");
        private_dir(&dir)?;
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            assert_eq!(dir.metadata()?.permissions().mode() & 0o777, 0o700);
        }
        assert!(matches!(
            save(&dir, "Canceled", &b"abc"[..], 3, |n| n == 0),
            Err(DownloadError::Canceled)
        ));
        let scope = Scope {
            profile: "viewer".into(),
            server: "pms".into(),
            origin: "plex.tv".into(),
        };
        assert_ne!(
            scope.path(&dir),
            Scope {
                server: "other".into(),
                ..scope.clone()
            }
            .path(&dir)
        );
        assert_ne!(
            scope.path(&dir),
            Scope {
                profile: "other".into(),
                ..scope.clone()
            }
            .path(&dir)
        );
        assert!(save(&dir, "Bad", &b"abc"[..], 4, |_| true).is_err());
        assert_eq!(fs::read_dir(&dir)?.count(), 0);
        let path = save(&dir, "../Pilot", &b"abc"[..], 3, |_| true)?;
        let (name, url) = verify(&path)?;
        assert_eq!(name, "Pilot");
        assert_eq!(url.scheme(), "file");
        fs::write(&path, b"xyz")?;
        assert!(verify(&path).is_err());
        Ok(())
    }
    #[test]
    fn a_silent_transfer_can_be_canceled_and_gives_up()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let root = tempfile::tempdir()?;
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let addr = listener.local_addr()?;
        // Two peers send half a file, then nothing. Hanging up ends a test that would never end.
        let peer = std::thread::spawn(move || -> io::Result<()> {
            for _ in 0..2 {
                let (mut socket, _) = listener.accept()?;
                socket.write_all(b"abc")?;
                std::thread::sleep(Duration::from_secs(3));
            }
            Ok(())
        });
        let start = std::time::Instant::now();
        let source = incoming(std::net::TcpStream::connect(addr)?, STALL);
        let running = |_| start.elapsed() < Duration::from_millis(500);
        let canceled = save(root.path(), "Canceled", source, 6, running);
        assert!(
            matches!(canceled, Err(DownloadError::Canceled)),
            "{canceled:?}"
        );
        let source = incoming(
            std::net::TcpStream::connect(addr)?,
            Duration::from_millis(200),
        );
        let silent = save(root.path(), "Silent", source, 6, |_| true);
        assert!(
            matches!(silent, Err(DownloadError::Connection)),
            "{silent:?}"
        );
        assert_eq!(fs::read_dir(root.path())?.count(), 0);
        peer.join().map_err(|_| "peer")??;
        Ok(())
    }

    #[test]
    fn a_download_played_on_while_its_place_arrives_still_counts_as_watched()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let mut there = crate::metadata::Metadata::named(crate::metadata::Kind::Movie, "101", "");
        there.view_offset = Some(40_000);
        there.last_viewed_at = Some(1_000_000);
        // The server took the place at 0:40 while the viewer went on, and to the end soon after.
        let mut saved = Saved::for_tests("101", "Heat")?;
        (saved.offset, saved.watched, saved.pending) = (120_000, true, true);
        saved.at_ms = Some(1_000_020_000);
        // Without that knowledge it looks as if somebody had watched it elsewhere.
        assert!(!saved.place().is_news_to(&there));
        saved.heard(Some(Known::from(&there)));
        assert!(saved.place().is_news_to(&there));
        Ok(())
    }

    #[test]
    fn a_download_whose_file_is_gone_can_still_be_deleted()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let dir = tempfile::tempdir()?;
        let saved = Saved::for_tests("101", "Heat")?;
        write_json(&saved.manifest(dir.path()), &saved)?;
        assert_eq!(saved.scope.list_in(dir.path())?.len(), 1);
        saved.delete_in(dir.path())?;
        assert_eq!(saved.scope.list_in(dir.path())?.len(), 0);
        // Another copy of the app may have removed both.
        saved.delete_in(dir.path())?;
        Ok(())
    }
}
