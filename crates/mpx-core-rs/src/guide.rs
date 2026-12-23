//! Where Live TV programs sit on a time grid.

const HOUR: u64 = 3600;

/// Whole hours shown by the guide, in Unix seconds.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct GuideWindow {
    pub start: u64,
    pub end: u64,
}

/// A span of the grid, as fractions of its width.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct GuideSpan {
    pub left: f32,
    pub width: f32,
}

impl GuideWindow {
    /// The hour containing `now` on the viewer's clock, and the `hours - 1` after it.
    /// `utc_offset` is that clock's offset in seconds, which need not be whole hours.
    #[must_use]
    pub fn new(now: u64, utc_offset: i64, hours: u64) -> Self {
        let into_hour = (now as i64 + utc_offset).rem_euclid(HOUR as i64) as u64;
        let start = now.saturating_sub(into_hour);
        Self {
            start,
            end: start + hours * HOUR,
        }
    }

    /// Start of each hour column.
    pub fn hours(self) -> impl Iterator<Item = u64> {
        (self.start..self.end).step_by(HOUR as usize)
    }

    /// The visible part of a program, or `None` when none of it is in the window.
    #[must_use]
    pub fn place(self, begins: u64, ends: u64) -> Option<GuideSpan> {
        let (from, to) = (begins.max(self.start), ends.min(self.end));
        (from < to).then(|| GuideSpan {
            left: self.fraction(from),
            width: self.fraction(to) - self.fraction(from),
        })
    }

    /// Position of the now line, while the window contains it.
    #[must_use]
    pub fn now(self, now: u64) -> Option<f32> {
        (self.start..self.end)
            .contains(&now)
            .then(|| self.fraction(now))
    }

    fn fraction(self, at: u64) -> f32 {
        let total = (self.end - self.start).max(1);
        (at - self.start) as f32 / total as f32
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    type TestResult = Result<(), Box<dyn std::error::Error>>;

    #[test]
    fn the_window_starts_on_the_viewers_hour() {
        let now = 10 * HOUR + 600;
        let utc = GuideWindow::new(now, 0, 4);
        assert_eq!((utc.start, utc.end), (10 * HOUR, 14 * HOUR));
        assert_eq!(utc.hours().count(), 4);
        // India is five and a half hours ahead, so its hour began at 09:30 UTC.
        let india = GuideWindow::new(now, 19_800, 4);
        assert_eq!(india.start, 10 * HOUR - 1800);
        assert_eq!(GuideWindow::new(now, -19_800, 4).start, 10 * HOUR - 1800);
    }

    #[test]
    fn programs_are_clipped_to_the_window() -> TestResult {
        let window = GuideWindow::new(4 * HOUR, 0, 4);
        let half = window.place(4 * HOUR, 6 * HOUR).ok_or("not on the grid")?;
        assert_eq!((half.left, half.width), (0.0, 0.5));
        let started = window.place(HOUR, 5 * HOUR).ok_or("not on the grid")?;
        assert_eq!((started.left, started.width), (0.0, 0.25));
        let running_over = window.place(7 * HOUR, 20 * HOUR).ok_or("not on the grid")?;
        assert_eq!((running_over.left, running_over.width), (0.75, 0.25));
        assert!(window.place(HOUR, 4 * HOUR).is_none());
        assert!(window.place(8 * HOUR, 9 * HOUR).is_none());
        assert!(window.place(5 * HOUR, 5 * HOUR).is_none());
        Ok(())
    }

    #[test]
    fn the_now_line_leaves_with_its_hour() {
        let window = GuideWindow::new(4 * HOUR, 0, 4);
        assert_eq!(window.now(5 * HOUR), Some(0.25));
        assert_eq!(window.now(8 * HOUR), None);
        assert_eq!(window.now(HOUR), None);
    }
}
