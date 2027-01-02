//! The player: opening, docking and closing it, its transport, volume and settings.
use super::{DesktopState, FocusTarget, Load, Mode, Panel, RoomPhase, Screen};
use crate::{
    catalog::PlaybackDetails,
    in_window::Setting,
    live::{Card, Command, Flow, NextEpisode},
    metadata::{Kind, Metadata},
    playback::{PlaybackBackend, SeekTarget, TransportState},
};
use mpx_protocol::{MediaItem, MediaKind};
use rune::Key;
use std::sync::Arc;

/// How far the skip buttons, arrow keys and scrubber steps move, shared with Web.
pub const SKIP_MS: i64 = 10_000;

/// What was asked to play before it was known what that is.
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) enum PlaysLater {
    /// The title whose page is open, by rating key.
    Title(String),
    /// The collection or playlist that is open.
    List,
    Shuffled,
}

/// Focusable controls in the bottom Transport overlay.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TransportControl {
    PlayPause,
    SeekBack,
    SeekForward,
    ToggleMute,
    ToggleRoom,
}

impl TransportControl {
    pub const ALL: [Self; 5] = [
        Self::SeekBack,
        Self::PlayPause,
        Self::SeekForward,
        Self::ToggleMute,
        Self::ToggleRoom,
    ];

    #[must_use]
    pub const fn key(self) -> &'static str {
        match self {
            Self::PlayPause => "transport-play-pause",
            Self::SeekBack => "transport-seek-back",
            Self::SeekForward => "transport-seek-forward",
            Self::ToggleMute => "transport-mute",
            Self::ToggleRoom => "transport-toggle-room",
        }
    }

    #[must_use]
    pub const fn label(self) -> &'static str {
        match self {
            Self::PlayPause => "Play or Pause",
            Self::SeekBack => "Skip back 10 seconds",
            Self::SeekForward => "Skip forward 10 seconds",
            Self::ToggleMute => "Mute or Unmute",
            Self::ToggleRoom => "Toggle Watch Together Room",
        }
    }
}

/// One pane of the player's settings menu.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PlayerPane {
    Root,
    Quality,
    Speed,
    Audio,
    Subtitles,
    /// What plays next, from a button of its own.
    Queue,
}

#[derive(Default)]
pub(crate) struct Cinema {
    pub surface: rune::NativeSurface,
    pub(super) revision: u64,
    pub details: PlaybackDetails,
    pub audio: i32,
    pub subtitle: Option<i32>,
    pub quality: crate::quality::Quality,
    pub external: Option<u64>,
    /// Whether the server has to convert this title, whatever its subtitles are.
    pub converted: bool,
    pub caption: Option<String>,
    /// What plays next: the rest of an album, and what the viewer queued. It plays before the
    /// following episode, whatever Auto Play says.
    pub queue: Vec<MediaItem>,
    /// Whether the video is being held to play at double speed.
    pub holding: bool,
    /// When the open channel's stream began, once it shows a picture.
    pub(super) live_since_ms: Option<u64>,
    /// How the room goes on to its next episode.
    pub next_episode: NextEpisode,
    pub flow: Flow,
    /// Whether the viewer asked for the stream again and has no answer yet.
    pub is_reopening: bool,
    activity: Option<std::time::Instant>,
}

impl Cinema {
    /// The title that plays when this one ends, if anything starts by itself.
    pub(crate) fn next(&self, auto_play: bool) -> Option<&MediaItem> {
        let following = self.details.next.as_deref().filter(|_| auto_play);
        self.queue.first().or(following)
    }

    /// What a room goes on with, while its card is up.
    pub(crate) fn offered_to_room(
        &self,
        tel: &crate::playback::PlaybackTelemetry,
    ) -> Option<&MediaItem> {
        let is_up = match self.next_episode.card {
            Card::Offered => self.details.is_ending(tel),
            Card::Dismissed => false,
            Card::Opening => true,
        };
        self.details.next.as_deref().filter(|_| is_up)
    }

    pub(super) fn apply_setting(&mut self, setting: Setting) {
        match setting {
            Setting::Audio(i) => self.audio = i,
            Setting::Subtitle(i) => {
                self.subtitle = i;
                self.external = None;
            }
            Setting::External(id) => {
                self.external = Some(id);
                self.subtitle = None;
            }
            Setting::Speed(_) => (),
            Setting::Quality(h) => self.quality = h,
        }
    }
    pub(crate) fn new(surface: rune::NativeSurface, details: PlaybackDetails) -> Self {
        Self {
            surface,
            audio: details.selected_index(2).unwrap_or_default(),
            subtitle: details.selected_index(3),
            external: details
                .selected(3)
                .filter(|s| s.key.is_some())
                .map(|s| s.id),
            details,
            ..Default::default()
        }
    }
}

/// The speed a press and hold plays at.
pub(super) const HOLD_RATE: f64 = 2.0;

impl DesktopState {
    /// Whether the player fills the window, rather than being closed, docked under the library or
    /// waiting in a lobby.
    pub(crate) fn player_open(&self) -> bool {
        self.player.is_some() && !self.docked && !self.in_lobby()
    }

    /// Whether a bar under the page leads back to a player or lobby that is still open.
    pub(crate) fn is_docked(&self) -> bool {
        self.player.is_some()
            && !self.player_open()
            && !(self.in_lobby() && self.screen == Screen::Rooms)
    }

    /// Leaves the player. A Watch Together room outlives it: only Leave ends that.
    pub(crate) fn close_player(&mut self) {
        if self.in_room() {
            self.minimize_player();
        } else {
            self.send(Command::Close);
        }
    }

    /// Whether this title was asked to play and has not answered yet.
    pub(crate) fn is_starting(&self, key: &str) -> bool {
        self.starting.as_deref() == Some(key)
    }

    /// Asks for a stream again that was lost or does not come.
    pub(crate) fn reopen_stream(&mut self) {
        self.cinema.is_reopening = true;
        self.send(Command::Reopen);
    }

    /// Keeps playing in the bar under the library, so more can be found to queue.
    pub(crate) fn minimize_player(&mut self) {
        self.docked = true;
        self.tell_watching();
        self.show_transport_overlay = true;
        self.panel = Panel::Closed;
        self.focus = FocusTarget::HeroCta;
    }

    /// Returns to the player, or to the lobby while its room has not started.
    pub(crate) fn expand_player(&mut self) {
        self.docked = false;
        if self.in_lobby() {
            self.show_lobby();
        }
        self.tell_watching();
        self.reveal_controls();
    }

    /// Plays at double speed while the video is held. A room's clock sets the speed for everyone.
    pub(crate) fn hold(&mut self, on: bool) {
        if self.cinema.holding != on && !self.in_room() {
            self.cinema.holding = on;
            self.send(Command::Hold(on));
        }
    }

    pub(crate) fn reveal_controls(&mut self) {
        if self.player_open() {
            self.cinema.activity = Some(std::time::Instant::now());
            self.show_transport_overlay = true;
        }
    }

    pub(crate) fn video_settings_available(&self) -> bool {
        self.player
            .as_ref()
            .is_some_and(|(_, t)| matches!(t.media_kind, MediaKind::Movie | MediaKind::Tv))
    }

    pub(crate) fn fullscreen_key(&self, key: &Key) -> bool {
        self.player_open()
            && matches!(self.panel, Panel::Closed)
            && matches!(key,Key::Text(t) if t.eq_ignore_ascii_case("f"))
    }

    pub(super) fn update_chrome(&mut self) -> bool {
        let Some((_, tel)) = &self.player else {
            return false;
        };
        let previous = self.show_transport_overlay;
        if !self.player_open() {
            self.show_transport_overlay = true;
        } else if tel.state != TransportState::Playing
            || tel.media_kind == MediaKind::Music
            || !matches!(self.panel, Panel::Closed)
        {
            self.reveal_controls();
        } else if self
            .cinema
            .activity
            .get_or_insert_with(std::time::Instant::now)
            .elapsed()
            >= std::time::Duration::from_millis(3500)
        {
            self.show_transport_overlay = false;
        }
        previous != self.show_transport_overlay
    }

    pub fn quality(&self) -> crate::quality::Quality {
        self.cinema.quality
    }

    pub fn is_live(&self) -> bool {
        !matches!(self.mode, Mode::Demo)
    }

    /// Whether Play was pressed on the open title or list before it was known what plays.
    pub(crate) fn plays_later(&self, wanted: &PlaysLater) -> bool {
        self.plays_when_here.as_ref() == Some(wanted)
    }

    /// Goes on with a Play that had to wait, now that more of the page is here.
    pub(super) fn play_what_came(&mut self) {
        match self.plays_when_here.take() {
            Some(PlaysLater::Title(key)) => {
                let view = self.open_item();
                let Some(view) = view.filter(|view| view.page.item.rating_key == key) else {
                    return;
                };
                // The page says itself why it could not be read.
                let has_target = view.page.target.is_some();
                if has_target || view.load == Load::Loading {
                    self.play_selected();
                }
            }
            Some(PlaysLater::List) => self.play_list(),
            Some(PlaysLater::Shuffled) => self.shuffle_list(),
            None => {}
        }
    }

    pub fn play_selected(&mut self) {
        if self.is_live() {
            if let Some(view) = self.open_item() {
                if view.page.target.is_none()
                    && view.load == Load::Loading
                    && view.page.item.kind() != Kind::Artist
                {
                    let key = view.page.item.rating_key.clone();
                    self.plays_when_here = Some(PlaysLater::Title(key));
                    return;
                }
                match view.page.item.kind() {
                    Kind::Album => return self.play_album(),
                    Kind::Artist => {
                        let artist = view.page.item.rating_key.clone();
                        return self.play_artist(artist);
                    }
                    _ => {}
                }
            }
            if let Some(item) = self.featured_item().cloned() {
                self.play(item);
            }
        } else {
            self.select_tile(0, 0);
        }
    }

    /// The open album, from the song Play starts with.
    fn play_album(&mut self) {
        let Some(view) = self.open_item() else {
            return;
        };
        let first = view.page.target.as_deref().map(MediaItem::key);
        let songs = view.page.children.clone();
        let place = songs.iter().position(|s| Some(&*s.rating_key) == first);
        self.play_songs(&songs, place.unwrap_or_default());
    }

    /// Asks for every song of an artist. They play once they are here.
    fn play_artist(&mut self, artist: String) {
        self.songs_request = Arc::new(());
        let request = Arc::downgrade(&self.songs_request);
        self.send_online(Command::Songs(request, artist));
    }

    /// Whether the songs of the open artist are on their way.
    pub(crate) fn is_finding_songs(&self) -> bool {
        Arc::weak_count(&self.songs_request) > 0
    }

    pub(super) fn songs_arrived(&mut self, songs: crate::net::Result<Vec<Metadata>>) {
        match songs {
            Ok(songs) if songs.is_empty() => {
                self.status = "There are no songs to play here yet.".into();
            }
            Ok(songs) => self.play_songs(&songs, 0),
            Err(error) => self.status = error.to_string(),
        }
    }

    /// Plays the song at `place` in a list and goes on through the rest, in the bar under the page.
    pub(crate) fn play_songs(&mut self, songs: &[Metadata], place: usize) {
        let machine = self.machine_id.clone().unwrap_or_default();
        let wanted = songs.get(place).map(|song| song.rating_key.clone());
        let list: Vec<_> = songs
            .iter()
            .filter_map(|song| song.clone().playable(&machine))
            .collect();
        let place = list
            .iter()
            .position(|song| Some(song.key()) == wanted.as_deref());
        let Some(place) = place else {
            self.status =
                "This song cannot be played. Its file is in a format that Multiplex does not know."
                    .into();
            return;
        };
        self.panel = Panel::Closed;
        if self.in_room() {
            self.status = "Leave Watch Together before playing another title.".into();
            return;
        }
        // A player that is open stays open, and one that is a bar stays a bar.
        self.docked |= self.player.is_none() || !self.is_playing_music();
        self.starting = wanted.filter(|_| self.is_online());
        self.send(Command::PlaySongs(list, place));
    }

    pub(crate) fn is_playing_music(&self) -> bool {
        self.player
            .as_ref()
            .is_some_and(|(_, tel)| tel.media_kind == MediaKind::Music)
    }

    pub(crate) fn play(&mut self, item: MediaItem) {
        self.panel = Panel::Closed;
        if self.room.room_id.is_empty() {
            // Music plays in the bar under the page.
            self.docked = matches!(item, MediaItem::Music(_));
            // A server that is slow to answer is asked once, however often Play is pressed.
            if !self.is_starting(item.key()) {
                self.starting = self.is_online().then(|| item.key().to_owned());
                self.send(Command::Play(Box::new(item)));
            }
        } else if self
            .player
            .as_ref()
            .is_some_and(|(_, tel)| tel.media_key == item.key())
        {
            self.expand_player();
        } else {
            self.status = "Leave Watch Together before playing another title.".into();
        }
    }

    /// Toggles playback through both `SyncplayMachine` and `MockVideoSurface`.
    pub fn toggle_playback(&mut self) {
        if self.is_live() {
            if !self.room.room_id.is_empty() && self.room.phase != RoomPhase::Started {
                self.start_room();
                return;
            }
            self.send(Command::Toggle);
            return;
        }
        let pos = self.video.telemetry().position_ms;
        let outcome = self.room.toggle_play_pause(pos);
        if outcome.paused {
            let _ = self.video.pause();
        } else {
            let _ = self.video.play();
        }
    }

    /// Seeks playback relative to the current position and broadcasts via `SyncplayMachine`.
    pub fn seek_relative_ms(&mut self, delta_ms: i64) {
        self.seek(SeekTarget::Relative(delta_ms));
    }

    pub(crate) fn seek(&mut self, target: SeekTarget) {
        if self.is_live() {
            self.send(Command::Seek(target));
            return;
        }
        let Some(next) = target.resolve(&self.video.telemetry()) else {
            return;
        };
        let _ = self.video.seek_ms(next);
        let _ = self.room.local_seek(next);
    }

    #[must_use]
    pub fn audible_volume(&self) -> u8 {
        if self.muted { 0 } else { self.volume }
    }

    pub(super) fn toggle_mute(&mut self) {
        self.set_volume(if self.muted { self.volume } else { 0 });
    }

    /// Turns the volume by a wheel over the picture: a tenth for each notch, up being louder.
    /// `points` are a trackpad's, ten to the percent.
    pub(crate) fn scroll_volume(&mut self, notches: Option<f32>, points: f32) {
        let change = notches.map_or(points / 10.0, |n| n * 10.0);
        // However little a trackpad moves, it moves the volume.
        let change = change.clamp(-10.0, 10.0);
        let change = change.abs().ceil().copysign(change) as i32;
        let level = (i32::from(self.audible_volume()) + change).clamp(0, 100);
        self.set_volume(level as u8);
    }

    /// Keep the last audible level when the slider reaches silence.
    pub fn set_volume(&mut self, percent: u8) {
        if self.audible_volume() == percent {
            return;
        }
        if percent > 0 {
            self.volume = percent.min(100);
        }
        self.muted = percent == 0;
        if self.is_live() {
            self.send(Command::Audio {
                volume: self.volume,
                muted: self.muted,
            });
        } else {
            self.video.volume = self.volume;
            self.video.muted = self.muted;
        }
    }

    /// Returns whether playback is currently paused.
    #[must_use]
    /// Whether nothing moves. The player of a room can stand at the end of an episode.
    pub fn is_paused(&self) -> bool {
        let state = self.player.as_ref().map(|(_, tel)| tel.state);
        let state = state.unwrap_or_else(|| self.video.telemetry().state);
        state == TransportState::Paused || (state == TransportState::Idle && self.in_room())
    }
}

#[cfg(test)]
mod tests;
