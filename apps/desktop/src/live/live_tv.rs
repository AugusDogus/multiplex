//! The channel playing: its reports, and the tuner Plex holds for it.
use super::{
    Worker,
    playing::FAREWELL,
    timeline::{About, Report},
};
use crate::{net::Tuned, playback::TransportState};
use std::time::{Duration, Instant};

impl Worker {
    /// Keeps Plex told that the channel is being watched, paused or not.
    pub(super) fn channel_report(&self, tuned: &Tuned, state: TransportState) -> Report {
        let now = crate::net::now_ms();
        let program = crate::state::airing(&self.catalog.guide, &self.playing_key, now);
        let (time, duration) = program.map_or((0, 1), |program| {
            (
                now - program.starts_at_ms,
                program.ends_at_ms - program.starts_at_ms,
            )
        });
        let state = if state == TransportState::Paused {
            "paused"
        } else {
            "playing"
        };
        Report {
            session: self.session.clone(),
            about: About::Channel(tuned.clone()),
            state,
            position_ms: time,
            duration_ms: duration,
        }
    }

    /// Opens a channel that failed once more: one often plays the second time, once its tuner is
    /// ready. One lost again straight away is not coming back.
    pub(super) fn retune(&mut self) -> bool {
        const AGAIN: Duration = Duration::from_secs(30);
        if self.tuned.is_none() || self.retuned.is_some_and(|at| at.elapsed() < AGAIN) {
            return false;
        }
        self.retuned = Some(Instant::now());
        let mut items = self.catalog.shelves.iter().flat_map(|shelf| &shelf.items);
        let channel = items.find(|item| item.key() == self.playing_key).cloned();
        channel.is_some_and(|channel| self.load(&channel, None).is_ok())
    }

    pub(super) fn release_tuner(&mut self) {
        if let Some(tuned) = self.tuned.take() {
            let session = self.session.clone();
            self.reports.release(move || session.release(&tuned));
            self.reports.finish_within(FAREWELL);
        }
    }
}

#[cfg(test)]
mod tests {
    use crate::live::tests::{TestResult, with_fixture};

    #[test]
    fn a_channel_that_stops_hands_its_tuner_back() -> TestResult {
        with_fixture(|worker, fixture| {
            let mut items = worker.catalog.shelves.iter().flat_map(|shelf| &shelf.items);
            let channel = items.find(|item| item.key() == "305").cloned();
            let channel = channel.ok_or("no channel")?;
            let id = uuid::Uuid::new_v4();
            worker.tuned = worker.session.tune_channel(&worker.catalog, &channel, id)?;
            // The stream answers only to the name the channel was tuned with.
            let named = format!("X-Plex-Session-Identifier={id}");
            let stream = worker.tuned.as_ref().ok_or("not tuned")?.url.clone();
            assert!(stream.query().is_some_and(|query| query.contains(&named)));
            fixture.requests.try_iter().for_each(drop);
            worker.stop();
            let reports: Vec<_> = fixture
                .requests
                .try_iter()
                .filter(|request| request.starts_with("/:/timeline"))
                .collect();
            assert_eq!(reports.len(), 1, "{reports:?}");
            assert!(reports[0].contains("state=stopped") && reports[0].contains(&named));
            worker.stop();
            assert!(fixture.requests.try_iter().next().is_none());
            Ok(())
        })
    }
}
