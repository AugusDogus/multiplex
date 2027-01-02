//! Watch Together: rooms, invitations, the lobby and the seats in it.
use super::{DesktopState, Load, Menu, Panel, Screen};
use crate::{
    artwork::{ArtRequest, ArtSlot, ArtSource},
    live::{Command, Flow},
    metadata::Metadata,
};
use mpx_core_rs::{LobbyMachine, SyncplayEvent, SyncplayMachine, SyncplayOutcome};
use mpx_protocol::{
    ClientCapabilities, DriftConfig, LobbyStartPolicy, MediaItem, MediaKind, Participant,
    TierProfile,
};
use std::{
    collections::{BTreeMap, HashMap},
    sync::Arc,
};

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum RoomPhase {
    Offline,
    Connecting,
    Reconnecting,
    Lobby,
    Started,
}

/// Live Watch Together session state backed by `mpx-core-rs` state machines.
#[derive(Clone)]
pub struct WatchTogetherState {
    pub phase: RoomPhase,
    pub room_id: String,
    pub room_title: String,
    pub participants: Vec<Participant>,
    pub syncplay: SyncplayMachine,
    pub lobby: LobbyMachine,
    /// Every connection in the room by its name, with the account it belongs to. One person can be
    /// here on several devices, and has one seat.
    pub connections: BTreeMap<String, Connection>,
    /// Plex user id of this desktop's seat, used for host-only controls.
    pub local_user_id: u64,
    pub last_drift_ms: i64,
    pub clock_ms: u64,
    /// Everybody comes from the episode before, and the room starts by itself: no lobby in between.
    pub arriving: bool,
    /// Whether the picture stands still for data.
    pub stands: bool,
}

#[derive(Clone, Debug)]
pub struct Connection {
    pub user_id: u64,
    /// `None` until it has said so or not.
    pub is_ready: Option<bool>,
}

impl WatchTogetherState {
    #[must_use]
    pub fn demo() -> Self {
        let participants = vec![
            Participant {
                plex_user_id: 1001,
                display_name: String::from("Augie"),
                device_id: String::from("rune-desktop-linux"),
                is_host: true,
                is_present: true,
                is_ready: true,
                capabilities: ClientCapabilities {
                    tier: TierProfile::Tier1,
                    ..ClientCapabilities::default()
                },
                reported_position_ms: 1_845_000,
                paused: false,
            },
            Participant {
                plex_user_id: 1002,
                display_name: String::from("Maya"),
                device_id: String::from("apple-tv-4k"),
                is_host: false,
                is_present: true,
                is_ready: true,
                capabilities: ClientCapabilities {
                    tier: TierProfile::Tier2,
                    ..ClientCapabilities::default()
                },
                reported_position_ms: 1_845_014,
                paused: false,
            },
            Participant {
                plex_user_id: 1003,
                display_name: String::from("Kenji"),
                device_id: String::from("gc-livingroom"),
                is_host: false,
                is_present: true,
                is_ready: true,
                capabilities: ClientCapabilities {
                    can_create_room: false,
                    can_host_control: false,
                    supports_episode_rotation: true,
                    tier: TierProfile::Tier4,
                },
                reported_position_ms: 1_844_992,
                paused: false,
            },
        ];

        let mut lobby = LobbyMachine::new(
            LobbyStartPolicy::AllInvitedPresent,
            1001,
            [1001, 1002, 1003],
        );
        lobby.set_presence(1001, true, 10_000);
        lobby.set_presence(1002, true, 10_400);
        lobby.set_presence(1003, true, 10_800);

        let syncplay = SyncplayMachine::new(
            "rune-desktop-linux",
            12,
            false,
            1_845_000,
            12_000,
            DriftConfig::default(),
        );

        Self {
            phase: RoomPhase::Started,
            room_id: String::from("wt-multiplex-cinema-01"),
            room_title: String::from("Friday Night Cinema"),
            participants,
            syncplay,
            lobby,
            connections: BTreeMap::new(),
            local_user_id: 1001,
            last_drift_ms: 14,
            clock_ms: 12_000,
            arriving: false,
            stands: false,
        }
    }

    pub fn is_host(&self) -> bool {
        self.participants
            .iter()
            .any(|p| p.is_host && p.plex_user_id == self.local_user_id)
    }

    /// Anyone in the lobby may start, as in Plex's own apps, and nobody is waited for. Only the
    /// room itself has to have said where it is.
    pub fn can_start(&self) -> bool {
        let has_room_state = self.syncplay.snapshot().last_sender_device_id.is_some();
        self.phase == RoomPhase::Lobby && has_room_state
    }

    pub fn sync_status(&self) -> &'static str {
        match self.phase {
            RoomPhase::Offline => "Offline",
            RoomPhase::Lobby if self.arriving => "Starts when the others are here",
            RoomPhase::Connecting | RoomPhase::Reconnecting => "Connecting",
            _ if self.syncplay.authority() == mpx_core_rs::Authority::Claimed => "Catching up",
            _ if self.syncplay.snapshot().paused => "Paused",
            // Whatever the room last said, nobody is in step with a picture that stands still.
            _ if self.stands => "Catching up",
            _ if self.last_drift_ms.unsigned_abs() > DriftConfig::default().soft_threshold_ms => {
                "Catching up"
            }
            _ => "In sync",
        }
    }

    /// Applies a local play/pause toggle through [`SyncplayMachine`].
    pub fn toggle_play_pause(&mut self, position_ms: u64) -> SyncplayOutcome {
        self.clock_ms = self.clock_ms.saturating_add(100);
        let paused = self.syncplay.snapshot().paused;
        let event = if paused {
            SyncplayEvent::LocalPlay {
                now_ms: self.clock_ms,
                position_ms,
            }
        } else {
            SyncplayEvent::LocalPause {
                now_ms: self.clock_ms,
                position_ms,
            }
        };
        self.syncplay.apply(event)
    }

    /// Applies a local seek through [`SyncplayMachine`].
    pub fn local_seek(&mut self, position_ms: u64) -> SyncplayOutcome {
        self.clock_ms = self.clock_ms.saturating_add(100);
        self.syncplay.apply(SyncplayEvent::LocalSeek {
            now_ms: self.clock_ms,
            position_ms,
        })
    }
}

/// Who a Watch Together invitation is for.
pub(crate) enum InviteTo {
    /// A new room for this title.
    NewRoom(Box<MediaItem>),
    /// The room already open.
    OpenRoom,
}

impl DesktopState {
    pub(crate) fn submit_room(&mut self) {
        if let Panel::JoinRoom(edit) = &self.panel {
            let text = edit.text.trim();
            let text = text.to_owned();
            self.join_room(&text);
        }
    }

    /// Joins a room by its ID or its whole invite link.
    pub fn join_room(&mut self, room: &str) {
        let id = crate::net::room_url_id(room).unwrap_or_else(|_| room.to_owned());
        if !id.is_empty() {
            self.panel = Panel::Closed;
            self.send(Command::Join(id));
        }
    }

    pub(crate) fn in_room(&self) -> bool {
        !self.room.room_id.is_empty()
    }

    /// Whether a room is open but has not started, so its lobby stands in for the player.
    pub(crate) fn in_lobby(&self) -> bool {
        self.in_room()
            && !self.room.arriving
            && matches!(self.room.phase, RoomPhase::Connecting | RoomPhase::Lobby)
    }

    /// Tells the worker when the player of a room comes on screen or goes: whoever closed it is not
    /// taken along to the next episode.
    pub(super) fn tell_watching(&mut self) {
        let watching = self.in_room() && self.player_open();
        if self.told_watching != watching {
            self.told_watching = watching;
            self.send_online(Command::Watching(watching));
        }
    }

    /// The next episode of the room, when the others have gone on without this viewer.
    pub(crate) fn others_went_on_to(&self) -> Option<&MediaItem> {
        let next = self.cinema.details.next.as_deref();
        next.filter(|_| self.in_room() && self.cinema.next_episode.have_gone && !self.player_open())
    }

    /// Goes after the others, or on with them before the episode ends.
    pub(crate) fn follow_others(&mut self) {
        self.send(Command::Next);
    }

    pub(super) fn show_lobby(&mut self) {
        self.pages.clear();
        self.panel = Panel::Closed;
        self.screen = Screen::Rooms;
    }

    pub fn show_invitations(&mut self, rooms: Vec<crate::net::Room>) {
        // The list refreshes by itself, which must not move the selection off a room still there.
        let selected = self.rooms().get(self.invitation_cursor).map(|r| &r.id);
        let kept = selected.and_then(|id| rooms.iter().position(|r| r.id == *id));
        self.invitation_cursor =
            kept.unwrap_or(self.invitation_cursor.min(rooms.len().saturating_sub(1)));
        self.invitations = Some(rooms);
    }

    /// Reads the friends once somebody else is on screen. Without them people keep their initials.
    pub(super) fn load_faces(&mut self) {
        let is_company = self.rooms().iter().any(|room| room.users.len() > 1)
            || self.room.participants.len() > 1;
        if self.faces.is_none() && is_company {
            self.faces = Some(HashMap::new());
            self.send(Command::Faces);
        }
    }

    pub(super) fn keep_faces(&mut self, friends: &[crate::net::User]) {
        self.faces = Some(
            friends
                .iter()
                .filter_map(|friend| Some((friend.id, friend.thumb.clone()?)))
                .collect(),
        );
    }

    /// Profile picture of the viewer or a friend.
    #[must_use]
    pub(crate) fn face_of(&self, user: u64) -> Option<&str> {
        match &self.account {
            Some(account) if account.id == user => account.thumb.as_deref(),
            _ => self.faces.as_ref()?.get(&user).map(String::as_str),
        }
    }

    /// Fills the friend picker. It may have been closed while the list was on its way.
    pub fn show_friends(&mut self, mut found: Vec<crate::net::User>) {
        let Panel::Friends { users, to, .. } = &mut self.panel else {
            return;
        };
        if matches!(to, InviteTo::OpenRoom) {
            let seats = &self.room.participants;
            found.retain(|u| !seats.iter().any(|p| p.plex_user_id == u.id));
        }
        *users = Some(found);
    }

    pub(crate) fn toggle_friend(&mut self, id: u64) {
        if let Panel::Friends { selected, .. } = &mut self.panel
            && !selected.remove(&id)
        {
            selected.insert(id);
        }
    }

    pub(crate) fn clear_friends(&mut self) {
        if let Panel::Friends { selected, .. } = &mut self.panel {
            selected.clear();
        }
    }

    pub(crate) fn invite_selected(&mut self) {
        // The dialog stays until the lobby opens, so a room that fails keeps the choice made.
        if let Panel::Friends {
            selected,
            to: InviteTo::NewRoom(item),
            ..
        } = &self.panel
        {
            let (item, users) = ((**item).clone(), selected.iter().copied().collect());
            self.create_room(item, users);
            return;
        }
        let Panel::Friends {
            users,
            selected,
            to,
        } = std::mem::take(&mut self.panel)
        else {
            return;
        };
        match to {
            InviteTo::OpenRoom if self.room.is_host() && !selected.is_empty() => {
                self.send(Command::Invite(
                    self.room.room_id.clone(),
                    users
                        .unwrap_or_default()
                        .into_iter()
                        .filter(|u| selected.contains(&u.id))
                        .collect(),
                ));
            }
            InviteTo::NewRoom(_) | InviteTo::OpenRoom => {}
        }
    }

    pub(super) fn create_room(&mut self, item: MediaItem, users: Vec<u64>) {
        self.status.clear();
        self.send(Command::Create(Box::new(item), users));
        self.creating_room = self.status.is_empty();
    }

    /// Watch Together from a tile. Which episode a show goes on with is read first, if it is not
    /// known yet.
    pub(crate) fn watch_together_later(&mut self, item: &Metadata) {
        match self.play_target(&item.rating_key).cloned() {
            Some(target) => self.watch_together(Some(target)),
            None => {
                self.together_with = Some(item.rating_key.clone());
                self.load_item(item);
            }
        }
    }

    /// Whether this title is read to pick friends for it.
    pub(crate) fn is_opening_together(&self, key: &str) -> bool {
        self.together_with.as_deref() == Some(key)
    }

    /// Goes on with [`Self::watch_together_later`] once the title is here.
    pub(super) fn together_arrived(&mut self, key: &str) {
        if self.together_with.as_deref() != Some(key) {
            return;
        }
        self.together_with = None;
        if let Some(target) = self.play_target(key).cloned() {
            return self.watch_together(Some(target));
        }
        let Some(view) = self.item_view(key) else {
            return;
        };
        let title = &view.page.item.title;
        self.status = match &view.load {
            Load::Failed(why) => format!("{title} could not be opened together. {why}"),
            Load::Loading | Load::Ready => format!("{title} has nothing to watch together yet."),
        };
    }

    /// What plays, when it can become a room: a film or an episode that its server can give others.
    pub(crate) fn playing_to_share(&self) -> Option<MediaItem> {
        let (_, tel) = self.player.as_ref()?;
        let has_stopped = matches!(self.cinema.flow, Flow::Stopped(_));
        if self.in_room() || self.is_offline() || has_stopped || !self.video_settings_available() {
            return None;
        }
        let item = self.cinema.details.item.as_deref()?;
        let item = (item.rating_key == tel.media_key).then(|| item.clone())?;
        item.playable(self.machine_id.as_deref()?)
    }

    /// What the keys for a new room are about: the title in the player, or the one on the page.
    pub(super) fn room_target(&self) -> Option<MediaItem> {
        if self.player_open() {
            return self.playing_to_share();
        }
        self.featured_item().cloned()
    }

    /// Watch Together on a title: pick friends, then wait in the room's lobby. What plays already
    /// goes on in its room instead. A room that is already open comes back to the front.
    pub(crate) fn watch_together(&mut self, item: Option<MediaItem>) {
        if self.in_room() {
            self.expand_player();
            return;
        }
        match item {
            Some(item @ (MediaItem::Movie(_) | MediaItem::Tv(_))) => {
                self.pick_friends(InviteTo::NewRoom(Box::new(item)))
            }
            _ => self.status = "Choose a movie or episode first.".into(),
        }
    }

    pub fn invite_friends(&mut self) {
        self.pick_friends(InviteTo::OpenRoom);
    }

    /// Opens the friend picker at once and fills it when Plex answers.
    fn pick_friends(&mut self, to: InviteTo) {
        self.status.clear();
        self.panel = Panel::Friends {
            users: None,
            selected: Default::default(),
            to,
        };
        self.send(Command::Friends);
        if !self.status.is_empty() {
            self.panel = Panel::Closed;
        }
    }

    pub(crate) fn is_creating_room(&self) -> bool {
        self.creating_room
    }

    /// Active Watch Together rooms loaded for Home and the Watch Together drawer.
    #[must_use]
    pub fn rooms(&self) -> &[crate::net::Room] {
        self.invitations.as_deref().unwrap_or(&[])
    }

    /// Rating key of the shelf title a room is watching, when it is on the connected server and
    /// loaded. Episodes resolve to their series, whose poster stands for the room.
    fn room_shelf_title(&self, room: &crate::net::Room) -> Option<(&str, MediaKind)> {
        let key = self.room_key(room)?;
        if let Some((tab, index)) = self.show_position(key) {
            return Some((&self.shelf_shows(tab)[index].key, MediaKind::Tv));
        }
        let library = self.shelves.iter().filter(|s| s.shelf_id != "recent");
        if let Some(item) = library
            .flat_map(|s| &s.items)
            .find(|item| item.key() == key)
        {
            return Some((item.key(), item.media_kind()));
        }
        self.shelves.iter().flat_map(|s| &s.items).find_map(|item| {
            let MediaItem::Tv(ep) = item else {
                return None;
            };
            let (tab, index) = (ep.rating_key == key)
                .then(|| self.show_position(&ep.series_rating_key))
                .flatten()?;
            Some((self.shelf_shows(tab)[index].key.as_str(), MediaKind::Tv))
        })
    }

    /// What kind of title a room is for, when this server has it.
    pub(crate) fn room_kind(&self, room: &crate::net::Room) -> MediaKind {
        self.room_shelf_title(room)
            .map_or(MediaKind::Movie, |(_, kind)| kind)
    }

    /// Rating key a room is watching. A room on another server has no key here: the same number
    /// names an unrelated title on this one.
    fn room_key<'a>(&self, room: &'a crate::net::Room) -> Option<&'a str> {
        crate::net::room_rating_key(&room.source_uri, self.machine_id.as_deref()?).ok()
    }

    /// The poster of what a room watches, or `None` until it is here.
    pub(crate) fn room_poster(&self, room: &crate::net::Room) -> Option<rune::Pixels> {
        let slot = ArtSlot::Tile;
        if let Some(poster) = self.art.loaded(&room.id, slot) {
            return Some(poster);
        }
        let Some((key, kind)) = self.room_shelf_title(room) else {
            let painted = || self.art.by_key(&room.id, MediaKind::Movie, slot);
            return (!self.is_live()).then(painted);
        };
        if !self.is_live() {
            return Some(self.art.by_key(key, kind, slot));
        }
        self.art.want(ArtRequest {
            key: key.into(),
            kind,
            slot,
            path: self.shelf_thumb(key)?.into(),
            source: ArtSource::Server,
        })
    }

    /// Whether what a room watches is on the server that is open.
    pub(crate) fn is_room_here(&self, room: &crate::net::Room) -> bool {
        self.room_key(room).is_some()
    }

    /// Where the poster of a title in a library is.
    fn shelf_thumb(&self, key: &str) -> Option<&str> {
        if let Some((tab, index)) = self.show_position(key) {
            return self.shelf_shows(tab)[index].thumb.as_deref();
        }
        let mut items = self.shelves.iter().flat_map(|s| &s.items);
        let item = items.find(|item| item.key() == key)?;
        crate::artwork::references(item).thumb.as_deref()
    }

    pub(super) fn load_room_posters(&mut self) {
        let missing: Vec<_> = self
            .rooms()
            .iter()
            .filter(|room| self.room_shelf_title(room).is_none())
            .filter(|room| self.art.loaded(&room.id, ArtSlot::Tile).is_none())
            .filter_map(|room| Some((room.id.clone(), self.room_key(room)?.to_owned())))
            .collect();
        if !missing.is_empty() {
            self.send_online(Command::RoomPosters(
                Arc::downgrade(&self.rooms_request),
                missing,
            ));
        }
    }

    pub fn open_rooms(&mut self) {
        self.screen = Screen::Rooms;
        if self.room.room_id.is_empty() {
            self.refresh_rooms();
        }
        self.panel = Panel::Closed;
        self.pages.clear();
    }

    pub(crate) fn refresh_rooms(&mut self) {
        if self.server_name.is_some() && !self.is_offline() {
            self.rooms_request = Arc::new(());
            self.send(Command::Rooms(Arc::downgrade(&self.rooms_request)));
        }
    }

    /// Takes this account out of a room that is not open.
    pub(crate) fn leave_invitation(&mut self, id: String) {
        self.send(Command::LeaveListed(id));
    }

    pub(crate) fn join_invitation(&mut self, index: usize) {
        let Some(id) = self.rooms().get(index).map(|room| room.id.clone()) else {
            return;
        };
        if self.joining.as_ref() == Some(&id) {
            return;
        }
        self.status.clear();
        self.send(Command::Join(id.clone()));
        // A disconnected client reports through `status` and has nothing to wait for.
        if self.status.is_empty() {
            self.joining = Some(id);
        }
    }

    pub(crate) fn is_joining(&self, room: &crate::net::Room) -> bool {
        self.joining.as_ref() == Some(&room.id)
    }

    /// Joins or opens an active Watch Together room from the Home row.
    pub fn open_home_room(&mut self, index: usize) {
        self.join_invitation(index);
    }

    /// The local seat in the current Watch Together room, if this desktop has one.
    #[must_use]
    pub fn local_seat(&self) -> Option<&Participant> {
        self.room
            .participants
            .iter()
            .find(|p| p.plex_user_id == self.room.local_user_id)
    }

    /// Whether Start works: the room is there, and so is what this viewer would watch.
    #[must_use]
    pub fn room_can_start(&self) -> bool {
        self.room.can_start() && (self.player.is_some() || !self.is_live())
    }

    /// Start: plays the room for everyone in it, through SyncPlay.
    pub fn start_room(&mut self) {
        if !self.room_can_start() {
            return;
        }
        if self.is_live() {
            self.send(Command::Pause(false));
        } else if self.is_paused() {
            self.toggle_playback();
        }
    }

    /// Shows or hides Watch Together: the people in the room over a video, otherwise its page.
    pub fn toggle_room_panel(&mut self) {
        if self.is_offline() {
            return;
        }
        if self.player_open() {
            self.panel = match self.panel {
                Panel::Menu(Menu::Room) => Panel::Closed,
                _ => Panel::Menu(Menu::Room),
            };
        } else if self.screen == Screen::Rooms {
            self.open_home();
        } else {
            self.open_rooms();
        }
    }

    /// Whether Watch Together is on screen.
    pub fn is_room_visible(&self) -> bool {
        self.screen == Screen::Rooms || matches!(self.panel, Panel::Menu(Menu::Room))
    }
}

#[cfg(test)]
mod tests;
