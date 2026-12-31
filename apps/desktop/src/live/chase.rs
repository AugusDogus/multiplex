//! Keeping the player with a playing Watch Together room.
use super::room::correct;
use crate::{
    in_window::LivePlayer,
    playback::{PlaybackError, TransportState},
};
use mpx_core_rs::{SyncplayAction, SyncplayMachine, SyncplayOutcome};
use mpx_protocol::DriftConfig;
use std::time::Instant;

/// The furthest a jump aims ahead.
const MAX_LEAD_MS: u64 = 10_000;
/// The longest a picture is held. Landing further ahead than this, another jump is over sooner.
const MAX_HOLD_MS: u64 = 5_000;

/// How far ahead of the room to aim a jump, when the last one took `took_ms`. The room does not wait,
/// so a jump to where it is now lands behind. How long loading takes varies, so this aims a little
/// further than that: landing ahead costs a moment of holding the picture, landing behind costs
/// another jump. A player that is quick enough needs none of it.
fn lead_ms(took_ms: u64) -> u64 {
    if took_ms <= DriftConfig::default().hard_seek_threshold_ms {
        return 0;
    }
    (took_ms + (took_ms / 2).min(500)).min(MAX_LEAD_MS)
}

/// Carries out what a room says. A jump holds the picture where it lands until the room gets there.
/// The hold is this player's own: the room hears of no pause, and neither does the viewer.
#[derive(Default)]
pub(super) struct Chase {
    /// The room's own command. Ticks correct the player under the same one.
    command: Option<u64>,
    /// When the jump under way began, on the room's clock.
    jump: Option<u64>,
    held_until: Option<u64>,
    /// How long the last jump took.
    took_ms: u64,
    /// When the player began to open what the room watches, until it has.
    opened: Option<u64>,
}

impl Chase {
    /// Whether the picture stands still although everything to play is there.
    pub(super) fn is_holding(&self) -> bool {
        self.held_until.is_some()
    }

    pub(super) fn is_jumping(&self) -> bool {
        self.jump.is_some()
    }

    /// Ends a jump or a hold, before the viewer or the room does something else with the player.
    pub(super) fn end(&mut self, player: &mut dyn LivePlayer) -> Result<(), PlaybackError> {
        self.jump = None;
        self.held_until = None;
        player.hold(false)
    }

    /// The player opens a stream, and forgets what it was doing.
    pub(super) fn opens(&mut self, now_ms: u64) {
        self.jump = None;
        self.held_until = None;
        self.opened = Some(now_ms);
    }

    /// The room came to where the player is, so there is nothing to catch up with.
    pub(super) fn is_met(&mut self, player: &mut dyn LivePlayer) -> Result<(), PlaybackError> {
        self.opened = None;
        self.end(player)
    }

    /// The player opens where the room is, so this command is already carried out.
    pub(super) fn heard(&mut self, outcome: &SyncplayOutcome) {
        self.command = Some(outcome.command_id);
    }

    /// The viewer sent the player somewhere, and the room plays on from there.
    pub(super) fn sent(&mut self, now_ms: u64) {
        self.jump = Some(now_ms);
    }

    fn jump_to(
        &mut self,
        player: &mut dyn LivePlayer,
        room_ms: u64,
        now_ms: u64,
    ) -> Result<(), PlaybackError> {
        let end = player.telemetry().duration_ms.saturating_sub(500);
        let target = (room_ms + lead_ms(self.took_ms)).min(end.max(room_ms));
        self.held_until = None;
        player.hold(true)?;
        let action = SyncplayAction::HardSeek {
            target_position_ms: target,
            paused: false,
        };
        if let Err(error) = correct(player, &action) {
            player.hold(false)?;
            return Err(error);
        }
        self.jump = Some(now_ms);
        Ok(())
    }

    /// Does what the room asks for. `player_ms` is `None` while the player loads. Returns when a
    /// change of speed is to end.
    pub(super) fn follow(
        &mut self,
        player: &mut dyn LivePlayer,
        outcome: &SyncplayOutcome,
        player_ms: Option<u64>,
        now_ms: u64,
    ) -> Result<Option<Instant>, PlaybackError> {
        let is_correction = self.command.replace(outcome.command_id) == Some(outcome.command_id);
        let SyncplayAction::HardSeek {
            target_position_ms: room_ms,
            paused: false,
        } = outcome.action
        else {
            if outcome.paused {
                self.end(player)?;
            } else if self.is_jumping() || self.is_holding() {
                return Ok(None);
            }
            return correct(player, &outcome.action);
        };
        // `settle` jumps once the player has opened, to where the room is by then.
        if !player.ready() {
            player.hold(true)?;
            player.play()?;
            return Ok(None);
        }
        let drift = DriftConfig::default();
        // Going on after a pause, the player is there already. A seek would load that place again.
        if player.telemetry().state == TransportState::Paused
            && player_ms.is_some_and(|at| at.abs_diff(room_ms) <= drift.hard_seek_threshold_ms)
        {
            player.play()?;
            return Ok(None);
        }
        // Ahead under the same command, the room gets there by itself. That is exact and loads
        // nothing, unlike a seek back.
        if is_correction
            && let Some(ahead) = player_ms.and_then(|at| at.checked_sub(room_ms))
            && ahead <= MAX_HOLD_MS
        {
            self.held_until = Some(now_ms + ahead);
            player.hold(true)?;
            return Ok(None);
        }
        self.jump_to(player, room_ms, now_ms)?;
        Ok(None)
    }

    /// Looks whether a jump has landed or a hold is over. To be called often.
    pub(super) fn settle(
        &mut self,
        player: &mut dyn LivePlayer,
        room: &SyncplayMachine,
        now_ms: u64,
    ) -> Result<(), PlaybackError> {
        if self.held_until.is_some_and(|until| now_ms >= until) {
            self.end(player)?;
        }
        if !player.ready() {
            return Ok(());
        }
        let room_ms = room.projected_position_ms(now_ms);
        let paused = room.snapshot().paused;
        if let Some(opened) = self.opened.take()
            && !paused
        {
            // How slow the server is shows here first. Opening takes more requests than a jump, and
            // about twice the time or more.
            self.took_ms = (now_ms - opened) / 2;
            return self.jump_to(player, room_ms, now_ms);
        }
        let Some(began) = self.jump else {
            return Ok(());
        };
        let Some(at) = player.measured()? else {
            return Ok(());
        };
        self.jump = None;
        self.took_ms = now_ms.saturating_sub(began);
        if paused {
            return player.hold(false);
        }
        let drift = DriftConfig::default();
        let ahead = at.saturating_sub(room_ms);
        if ahead > MAX_HOLD_MS || room_ms > at + drift.hard_seek_threshold_ms {
            return self.jump_to(player, room_ms, now_ms);
        }
        if ahead > drift.soft_threshold_ms {
            self.held_until = Some(now_ms + ahead);
            return player.hold(true);
        }
        player.hold(false)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        in_window::Setting,
        playback::{MockVideoSurface, PlaybackBackend, PlaybackTelemetry},
    };
    use mpx_core_rs::SyncplayEvent;
    use mpx_protocol::MediaKind;

    type TestResult<T = ()> = Result<T, PlaybackError>;

    /// A player that takes the next of `loads` for every jump, over and over.
    struct Slow {
        surface: MockVideoSurface,
        loads: Vec<u64>,
        /// Where it was sent, and when the picture is there.
        jumps: Vec<u64>,
        lands_in: Option<u64>,
        opens_in: Option<u64>,
        held: bool,
        held_ms: u64,
        pauses: u32,
    }
    impl PlaybackBackend for Slow {
        fn load(&mut self, key: &str, kind: MediaKind, duration_ms: u64) -> TestResult {
            self.surface.load(key, kind, duration_ms)
        }
        fn play(&mut self) -> TestResult {
            self.surface.play()
        }
        fn pause(&mut self) -> TestResult {
            self.pauses += 1;
            self.surface.pause()
        }
        fn seek_ms(&mut self, ms: u64) -> TestResult {
            self.lands_in = Some(self.loads[self.jumps.len() % self.loads.len()]);
            self.jumps.push(ms);
            self.surface.seek_ms(ms)
        }
        fn set_rate(&mut self, rate: f64) -> TestResult {
            self.surface.set_rate(rate)
        }
        fn hold(&mut self, held: bool) -> TestResult {
            self.held = held;
            self.surface.hold(held)
        }
        fn tick(&mut self, ms: u64) -> TestResult {
            for wait in [&mut self.opens_in, &mut self.lands_in] {
                if let Some(left) = wait {
                    *wait = left.checked_sub(ms).filter(|left| *left > 0);
                    return Ok(());
                }
            }
            if self.held {
                self.held_ms += ms;
            }
            self.surface.tick(ms)
        }
        fn telemetry(&self) -> PlaybackTelemetry {
            self.surface.telemetry()
        }
    }
    impl LivePlayer for Slow {
        fn sample(&mut self) -> TestResult<Option<u64>> {
            Ok(Some(self.telemetry().position_ms))
        }
        fn measured(&mut self) -> TestResult<Option<u64>> {
            Ok(self
                .lands_in
                .is_none()
                .then(|| self.telemetry().position_ms))
        }
        fn volume(&mut self, _: u8, _: bool) -> TestResult {
            Ok(())
        }
        fn configure(&mut self, _: Setting) -> TestResult {
            Ok(())
        }
        fn external(&mut self, _: &crate::net::Session, _: &str) -> crate::net::Result<()> {
            Ok(())
        }
        fn ready(&self) -> bool {
            self.opens_in.is_none()
        }
    }

    /// A seat in a room, with a clock of its own.
    struct Seat {
        chase: Chase,
        player: Slow,
        room: SyncplayMachine,
        now_ms: u64,
    }
    impl Seat {
        /// Opens in `opens_in` while the room plays.
        fn joining(opens_in: u64, loads: &[u64]) -> TestResult<Self> {
            let mut player = Slow {
                surface: MockVideoSurface::new(16, 16)?,
                loads: loads.to_vec(),
                jumps: vec![],
                lands_in: None,
                opens_in: Some(opens_in),
                held: false,
                held_ms: 0,
                pauses: 0,
            };
            player.load("film", MediaKind::Movie, 7_200_000)?;
            player.surface.pause()?;
            let room = SyncplayMachine::new("me", 0, true, 0, 0, DriftConfig::default());
            let mut seat = Self {
                chase: Chase::default(),
                player,
                room,
                now_ms: 1_000,
            };
            seat.chase.opens(seat.now_ms);
            Ok(seat)
        }
        /// In step with a room that plays, with nothing learned yet.
        fn playing(loads: &[u64]) -> TestResult<Self> {
            let mut seat = Self::joining(10, loads)?;
            seat.hear(1, false, 0)?;
            seat.pass(500)?;
            seat.player.jumps.clear();
            seat.player.held_ms = 0;
            seat.chase.took_ms = 0;
            Ok(seat)
        }
        fn hear(&mut self, command_id: u64, paused: bool, position_ms: u64) -> TestResult {
            let player_ms = self.player.measured()?;
            let outcome = self.room.apply(SyncplayEvent::RemoteState {
                now_ms: self.now_ms,
                from_device_id: "host".into(),
                command_id,
                paused,
                position_ms,
                local_position_ms: player_ms,
            });
            self.chase
                .follow(&mut self.player, &outcome, player_ms, self.now_ms)?;
            Ok(())
        }
        /// Lets time pass, with a tick from the room every second.
        fn pass(&mut self, ms: u64) -> TestResult {
            for _ in 0..ms / 10 {
                self.now_ms += 10;
                self.player.tick(10)?;
                self.chase
                    .settle(&mut self.player, &self.room, self.now_ms)?;
                if self.now_ms.is_multiple_of(1_000) {
                    let room = self.room.snapshot();
                    let at = self.room.projected_position_ms(self.now_ms);
                    self.hear(room.command_id, room.paused, at)?;
                }
            }
            Ok(())
        }
        /// Another seat goes to `position_ms`, and the room plays on for a while.
        fn go_to(&mut self, position_ms: u64) -> TestResult<Vec<u64>> {
            self.player.jumps.clear();
            self.player.held_ms = 0;
            let next = self.room.snapshot().command_id + 1;
            self.hear(next, false, position_ms)?;
            self.pass(20_000)?;
            Ok(self.player.jumps.clone())
        }
        fn off_ms(&self) -> u64 {
            let room = self.room.projected_position_ms(self.now_ms);
            self.player.telemetry().position_ms.abs_diff(room)
        }
    }

    #[test]
    fn a_jump_that_missed_is_made_once_more_and_the_picture_waits_for_the_room() -> TestResult {
        let mut seat = Seat::playing(&[2_000, 1_200])?;
        // The first lands 2 seconds late. The next aims 2.5 ahead, and needs only 1.2 of them.
        let jumps = seat.go_to(600_000)?;
        assert_eq!(jumps.len(), 2);
        assert!(jumps[1].abs_diff(604_500) <= 20, "{jumps:?}");
        assert!(seat.player.held_ms.abs_diff(1_300) <= 20);
        assert!(seat.off_ms() <= 20);
        Ok(())
    }

    #[test]
    fn a_player_that_knows_how_long_a_jump_takes_needs_one() -> TestResult {
        let mut seat = Seat::playing(&[1_600, 1_900, 1_500, 1_950, 2_300])?;
        seat.go_to(600_000)?;
        for place in [1_200_000, 300_000, 2_400_000] {
            assert_eq!(seat.go_to(place)?.len(), 1);
            assert!(seat.off_ms() <= 400);
        }
        // Even where a jump takes longer than a picture is ever held.
        let mut seat = Seat::playing(&[7_000])?;
        seat.go_to(600_000)?;
        assert_eq!(seat.go_to(1_200_000)?.len(), 1);
        assert!(seat.off_ms() <= 20);
        Ok(())
    }

    #[test]
    fn a_quick_player_is_not_aimed_ahead() -> TestResult {
        let mut seat = Seat::playing(&[200])?;
        assert_eq!(seat.go_to(1_200_000)?, [1_200_000]);
        assert_eq!(seat.go_to(1_800_000)?, [1_800_000]);
        assert_eq!(seat.player.held_ms, 0);
        Ok(())
    }

    #[test]
    fn joining_a_room_that_plays_takes_one_jump_from_when_the_player_has_opened() -> TestResult {
        let mut seat = Seat::joining(6_000, &[2_800])?;
        seat.hear(1, false, 100_000)?;
        seat.pass(15_000)?;
        assert_eq!(seat.player.jumps.len(), 1);
        assert!(seat.off_ms() <= 20);
        Ok(())
    }

    #[test]
    fn holding_is_no_pause_and_the_next_command_ends_it() -> TestResult {
        let held = || -> TestResult<Seat> {
            let mut seat = Seat::playing(&[3_000, 10])?;
            seat.hear(2, false, 600_000)?;
            seat.pass(4_500)?;
            assert!(seat.player.held && seat.chase.is_holding());
            assert_eq!(seat.player.telemetry().state, TransportState::Playing);
            assert_eq!(seat.player.pauses, 0);
            seat.player.jumps.clear();
            Ok(seat)
        };
        let mut paused = held()?;
        paused.hear(3, true, 601_000)?;
        paused.pass(2_000)?;
        assert!(!paused.player.held);
        assert_eq!(paused.player.telemetry().state, TransportState::Paused);
        assert_eq!(paused.player.telemetry().position_ms, 601_000);

        let mut sent = held()?;
        sent.hear(3, false, 30_000)?;
        assert_eq!(sent.player.jumps.len(), 1);
        Ok(())
    }

    #[test]
    fn going_on_after_a_pause_loads_nothing() -> TestResult {
        let mut seat = Seat::playing(&[2_000])?;
        let at = seat.player.telemetry().position_ms;
        seat.hear(2, true, at)?;
        seat.pass(3_000)?;
        seat.player.jumps.clear();
        seat.hear(3, false, at)?;
        seat.pass(3_000)?;
        assert!(seat.player.jumps.is_empty());
        assert!(seat.off_ms() <= 20);
        Ok(())
    }
}
