//! The titles of an album, a collection or a playlist, as something to play.
use crate::metadata::{Kind, Metadata, count, hours_and_minutes, keeps_place};

/// Photos open instead, and shows and albums have pages of their own.
fn plays(item: &Metadata) -> bool {
    item.is_playable()
        && matches!(
            item.kind(),
            Kind::Movie | Kind::Episode | Kind::Clip | Kind::Track
        )
}

fn is_song(item: &&Metadata) -> bool {
    item.kind() == Kind::Track && item.is_playable()
}

/// What Play starts: the chapter a spoken book is at, else the first title that plays.
pub(crate) fn first(items: &[Metadata]) -> Option<&Metadata> {
    let begun = items
        .iter()
        .filter(is_song)
        .find(|song| song.resume_ms() > 0);
    begun.or_else(|| items.iter().find(|item| plays(item)))
}

/// The songs, in the order of the list.
pub(crate) fn songs(items: &[Metadata]) -> Vec<Metadata> {
    items.iter().filter(is_song).cloned().collect()
}

/// The songs in any order, or none when there is no order to change.
pub(crate) fn shuffled(items: &[Metadata]) -> Vec<Metadata> {
    let mut songs = songs(items);
    if songs.len() < 2 {
        return vec![];
    }
    songs.sort_by_cached_key(|_| uuid::Uuid::new_v4());
    songs
}

fn is_long_track(item: &Metadata) -> bool {
    let is_long = |ms| keeps_place(item.kind().media(), ms);
    is_song(&item) && item.duration.is_some_and(is_long)
}

/// `4 songs`, `1 album`, and `7 items` for a mix, of `total` titles. Nothing for long tracks alone,
/// whose length says enough: Plex does not tell a spoken book from music, so they may as well be
/// concerts or mixes, and calling them chapters could be wrong too.
pub(crate) fn size(items: &[Metadata], total: usize) -> Option<String> {
    if !items.is_empty() && items.iter().all(is_long_track) {
        return None;
    }
    let all = |kind| !items.is_empty() && items.iter().all(|item| item.kind() == kind);
    let noun = if all(Kind::Track) {
        "song"
    } else if all(Kind::Album) {
        "album"
    } else {
        "item"
    };
    count(Some(total as u64), noun).or_else(|| Some("0 items".into()))
}

/// `18m`, how long everything takes. A show gives the length of one episode, which says nothing of
/// the list it is in.
pub(crate) fn length(items: &[Metadata]) -> Option<String> {
    let whole = items.iter().all(plays);
    let ms: u64 = items.iter().filter_map(|item| item.duration).sum();
    (whole && ms > 0).then(|| hours_and_minutes(ms.div_ceil(60_000)))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn item(key: &str, kind: &str, minutes: u64, place: u64) -> Metadata {
        let files = if matches!(kind, "show" | "album") {
            json!([])
        } else {
            json!([{"Part": [{"key": "/file"}]}])
        };
        serde_json::from_value(json!({
            "ratingKey": key, "type": kind, "title": key, "viewCount": 1,
            "duration": minutes * 60_000, "viewOffset": place * 60_000, "Media": files,
        }))
        .unwrap_or_default()
    }

    fn starts(items: &[Metadata]) -> Option<&str> {
        first(items).map(|item| &*item.rating_key)
    }

    #[test]
    fn play_starts_at_the_first_title_that_plays_or_the_chapter_a_book_is_at() {
        let show = || item("show", "show", 45, 0);
        let photo = || item("photo", "photo", 0, 0);
        let film = || item("film", "movie", 90, 0);
        assert_eq!(starts(&[show(), photo(), film()]), Some("film"));
        assert_eq!(starts(&[show(), photo()]), None);
        // A film begun further down does not come first, nor does a song.
        assert_eq!(
            starts(&[film(), item("next", "movie", 90, 5)]),
            Some("film")
        );
        let song = item("a", "track", 4, 0);
        assert_eq!(starts(&[song.clone(), item("b", "track", 4, 1)]), Some("a"));
        assert_eq!(starts(&[song, item("b", "track", 90, 1)]), Some("b"));
    }

    #[test]
    fn only_songs_are_mixed_and_only_when_there_is_an_order_to_change() {
        let songs: Vec<_> = (0..40)
            .map(|i| item(&format!("{i:02}"), "track", 4, 0))
            .collect();
        let mut with_film = songs.clone();
        with_film.push(item("film", "movie", 90, 0));
        let keys = |items: &[Metadata]| -> Vec<String> {
            items.iter().map(|item| item.rating_key.clone()).collect()
        };
        let mixed = keys(&shuffled(&with_film));
        assert_ne!(mixed, keys(&songs));
        let mut sorted = mixed;
        sorted.sort();
        assert_eq!(sorted, keys(&songs));
        assert!(shuffled(&with_film[39..]).is_empty());
    }

    #[test]
    fn a_list_says_what_it_holds_and_how_long_that_takes() {
        let films = [item("a", "movie", 15, 0), item("b", "movie", 3, 0)];
        assert_eq!(size(&films, 2).as_deref(), Some("2 items"));
        assert_eq!(length(&films).as_deref(), Some("18m"));
        let one = |kind, minutes| size(&[item("a", kind, minutes, 0)], 1);
        assert_eq!(one("track", 4).as_deref(), Some("1 song"));
        assert_eq!(one("album", 0).as_deref(), Some("1 album"));
        assert_eq!(size(&[], 0).as_deref(), Some("0 items"));
        assert_eq!(length(&[item("a", "show", 45, 0)]), None);
    }

    #[test]
    fn long_tracks_are_no_songs_so_they_only_say_how_long_they_take() {
        let tracks = |minutes: &[u64]| -> Vec<_> {
            minutes.iter().map(|m| item("a", "track", *m, 0)).collect()
        };
        let book = tracks(&[31 * 60 + 18]);
        assert_eq!(size(&book, 1), None);
        assert_eq!(length(&book).as_deref(), Some("31h 18m"));
        assert_eq!(size(&tracks(&[20, 70]), 2), None);
        // A long song among short ones, and one the server gives no length for.
        assert_eq!(size(&tracks(&[4, 40]), 2).as_deref(), Some("2 songs"));
        assert_eq!(size(&tracks(&[0]), 1).as_deref(), Some("1 song"));
        let with_film = [item("a", "track", 40, 0), item("b", "movie", 90, 0)];
        assert_eq!(size(&with_film, 2).as_deref(), Some("2 items"));
    }
}
