//! Only complete, verified direct parts are published. No account tokens,
//! remote playlists or PMS URLs are saved with the file.
use crate::{
    net::{Result, Session},
    state::media_item_title,
};
use mpx_protocol::MediaItem;
use ring::digest::{Context, SHA256};
use std::{
    env,
    fs::{self, File},
    io::{self, Read, Write},
    path::{Path, PathBuf},
};
use thiserror::Error;
use url::Url;

#[derive(Debug, Error)]
pub enum DownloadError {
    #[error(
        "Downloads need an original video part from the Plex library. Streaming playlists cannot be saved."
    )]
    Source,
    #[error("Could not verify the download. Check the file or download it again.")]
    Verification,
    #[error(
        "Cannot access Multiplex downloads. Check your home directory, permissions and free space."
    )]
    Storage(#[from] io::Error),
}

fn directory() -> std::result::Result<PathBuf, DownloadError> {
    let home = env::var_os("HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .ok_or(io::ErrorKind::NotFound)
        .map_err(io::Error::from)?;
    let dir = home.join(".local/share/multiplex/downloads");
    private_dir(&dir)?;
    Ok(dir)
}

fn private_dir(dir: &Path) -> io::Result<()> {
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

fn digest(mut source: impl Read, mut destination: impl Write) -> io::Result<(String, u64)> {
    let mut hash = Context::new(&SHA256);
    let mut bytes = 0;
    let mut block = [0u8; 64 * 1024];
    loop {
        let len = source.read(&mut block)?;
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
) -> std::result::Result<PathBuf, DownloadError> {
    let mut file = tempfile::NamedTempFile::new_in(dir)?;
    let (hash, len) = digest(source, &mut file)?;
    if len == 0 || len != expected {
        return Err(DownloadError::Verification);
    }
    file.as_file().sync_all()?;
    let name: String = title
        .chars()
        .filter(|c| c.is_alphanumeric() || " -_".contains(*c))
        .take(40)
        .collect();
    let path = dir.join(format!("{name}-{hash}.video"));
    file.persist(&path).map_err(|e| e.error)?;
    Ok(path)
}

pub fn download(session: &Session, item: &MediaItem) -> Result<PathBuf> {
    let (machine, key) = match item {
        MediaItem::Movie(m) => (&m.server_machine_id, &m.part_key),
        MediaItem::Tv(m) => (&m.server_machine_id, &m.part_key),
        _ => return Err(DownloadError::Source.into()),
    };
    if machine != &session.endpoint.machine_identifier {
        return Err(DownloadError::Source.into());
    }
    let mut body = session.download_body(key)?;
    let size = body.content_length().ok_or(DownloadError::Verification)?;
    Ok(save(
        &directory()?,
        &media_item_title(item),
        body.as_reader(),
        size,
    )?)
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
    let (hash, len) = digest(File::open(path)?, io::sink())?;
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
        assert!(save(&dir, "Bad", &b"abc"[..], 4).is_err());
        assert_eq!(fs::read_dir(&dir)?.count(), 0);
        let path = save(&dir, "../Pilot", &b"abc"[..], 3)?;
        let (name, url) = verify(&path)?;
        assert_eq!(name, "Pilot");
        assert_eq!(url.scheme(), "file");
        fs::write(&path, b"xyz")?;
        assert!(verify(&path).is_err());
        Ok(())
    }
}
