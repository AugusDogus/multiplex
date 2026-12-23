//! Only the interactive binary opts into disk storage. Tests and snapshots
//! can construct clients without reading or mutating the user's login.
use crate::net::{Error, Result};
use std::{
    collections::BTreeMap,
    env,
    fs::{self, File},
    io,
    path::PathBuf,
};

#[derive(Clone)]
pub(crate) struct Store {
    dir: PathBuf,
    scope: String,
}
impl Store {
    pub fn new(origin: Option<&str>) -> Result<Self> {
        let root = env::var_os("XDG_CONFIG_HOME")
            .map(PathBuf::from)
            .filter(|p| p.is_absolute())
            .or_else(|| env::var_os("HOME").map(|p| PathBuf::from(p).join(".config")))
            .ok_or(Error::Credentials)?;
        Ok(Self {
            dir: root.join("multiplex"),
            scope: origin.map_or_else(|| "live".into(), |o| format!("emulator:{o}")),
        })
    }
    /// Multiplex's own configuration folder, shared with preferences.
    pub fn dir(&self) -> &std::path::Path {
        &self.dir
    }
    fn read(&self) -> Result<BTreeMap<String, String>> {
        let path = self.dir.join("session.json");
        match File::open(path) {
            Ok(file) => serde_json::from_reader(file).map_err(|_| Error::Credentials),
            Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(BTreeMap::new()),
            Err(_) => Err(Error::Credentials),
        }
    }
    pub fn token(&self) -> Result<Option<String>> {
        Ok(self.read()?.remove(&self.scope))
    }
    pub fn update(&self, token: Option<&str>) -> Result<()> {
        fs::create_dir_all(&self.dir).map_err(|_| Error::Credentials)?;
        let lock = File::options()
            .create(true)
            .truncate(false)
            .write(true)
            .open(self.dir.join("session.lock"))
            .map_err(|_| Error::Credentials)?;
        lock.lock().map_err(|_| Error::Credentials)?;
        let mut map = self.read()?;
        if let Some(t) = token {
            map.insert(self.scope.clone(), t.to_owned());
        } else {
            map.remove(&self.scope);
        }
        let file = tempfile::NamedTempFile::new_in(&self.dir).map_err(|_| Error::Credentials)?;
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            file.as_file()
                .set_permissions(fs::Permissions::from_mode(0o600))
                .map_err(|_| Error::Credentials)?;
        }
        serde_json::to_writer(file.as_file(), &map).map_err(|_| Error::Credentials)?;
        file.persist(self.dir.join("session.json"))
            .map_err(|_| Error::Credentials)?;
        Ok(())
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn scope_and_sign_out_are_independent() -> std::result::Result<(), Box<dyn std::error::Error>> {
        let dir = tempfile::tempdir()?;
        let live = Store {
            dir: dir.path().into(),
            scope: "live".into(),
        };
        let emu = Store {
            scope: "emulator:http://localhost:32401".into(),
            ..live.clone()
        };
        live.update(Some("first"))?;
        assert!(emu.token()?.is_none());
        emu.update(Some("second"))?;
        live.update(None)?;
        assert!(live.token()?.is_none());
        assert_eq!(emu.token()?.as_deref(), Some("second"));
        #[cfg(unix)]
        {
            use std::os::unix::fs::PermissionsExt;
            assert_eq!(
                fs::metadata(dir.path().join("session.json"))?
                    .permissions()
                    .mode()
                    & 0o777,
                0o600
            );
        }
        Ok(())
    }
}
