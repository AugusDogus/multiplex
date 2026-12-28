//! What plays next: the titles the viewer lined up, then the following episode.
use super::{QueueEnd, Update, Worker};
use crate::net::{Error, Result};
use mpx_protocol::MediaItem;
use std::collections::VecDeque;

impl Worker {
    pub(super) fn play_next(&mut self) -> Result<()> {
        if self.room.is_some() {
            return Err(Error::Media);
        }
        if self.queue.is_empty() {
            let next = self.details.next.clone().ok_or(Error::Media)?;
            self.load(&next, false)
        } else {
            self.load_queued(0)
        }
    }

    /// Loads a queued title, passing over the ones before it. If it cannot start, the queue stays
    /// as it was.
    fn load_queued(&mut self, place: usize) -> Result<()> {
        let item = self.queue.get(place).cloned().ok_or(Error::Media)?;
        let mut rest = self.queue.clone();
        rest.drain(..=place);
        self.load_from(&item, rest)
    }

    /// Loads a title with `queue` behind it.
    pub(super) fn load_from(&mut self, item: &MediaItem, queue: VecDeque<MediaItem>) -> Result<()> {
        let before = std::mem::replace(&mut self.queue, queue);
        let result = self.load(item, false);
        if result.is_err() {
            self.queue = before;
        }
        result
    }

    pub(super) fn enqueue(&mut self, item: MediaItem, end: QueueEnd) -> Result<()> {
        if self.player.is_none() || self.room.is_some() {
            return Err(Error::Media);
        }
        match end {
            QueueEnd::Next => self.queue.push_front(item),
            QueueEnd::Last => self.queue.push_back(item),
        }
        self.show_queue();
        (self.send)(Update::Status(
            match end {
                QueueEnd::Next => "Will play next",
                QueueEnd::Last => "Added to queue",
            }
            .into(),
        ));
        Ok(())
    }

    pub(super) fn show_queue(&self) {
        (self.send)(Update::Queue(self.queue.iter().cloned().collect()));
    }

    /// Whether the title at this place in the queue is the one with this key.
    pub(super) fn queued(&self, place: usize, key: &str) -> bool {
        self.queue.get(place).is_some_and(|item| item.key() == key)
    }

    pub(super) fn play_queued(&mut self, place: usize, key: &str) -> Result<()> {
        if self.room.is_some() || !self.queued(place, key) {
            return Err(Error::Media);
        }
        self.load_queued(place)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::live::{
        Command,
        tests::{TestResult, films, with_fixture},
    };

    #[test]
    fn a_title_that_cannot_start_leaves_the_queue_alone() -> TestResult {
        with_fixture(|worker, _| {
            let [first, mut broken] = films(worker)?;
            if let MediaItem::Movie(movie) = &mut broken {
                movie.server_machine_id = "a server that is not connected".into();
            }
            worker.queue = [first.clone(), broken.clone()].into();
            let waiting = |worker: &Worker| -> Vec<String> {
                worker.queue.iter().map(|i| i.key().to_owned()).collect()
            };
            let before = waiting(worker);
            assert!(
                worker
                    .handle(Command::PlayQueued(1, before[1].clone()))
                    .is_err()
            );
            assert_eq!(waiting(worker), before);
            let play = Command::Play(Box::new(broken.clone()));
            assert!(worker.handle(play).is_err());
            assert_eq!(waiting(worker), before);
            worker.queue = [broken.clone(), first].into();
            assert!(worker.handle(Command::Next).is_err());
            assert_eq!(worker.queue.len(), 2);
            worker.queue.clear();
            worker.details.next = Some(Box::new(broken));
            assert!(worker.handle(Command::Next).is_err());
            assert!(worker.details.next.is_some());
            assert!(worker.player.is_some());
            Ok(())
        })
    }

    #[test]
    fn removing_a_queued_title_twice_keeps_the_one_after_it() -> TestResult {
        with_fixture(|worker, _| {
            let [first, second] = films(worker)?;
            worker.queue = [first.clone(), second.clone()].into();
            // Both clicks land before the first answer redraws the list.
            worker.handle(Command::Unqueue(0, first.key().into()))?;
            worker.handle(Command::Unqueue(0, first.key().into()))?;
            assert_eq!(worker.queue.len(), 1);
            assert_eq!(worker.queue[0].key(), second.key());
            // Nor does a late press play the title that moved up into its place.
            let late = Command::PlayQueued(0, first.key().into());
            assert!(worker.handle(late).is_err());
            assert_eq!(worker.queue.len(), 1);
            Ok(())
        })
    }

    #[test]
    fn the_queue_keeps_its_order_and_gives_way_to_the_following_episode() -> TestResult {
        with_fixture(|worker, _fx| {
            let shelves = &worker.catalog.shelves;
            let titles: Vec<_> = shelves.iter().flat_map(|s| s.items.clone()).collect();
            let [first, second, ..] = &titles[..] else {
                return Err("the fixture catalog needs two titles".into());
            };
            let keys = |worker: &Worker| -> Vec<String> {
                worker.queue.iter().map(|i| i.key().to_owned()).collect()
            };
            let queue = |item: &MediaItem, end| Command::Queue(Box::new(item.clone()), end);
            worker.details.next = Some(Box::new(first.clone()));
            worker.handle(queue(first, QueueEnd::Last))?;
            worker.handle(queue(second, QueueEnd::Next))?;
            assert_eq!(keys(worker), [second.key(), first.key()]);
            assert!(
                worker
                    .handle(Command::PlayQueued(2, first.key().into()))
                    .is_err()
            );
            worker.handle(Command::Unqueue(0, second.key().into()))?;
            assert_eq!(keys(worker), [first.key()]);
            worker.handle(Command::Unqueue(0, first.key().into()))?;
            assert!(keys(worker).is_empty() && worker.details.next.is_some());
            Ok(())
        })
    }
}
