//! Saved titles: the list, the one being fetched, and playing one without a server.
use super::{Cinema, DesktopState, FocusTarget, LibraryTab, Panel, Screen, TransportControl};
use crate::{
    artwork::ArtworkCache,
    downloads::{Control, Saved, Scope, Step, Wanted},
    in_window::{InWindowPlayer, LivePlayer},
    live::Command,
    metadata::{Kind, Metadata},
    playback::{PlaybackBackend, TransportState},
};
use mpx_protocol::MediaKind;

pub(super) struct LocalPlayback {
    /// The speed to return to when a press and hold ends.
    pub(super) held_rate: Option<f64>,
    pub(super) player: InWindowPlayer,
    pub(super) saved: Option<Saved>,
    checkpoint: std::time::Instant,
}

impl LocalPlayback {
    pub(super) fn checkpoint(&mut self) -> crate::net::Result<()> {
        self.checkpoint = std::time::Instant::now();
        if let Some(saved) = &mut self.saved {
            saved.checkpoint(&self.player.telemetry())?;
        }
        Ok(())
    }
}

impl Drop for LocalPlayback {
    fn drop(&mut self) {
        if let Err(e) = self.checkpoint() {
            eprintln!("{e}");
        }
    }
}

pub struct Transfer {
    pub wanted: Wanted,
    pub step: Step,
    pub control: Control,
}

/// One that did not arrive, and why.
pub struct Failed {
    pub wanted: Wanted,
    pub why: String,
}

type Verified = std::sync::mpsc::Receiver<(Saved, crate::net::Result<url::Url>)>;

#[derive(Default)]
pub struct Downloads {
    pub(super) scope: Option<Scope>,
    pub rows: Vec<Saved>,
    pub transfer: Option<Transfer>,
    pub failed: Vec<Failed>,
    /// The one that is about to play, by rating key.
    pub verifying: Option<(String, Verified)>,
    pub(crate) posters: ArtworkCache,
}

impl Downloads {
    /// Whether it is known whose they are, and so which there are.
    pub(crate) fn is_known(&self) -> bool {
        self.scope.is_some()
    }
}

impl DesktopState {
    pub(crate) fn play_download(&mut self, key: &str) {
        if self.downloads.verifying.is_some() {
            return;
        }
        let Some(saved) = self.downloads.rows.iter().find(|s| s.key == key).cloned() else {
            return;
        };
        if !self.room.room_id.is_empty() {
            self.status = "Leave Watch Together before playing a download.".into();
            return;
        }
        if self.player.is_some() {
            self.status = "Close the player before playing a download.".into();
            return;
        }
        let (tx, rx) = std::sync::mpsc::channel();
        let wake = self.wake.clone();
        self.downloads.verifying = Some((saved.key.clone(), rx));
        std::thread::spawn(move || {
            let result = saved.verified().map_err(Into::into);
            if tx.send((saved, result)).is_ok()
                && let Some(wake) = wake
            {
                wake();
            }
        });
    }

    pub(crate) fn delete_download(&mut self, key: &str) {
        if self.downloads.verifying.is_some() {
            return;
        }
        let playing = self.local.as_ref().and_then(|l| l.saved.as_ref());
        if playing.is_some_and(|saved| saved.key == key) {
            self.status = "Close this video before deleting it.".into();
            return;
        }
        if let Some(index) = self.downloads.rows.iter().position(|s| s.key == key) {
            match self.downloads.rows[index].delete() {
                Ok(()) => {
                    self.downloads.rows.remove(index);
                }
                Err(e) => self.status = e.to_string(),
            }
        }
    }

    pub(super) fn start_local(
        &mut self,
        title: String,
        url: url::Url,
        saved: Option<Saved>,
    ) -> crate::net::Result<()> {
        self.cinema = Cinema::default();
        if let Some(wake) = &self.wake {
            self.cinema.surface.set_waker(wake.clone());
        }
        let mut player = InWindowPlayer::new(self.cinema.surface.clone())?;
        player.audio(self.volume, self.muted);
        player.load(
            url.as_str(),
            saved.as_ref().map_or(MediaKind::Movie, |s| s.kind),
            saved.as_ref().map_or(0, |s| s.duration),
        )?;
        if let Some(s) = &saved
            && s.resume() > 0
        {
            player.seek_ms(s.resume())?;
        }
        self.player = Some((title, player.telemetry()));
        self.local = Some(Box::new(LocalPlayback {
            held_rate: None,
            player,
            saved,
            checkpoint: std::time::Instant::now(),
        }));
        self.docked = false;
        self.show_transport_overlay = true;
        self.status.clear();
        self.panel = Panel::Closed;
        self.focus = FocusTarget::Transport(TransportControl::PlayPause);
        Ok(())
    }

    pub(super) fn close_local(&mut self) {
        if let Some(mut local) = self.local.take() {
            if let Err(e) = local.checkpoint() {
                self.status = e.to_string();
            }
            if let Some(saved) = local.saved.take()
                && let Some(row) = self
                    .downloads
                    .rows
                    .iter_mut()
                    .find(|s| s.key == saved.key && s.scope == saved.scope)
            {
                *row = saved;
            }
        }
        self.player = None;
        self.cinema = Cinema::default();
        self.show_transport_overlay = false;
        self.panel = if self.sign_in.is_some() && !self.is_arriving() {
            Panel::Downloads
        } else {
            Panel::Closed
        };
        self.sync_downloads();
    }

    pub(super) fn sync_downloads(&mut self) {
        if self.server_name.is_none() {
            return;
        }
        let pending: Vec<_> = self
            .downloads
            .rows
            .iter()
            .filter(|s| {
                s.pending()
                    && !self
                        .local
                        .as_ref()
                        .and_then(|l| l.saved.as_ref())
                        .is_some_and(|playing| playing.key == s.key)
            })
            .cloned()
            .collect();
        if !pending.is_empty() {
            self.send_online(Command::Sync(pending));
        }
    }

    pub(super) fn poll_local(&mut self) -> bool {
        if let Some((saved, result)) = self
            .downloads
            .verifying
            .as_ref()
            .and_then(|(_, rx)| rx.try_recv().ok())
        {
            self.downloads.verifying = None;
            if self.player.is_none()
                && self.downloads.scope.as_ref() == Some(&saved.scope)
                && let Err(e) =
                    result.and_then(|url| self.start_local(saved.title.clone(), url, Some(saved)))
            {
                self.status = e.to_string();
            }
            return true;
        }
        let Some(local) = &mut self.local else {
            return false;
        };
        let was_ready = local.player.ready();
        if let Err(e) = local.player.tick(0) {
            self.close_local();
            self.status = e.to_string();
            return true;
        }
        let discovered = !was_ready && local.player.ready();
        if discovered {
            self.cinema.details.streams = local.player.local_streams();
            self.cinema.audio = self.cinema.details.selected_index(2).unwrap_or_default();
        }
        let caption = local.player.caption();
        let caption_changed = self.cinema.caption != caption;
        self.cinema.caption = caption;
        let tel = local.player.telemetry();
        if tel.state == TransportState::Idle && local.saved.is_some() {
            self.close_local();
            return true;
        }
        if local.checkpoint.elapsed() >= std::time::Duration::from_secs(5)
            && let Err(e) = local.checkpoint()
        {
            self.status = e.to_string();
        }
        if let Some((_, old)) = &mut self.player {
            let changed = discovered
                || caption_changed
                || old.position_ms != tel.position_ms
                || old.state != tel.state;
            *old = tel;
            return changed;
        }
        false
    }

    /// Opens the page of a saved title, or plays it where there is no page to open.
    pub(crate) fn open_download(&mut self, key: &str) {
        let rows = &self.downloads.rows;
        let Some(saved) = rows.iter().find(|s| s.key == key) else {
            return;
        };
        if self.sign_in.is_some() || !self.is_online() {
            return self.play_download(key);
        }
        let kind = if saved.kind == MediaKind::Tv {
            Kind::Episode
        } else {
            Kind::Movie
        };
        let mut item = Metadata::named(kind, &saved.key, &saved.title);
        item.duration = Some(saved.duration);
        self.open_metadata(&item);
    }

    pub(crate) fn download_again(&mut self, key: &str) {
        self.send(Command::DownloadAgain(key.to_owned()));
    }

    pub(crate) fn forget_download(&mut self, key: &str) {
        self.downloads
            .failed
            .retain(|failed| failed.wanted.key != key);
    }

    pub fn open_downloads(&mut self) {
        self.screen = Screen::Library(LibraryTab::Downloads);
        self.pages.clear();
        self.panel = Panel::Closed;
    }
}

#[cfg(test)]
mod tests;
