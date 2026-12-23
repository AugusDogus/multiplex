//! Which episode Play starts on a show or season.

/// How far a viewer is through one episode.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum EpisodeProgress {
    Unwatched,
    InProgress,
    Watched,
}

/// Index of the episode to play from a list in broadcast order: the one already started, else the
/// first unwatched one, else the first. `None` only when there are no episodes.
#[must_use]
pub fn episode_to_play(episodes: &[EpisodeProgress]) -> Option<usize> {
    let first = |wanted| episodes.iter().position(|e| *e == wanted);
    first(EpisodeProgress::InProgress)
        .or_else(|| first(EpisodeProgress::Unwatched))
        .or_else(|| (!episodes.is_empty()).then_some(0))
}

#[cfg(test)]
mod tests {
    use super::{EpisodeProgress::*, *};

    #[test]
    fn play_resumes_then_continues_then_starts_over() {
        for (episodes, expected) in [
            (&[][..], None),
            (&[Unwatched, Unwatched], Some(0)),
            (&[Watched, Unwatched, Unwatched], Some(1)),
            (&[Unwatched, Watched, InProgress], Some(2)),
            (&[Watched, Watched], Some(0)),
        ] {
            assert_eq!(episode_to_play(episodes), expected, "{episodes:?}");
        }
    }
}
