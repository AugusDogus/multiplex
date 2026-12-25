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
    /// This computer's ID, made on the first launch. Plex lists a device for every ID it sees, and
    /// ties a sign-in to the one that asked for it.
    pub fn device(&self) -> Result<String> {
        let _lock = self.lock()?;
        let path = self.dir.join("device");
        let known = match fs::read_to_string(&path) {
            Ok(id) => uuid::Uuid::parse_str(id.trim()).ok(),
            Err(e) if e.kind() == io::ErrorKind::NotFound => None,
            Err(_) => return Err(Error::Credentials),
        };
        if let Some(id) = known {
            return Ok(id.to_string());
        }
        let id = uuid::Uuid::new_v4().to_string();
        fs::write(path, &id).map_err(|_| Error::Credentials)?;
        Ok(id)
    }
    /// Held until dropped, so two copies of the app never write at once.
    fn lock(&self) -> Result<File> {
        fs::create_dir_all(&self.dir).map_err(|_| Error::Credentials)?;
        let lock = File::options()
            .create(true)
            .truncate(false)
            .write(true)
            .open(self.dir.join("session.lock"))
            .map_err(|_| Error::Credentials)?;
        lock.lock().map_err(|_| Error::Credentials)?;
        Ok(lock)
    }
    pub fn update(&self, token: Option<&str>) -> Result<()> {
        let _lock = self.lock()?;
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
    #[test]
    fn every_launch_is_the_same_device() -> std::result::Result<(), Box<dyn std::error::Error>> {
        let dir = tempfile::tempdir()?;
        let store = Store {
            dir: dir.path().join("multiplex"),
            scope: "live".into(),
        };
        let launch = || Ok::<_, Error>(crate::net::Client::new(None)?.with_store(store.clone()));
        let first = launch()?.device;
        assert_eq!(launch()?.device, first);
        // Signing out forgets the account, not the computer.
        store.update(Some("token"))?;
        store.update(None)?;
        assert_eq!(launch()?.device, first);
        // A damaged ID is replaced, and the new one kept.
        fs::write(store.dir.join("device"), "")?;
        let replaced = launch()?.device;
        assert!(uuid::Uuid::parse_str(&replaced).is_ok_and(|_| replaced != first));
        assert_eq!(launch()?.device, replaced);
        Ok(())
    }
}
