#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Multiplex v2 Rune desktop client spike.
//!
//! Wires compiled DTCG Marquee tokens (`mpx-tokens`), shared deterministic client
//! state machines (`mpx-core-rs`, `mpx-protocol`), a zero-copy `VideoSurface` /
//! `PlaybackBackend` abstraction (`MockVideoSurface` + feature-gated `MpvPlaybackBackend`),
//! and headless PNG + element-tree verification via Rune.

pub mod headless;
pub mod playback;
pub mod state;
pub mod tokens;
pub mod view;

use rune::{App, AppSpec, Env, KeyEvent, Runtime, Tx};

use crate::state::{DesktopState, FocusTarget};

/// Default desktop window size in logical points.
pub const DEFAULT_WINDOW_SIZE: (f32, f32) = (1280.0, 720.0);

fn on_key(state: &mut DesktopState, ev: &KeyEvent, _tx: &mut Tx) -> bool {
    state.handle_key(&ev.key)
}

/// Constructs the canonical Rune [`AppSpec`] with named headless scenes (`home`, `room`, `player`).
#[must_use]
pub fn build_app_spec() -> AppSpec<DesktopState> {
    AppSpec {
        on_key: Some(on_key),
        scenes: &[
            ("home", |s: &mut DesktopState| {
                s.show_room_panel = false;
                s.show_transport_overlay = true;
                s.focus = FocusTarget::HeroCta;
            }),
            ("room", |s: &mut DesktopState| {
                s.show_room_panel = true;
                s.show_transport_overlay = true;
                s.focus = FocusTarget::ShelfTile {
                    shelf_idx: 0,
                    tile_idx: 0,
                };
            }),
            ("player", |s: &mut DesktopState| {
                s.show_room_panel = true;
                s.show_transport_overlay = true;
                s.select_tile(1, 0);
                s.focus = FocusTarget::Transport(state::TransportControl::PlayPause);
            }),
        ],
        ..AppSpec::new(
            "Multiplex Marquee",
            DEFAULT_WINDOW_SIZE,
            DesktopState::demo,
            view::view,
        )
    }
}

/// Builds a headless Rune [`Runtime`] wired with the full `AppSpec` key routing and Marquee view.
#[must_use]
pub fn headless_runtime(size: (f32, f32), scale: f32) -> Runtime<DesktopState> {
    App::new(build_app_spec()).headless_runtime(size, Env::new(true, scale))
}
