//! Opens an HLS stream where it will play from, which GStreamer cannot do.
//!
//! Its HLS demuxer passes over `EXT-X-START` and takes no seek before the first piece has arrived, so
//! it always asks for the beginning first. A Plex server that was told to prepare a stream from the
//! middle then starts over for that piece, and once more for the seek. So until the player seeks, the
//! source answers with the pieces the seek will ask for. They only serve to get the pipeline ready:
//! the seek throws them away.
use std::sync::{
    Arc,
    atomic::{AtomicBool, Ordering},
};
use url::Url;

/// Stands between the address of a piece and the piece to read in its place.
const INSTEAD: &str = "#mpx-instead=";

/// Whether a seek waits for the pipeline to get ready, shared by a player and its sources.
#[derive(Clone, Default)]
pub(crate) struct HeadStart(Arc<AtomicBool>);

impl HeadStart {
    pub fn set(&self, waits: bool) {
        self.0.store(waits, Ordering::Release);
    }
    fn waits(&self) -> bool {
        self.0.load(Ordering::Acquire)
    }
}

/// Whether a player still has picture to show without its server, shared with its sources. They go on
/// asking for that long, and a server that is back in time was never missed.
#[derive(Clone, Default)]
pub(crate) struct Reserve(Arc<AtomicBool>);

impl Reserve {
    pub fn set(&self, lasts: bool) {
        self.0.store(lasts, Ordering::Release);
    }
    pub fn lasts(&self) -> bool {
        self.0.load(Ordering::Acquire)
    }
}

/// Whether `address` is that of a playlist, the only thing here that has to be read as a whole.
pub(crate) fn is_playlist(address: &str) -> bool {
    Url::parse(address).is_ok_and(|url| url.path().ends_with(".m3u8"))
}

/// Notes in a playlist that names a place to start which piece to read there instead of each one
/// before it. `None` leaves the playlist as it is.
pub(crate) fn mark(playlist: &str) -> Option<String> {
    // Only a stream made of whole, plain files, all of them there already.
    let has = |tag| playlist.lines().any(|line| line.starts_with(tag));
    if !has("#EXT-X-ENDLIST") || has("#EXT-X-BYTERANGE") || has("#EXT-X-KEY") || has("#EXT-X-MAP") {
        return None;
    }
    let value = |line: &str, tag, end| -> Option<f64> {
        line.strip_prefix(tag)?
            .split(end)
            .next()?
            .trim()
            .parse()
            .ok()
    };
    let starts_at = playlist
        .lines()
        .find_map(|line| value(line, "#EXT-X-START:TIME-OFFSET=", ','))?;
    let is_piece = |line: &&str| !line.is_empty() && !line.starts_with('#');
    let pieces: Vec<_> = playlist.lines().filter(is_piece).collect();
    let mut ends_at = 0.0;
    let lengths = playlist
        .lines()
        .filter_map(|line| value(line, "#EXTINF:", ','));
    let first = lengths.take_while(|length| {
        ends_at += length;
        ends_at <= starts_at
    });
    let first = first.count();
    let mut index = 0;
    let mut marked = String::with_capacity(playlist.len());
    for line in playlist.lines() {
        marked.push_str(line);
        if is_piece(&line) {
            if index < first
                && let Some(instead) = pieces.get(first + index).or(pieces.last())
            {
                marked.push_str(INSTEAD);
                marked.push_str(instead);
            }
            index += 1;
        }
        marked.push('\n');
    }
    Some(marked)
}

/// What to read for an address out of a marked playlist.
pub(crate) fn resolve(address: &str, start: Option<&HeadStart>) -> String {
    let Some((piece, instead)) = address.split_once(INSTEAD) else {
        return address.to_owned();
    };
    start
        .filter(|start| start.waits())
        .and_then(|_| Url::parse(piece).ok()?.join(instead).ok())
        .map_or_else(|| piece.to_owned(), Into::into)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn playlist(starts_at: &str, end: &str) -> String {
        let pieces: String = (0..5)
            .map(|i| format!("#EXTINF:2.000,\n{i}.ts?t=1\n"))
            .collect();
        format!("#EXTM3U\n#EXT-X-MEDIA-SEQUENCE:0\n{starts_at}{pieces}{end}")
    }

    #[test]
    fn pieces_before_the_start_name_one_after_it() {
        let marked = mark(&playlist(
            "#EXT-X-START:TIME-OFFSET=6.5,PRECISE=YES\n",
            "#EXT-X-ENDLIST\n",
        ));
        let marked = marked.unwrap_or_default();
        let pieces: Vec<_> = marked
            .lines()
            .filter(|line| !line.starts_with('#'))
            .collect();
        assert_eq!(
            pieces,
            [
                "0.ts?t=1#mpx-instead=3.ts?t=1",
                "1.ts?t=1#mpx-instead=4.ts?t=1",
                "2.ts?t=1#mpx-instead=4.ts?t=1",
                "3.ts?t=1",
                "4.ts?t=1"
            ]
        );
        assert_eq!(marked.matches("#EXTINF:2.000,").count(), 5);
    }

    #[test]
    fn other_playlists_stay_as_they_are() {
        let start = "#EXT-X-START:TIME-OFFSET=6\n";
        let end = "#EXT-X-ENDLIST\n";
        assert_eq!(mark(&playlist("", end)), None);
        assert_eq!(mark(&playlist(start, "")), None);
        let encrypted = format!("{start}#EXT-X-KEY:METHOD=AES-128\n");
        assert_eq!(mark(&playlist(&encrypted, end)), None);
    }

    #[test]
    fn a_piece_is_replaced_only_until_the_seek() {
        let address = "http://haus/session/0.ts?t=1#mpx-instead=3.ts?t=1";
        let start = HeadStart::default();
        assert_eq!(
            resolve(address, Some(&start)),
            "http://haus/session/0.ts?t=1"
        );
        start.set(true);
        assert_eq!(
            resolve(address, Some(&start)),
            "http://haus/session/3.ts?t=1"
        );
        assert_eq!(resolve(address, None), "http://haus/session/0.ts?t=1");
        assert_eq!(
            resolve("http://haus/3.ts", Some(&start)),
            "http://haus/3.ts"
        );
    }
}
