//! What was opened, kept on disk, so that it draws at once the next time, also when the server does
//! not answer. One folder for each profile and server. Nobody else can read it, and no token is ever
//! in it.
//!
//! All of it can be read from the server again. So what cannot be written is left out, and what cannot
//! be read is dropped.
use crate::downloads::{self, Scope};
use serde::{Serialize, de::DeserializeOwned};
use serde_json::Value;
use std::{
    env,
    fs::{self, File},
    io::{self, Write},
    path::{Path, PathBuf},
    sync::{
        Arc, PoisonError, RwLock,
        atomic::{AtomicU64, Ordering},
    },
    time::SystemTime,
};

/// The folder of this version of what is kept. Those of others are removed.
const VERSION: &str = "library-1";
/// What all profiles and servers take together, before what was unused for longest goes.
const LIMIT: u64 = 300 << 20;
/// How much is written between two looks at that.
const TRIMS_EVERY: u64 = 16 << 20;

/// Every kept folder of this user.
#[derive(Clone)]
pub(crate) struct Root {
    dir: PathBuf,
    /// Counts how often everything was wiped. What a request from before that still writes is late.
    wiped: Arc<RwLock<u64>>,
    written: Arc<AtomicU64>,
}

impl Root {
    /// `None` without a home to put it in.
    pub(crate) fn new() -> Option<Self> {
        let absolute = |name| {
            env::var_os(name)
                .map(PathBuf::from)
                .filter(|path| path.is_absolute())
        };
        let cache =
            absolute("XDG_CACHE_HOME").or_else(|| Some(absolute("HOME")?.join(".cache")))?;
        Some(Self::at(cache.join("multiplex")))
    }

    pub(crate) fn at(dir: PathBuf) -> Self {
        Self {
            dir,
            wiped: Arc::default(),
            written: Arc::default(),
        }
    }

    pub(crate) fn of(&self, scope: &Scope) -> Kept {
        Kept {
            dir: scope.path(&self.dir.join(VERSION)),
            root: self.clone(),
            wiped: *self.wiped.read().unwrap_or_else(PoisonError::into_inner),
        }
    }

    /// Removes everything, of every profile.
    pub(crate) fn wipe(&self) -> io::Result<()> {
        let mut wiped = self.wiped.write().unwrap_or_else(PoisonError::into_inner);
        *wiped += 1;
        gone(fs::remove_dir_all(self.dir.join(VERSION)))
    }

    /// Removes what other versions kept, and what is too much. For a thread of its own.
    pub(crate) fn tidy(&self) {
        for entry in fs::read_dir(&self.dir).into_iter().flatten().flatten() {
            let name = entry.file_name();
            let name = name.to_string_lossy();
            if name.starts_with("library-") && name != VERSION {
                let _ = fs::remove_dir_all(entry.path());
            }
        }
        self.trim(LIMIT);
    }

    fn trim(&self, limit: u64) {
        let folders = fs::read_dir(self.dir.join(VERSION));
        let mut files: Vec<(SystemTime, u64, PathBuf)> = folders
            .into_iter()
            .flatten()
            .flatten()
            .filter_map(|folder| fs::read_dir(folder.path()).ok())
            .flatten()
            .flatten()
            .filter_map(|file| {
                let about = file.metadata().ok()?;
                Some((about.modified().ok()?, about.len(), file.path()))
            })
            .collect();
        let mut held: u64 = files.iter().map(|(_, size, _)| size).sum();
        if held <= limit {
            return;
        }
        files.sort_unstable_by_key(|(used, ..)| *used);
        // A little more than it has to be, so that it is not due again at once.
        let goal = limit - limit / 10;
        for (_, size, path) in files {
            if held <= goal {
                break;
            }
            if fs::remove_file(path).is_ok() {
                held -= size;
            }
        }
    }
}

fn gone(removed: io::Result<()>) -> io::Result<()> {
    match removed {
        Err(error) if error.kind() == io::ErrorKind::NotFound => Ok(()),
        removed => removed,
    }
}

/// What is kept of one profile on one server.
pub(crate) struct Kept {
    dir: PathBuf,
    root: Root,
    wiped: u64,
}

impl Kept {
    /// Named by a hash, so that a folder does not say what was looked at.
    fn path(&self, name: &str) -> PathBuf {
        self.dir.join(downloads::identifier(&[name]))
    }

    /// What was kept under `name`, which counts as used by that.
    pub(crate) fn read(&self, name: &str) -> Option<Vec<u8>> {
        let path = self.path(name);
        let bytes = fs::read(&path).ok()?;
        // Only the order in which things go hangs on this.
        let _ = File::options()
            .write(true)
            .open(&path)
            .and_then(|file| file.set_modified(SystemTime::now()));
        Some(bytes)
    }

    pub(crate) fn has(&self, name: &str) -> bool {
        self.path(name).exists()
    }

    pub(crate) fn drop(&self, name: &str) {
        let _ = fs::remove_file(self.path(name));
    }

    /// What was kept under `name`, if it still says what it should.
    pub(crate) fn parse<T: DeserializeOwned>(&self, name: &str) -> Option<T> {
        let bytes = self.read(name)?;
        let parsed = serde_json::from_slice(&bytes).ok();
        if parsed.is_none() {
            self.drop(name);
        }
        parsed
    }

    pub(crate) fn write(&self, name: &str, bytes: &[u8]) {
        if self.try_write(name, bytes).is_err() {
            return;
        }
        let size = bytes.len() as u64;
        let written = &self.root.written;
        if written.fetch_add(size, Ordering::Relaxed) + size >= TRIMS_EVERY {
            written.store(0, Ordering::Relaxed);
            let root = self.root.clone();
            std::thread::spawn(move || root.trim(LIMIT));
        }
    }

    fn try_write(&self, name: &str, bytes: &[u8]) -> io::Result<()> {
        // Held to the end, so that nothing is written behind a wipe.
        let wiped = &self.root.wiped;
        let wiped = wiped.read().unwrap_or_else(PoisonError::into_inner);
        if *wiped != self.wiped {
            return Ok(());
        }
        private_dirs(&self.root.dir, &self.dir)?;
        // Readable by this user alone.
        let mut file = tempfile::NamedTempFile::new_in(&self.dir)?;
        file.write_all(bytes)?;
        file.persist(self.path(name)).map_err(|error| error.error)?;
        Ok(())
    }

    pub(crate) fn write_value(&self, name: &str, value: &impl Serialize, tokens: &[&str]) {
        if let Ok(bytes) = serde_json::to_vec(value) {
            self.write_json(name, &bytes, tokens);
        }
    }

    /// Keeps what a server sent, without any token in it.
    pub(crate) fn write_json(&self, name: &str, bytes: &[u8], tokens: &[&str]) {
        if let Some(clean) = without_tokens(bytes, tokens) {
            self.write(name, &clean);
        }
    }
}

fn private_dirs(root: &Path, dir: &Path) -> io::Result<()> {
    if dir.is_dir() {
        return Ok(());
    }
    // Other things of the app may be kept beside it.
    fs::create_dir_all(root)?;
    if let Some(version) = dir.parent() {
        downloads::private_dir(version)?;
    }
    downloads::private_dir(dir)
}

const TOKEN: &str = "token";
/// Shorter ones can be any word. Plex makes them of twenty letters.
const SHORTEST_TOKEN: usize = 8;

fn names_token(text: &str) -> bool {
    text.to_ascii_lowercase().contains(TOKEN)
}

/// `bytes` without tokens, or `None` where one cannot be taken out. Plex can write them into the
/// addresses of pictures.
fn without_tokens(bytes: &[u8], tokens: &[&str]) -> Option<Vec<u8>> {
    let has_token = |bytes: &[u8]| {
        let mut tokens = tokens.iter().filter(|token| token.len() >= SHORTEST_TOKEN);
        tokens.any(|token| {
            bytes
                .windows(token.len())
                .any(|part| part == token.as_bytes())
        })
    };
    let names_one = bytes
        .windows(TOKEN.len())
        .any(|part| part.eq_ignore_ascii_case(TOKEN.as_bytes()));
    if !names_one && !has_token(bytes) {
        return Some(bytes.to_vec());
    }
    let mut value: Value = serde_json::from_slice(bytes).ok()?;
    strip(&mut value);
    let clean = serde_json::to_vec(&value).ok()?;
    (!has_token(&clean)).then_some(clean)
}

fn strip(value: &mut Value) {
    match value {
        Value::Array(values) => values.iter_mut().for_each(strip),
        Value::Object(fields) => {
            fields.retain(|name, _| !names_token(name));
            fields.values_mut().for_each(strip);
        }
        Value::String(text) if names_token(text) => {
            if let Some((address, query)) = text.split_once('?') {
                let left: Vec<_> = query.split('&').filter(|part| !names_token(part)).collect();
                *text = if left.is_empty() {
                    address.to_owned()
                } else {
                    format!("{address}?{}", left.join("&"))
                };
            }
        }
        _ => {}
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    type TestResult = std::result::Result<(), Box<dyn std::error::Error>>;

    fn scope(profile: &str) -> serde_json::Result<Scope> {
        serde_json::from_value(serde_json::json!({
            "profile": profile, "server": "den", "origin": "plex.tv"
        }))
    }

    #[test]
    fn a_profile_never_reads_what_another_one_opened() -> TestResult {
        let dir = tempfile::tempdir()?;
        let root = Root::at(dir.path().join("multiplex"));
        let (anna, ben) = (root.of(&scope("anna")?), root.of(&scope("ben")?));
        anna.write("/hubs", b"{}");
        assert_eq!(anna.read("/hubs").as_deref(), Some(&b"{}"[..]));
        assert_eq!(ben.read("/hubs"), None);
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            let mode = |path: &Path| Ok::<_, io::Error>(path.metadata()?.permissions().mode());
            assert_eq!(mode(&anna.path("/hubs"))? & 0o777, 0o600);
            for folder in [&root.dir.join(VERSION), &anna.dir] {
                assert_eq!(mode(folder)? & 0o777, 0o700);
            }
        }
        // A request from before the wipe answers after it.
        root.wipe()?;
        anna.write("/hubs", b"{}");
        assert_eq!(anna.read("/hubs"), None);
        assert!(!anna.dir.exists());
        root.of(&scope("anna")?).write("/hubs", b"{}");
        assert!(anna.read("/hubs").is_some());
        Ok(())
    }

    #[test]
    fn what_does_not_parse_is_dropped() -> TestResult {
        let dir = tempfile::tempdir()?;
        let kept = Root::at(dir.path().to_owned()).of(&scope("anna")?);
        kept.write("/hubs", b"{\"MediaCont");
        assert_eq!(kept.parse::<Value>("/hubs"), None);
        assert_eq!(kept.read("/hubs"), None);
        Ok(())
    }

    #[test]
    fn what_was_unused_for_longest_goes_first() -> TestResult {
        let dir = tempfile::tempdir()?;
        let root = Root::at(dir.path().to_owned());
        let kept = root.of(&scope("anna")?);
        for (age, name) in [(30, "first"), (20, "second"), (10, "third")] {
            kept.write(name, &[7; 100]);
            let used = SystemTime::now() - Duration::from_secs(age);
            let file = File::options().write(true).open(kept.path(name))?;
            file.set_modified(used)?;
        }
        // Looked at again, the oldest is the newest.
        assert!(kept.read("first").is_some());
        root.trim(300);
        assert!(kept.path("second").exists());
        root.trim(299);
        let there = ["first", "second", "third"].map(|name| kept.path(name).exists());
        assert_eq!(there, [true, false, true]);
        // What another version kept goes too.
        fs::create_dir(dir.path().join("library-0"))?;
        root.tidy();
        assert!(!dir.path().join("library-0").exists());
        assert!(kept.path("first").exists());
        Ok(())
    }

    #[test]
    fn no_token_is_ever_written() -> TestResult {
        let clean = |text: &str| -> Option<String> {
            String::from_utf8(without_tokens(text.as_bytes(), &["secretsecret", "pms"])?).ok()
        };
        let plain = r#"{"title":"The pms"}"#;
        assert_eq!(clean(plain).as_deref(), Some(plain));
        let picture = r#"{"thumb":"/photo?url=1&X-Plex-Token=abc&width=2","authToken":"x"}"#;
        let bare = r#"{"thumb":"/photo?url=1&width=2"}"#;
        assert_eq!(clean(picture).as_deref(), Some(bare));
        assert_eq!(
            clean(r#"{"art":"/photo?x-plex-token=abc","tokens":[1]}"#).as_deref(),
            Some(r#"{"art":"/photo"}"#)
        );
        // Wherever else it stands, all of it stays off the disk.
        assert_eq!(clean(r#"{"summary":"secretsecret"}"#), None);
        assert_eq!(clean("secretsecret"), None);
        Ok(())
    }
}
