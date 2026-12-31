//! A room in which nobody has a picture. Its clock runs on all the same, so that everybody would miss
//! what it passes. The rule is `standstill` in `spec/conformance/README.md`.
use crate::SyncplayMachine;

/// Shorter than this, everybody is only loading after a jump.
pub const STANDS_MS: u64 = 5_000;
/// Between two looks at the room, a difference of this much means that somebody moved it.
pub const MOVED_MS: u64 = 2_000;

/// The room at one moment.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Seen {
    at_ms: u64,
    position_ms: u64,
}

/// Whether anybody in the room has a picture, as far as they say.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct Standstill(Option<Nobody>);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
struct Nobody {
    /// When the last one lost the picture.
    since: Seen,
    last: Seen,
}

impl Standstill {
    /// After anything that was heard of the room. A seat counts as without a picture only when it said
    /// so: Plex's own apps say that they are ready once, and never take it back.
    #[must_use]
    pub fn next(
        self,
        seats: impl IntoIterator<Item = Option<bool>>,
        room: &SyncplayMachine,
        now_ms: u64,
    ) -> Self {
        let mut seats = seats.into_iter().peekable();
        let is_nobody = seats.peek().is_some() && seats.all(|ready| ready == Some(false));
        // A paused room waits by itself.
        if !is_nobody || room.snapshot().paused {
            return Self(None);
        }
        let last = Seen {
            at_ms: now_ms,
            position_ms: room.projected_position_ms(now_ms),
        };
        let goes_on = self.0.filter(|nobody| {
            let passed_ms = now_ms.saturating_sub(nobody.last.at_ms);
            let expected_ms = nobody.last.position_ms.saturating_add(passed_ms);
            last.position_ms.abs_diff(expected_ms) <= MOVED_MS
        });
        let since = goes_on.map_or(last, |nobody| nobody.since);
        Self(Some(Nobody { since, last }))
    }

    /// Where a client takes the room back to when its own server was gone and its picture is there
    /// again. `None` when somebody may have watched on: it joins them where the room is.
    #[must_use]
    pub fn goes_back_to(self, now_ms: u64) -> Option<u64> {
        let since = self.0?.since;
        (now_ms.saturating_sub(since.at_ms) >= STANDS_MS).then_some(since.position_ms)
    }
}
