#![cfg_attr(not(test), deny(clippy::unwrap_used, clippy::expect_used))]

//! Client-direct Plex desktop app with Rune headless verification.

pub mod artwork;
mod cache;
pub mod catalog;
mod credentials;
pub mod downloads;
mod film_clock;
// Only the HTTP source reads playlists, and that is not used elsewhere.
#[cfg_attr(not(target_os = "linux"), allow(dead_code))]
mod head_start;
pub mod headless;
#[cfg(target_os = "linux")]
mod http_source;
pub mod in_window;
mod live;
mod mcp;
#[cfg(all(target_os = "linux", target_env = "gnu"))]
pub mod memory;
pub mod metadata;
pub mod net;
mod network;
#[cfg(test)]
mod odd_answers;
mod overlays;
mod places;
mod play_list;
pub mod playback;
pub mod playback_defaults;
pub mod prefs;
pub mod quality;
pub mod reach;
#[cfg(target_os = "linux")]
mod recording;
#[cfg(target_os = "linux")]
mod recording_source;
pub mod servers;
mod sign_in;
pub mod state;
mod subtitles;
pub mod syncplay_ws;
pub mod themes;
pub mod tokens;
pub mod view;

use rune::{App, AppSpec, Env, KeyEvent, Runtime, Tx};

use crate::state::{DesktopState, FocusTarget};

/// Default desktop window size in logical points.
pub const DEFAULT_WINDOW_SIZE: (f32, f32) = (
    mpx_tokens::TIER1.logical_width as f32 * 2.0 / 3.0,
    mpx_tokens::TIER1.logical_height as f32 * 2.0 / 3.0,
);

fn on_key(state: &mut DesktopState, ev: &KeyEvent, tx: &mut Tx) -> bool {
    if (ev.mods.ctrl || ev.mods.cmd)
        && !ev.mods.alt
        && !ev.mods.shift
        && matches!(&ev.key, rune::Key::Text(t) if t.eq_ignore_ascii_case("k"))
    {
        return state.handle_key(&rune::Key::Command('k'));
    }
    if !state.overlays.shortcuts && state.fullscreen_key(&ev.key) {
        state.reveal_controls();
        tx.toggle_full_screen();
        return true;
    }
    let handled = state.handle_key(&ev.key);
    if handled && let Some(palette) = state.search_palette() {
        tx.scroll_into_view(format!("search-row-{}", palette.cursor));
    } else if handled && state.screen == state::Screen::Rooms && state.room.room_id.is_empty() {
        tx.scroll_into_view(format!("join-room-{}", state.invitation_cursor));
    } else if handled
        && state.focus_visible
        && state.open_item().is_none()
        && !state.player_open()
        && let FocusTarget::ShelfTile {
            shelf_idx,
            tile_idx,
        } = state.focus
    {
        tx.scroll_into_view(format!("tile-{shelf_idx}-{tile_idx}"));
    }
    handled
}

/// Constructs the canonical Rune [`AppSpec`] with named headless scenes (`home`, `room`, `player`).
#[must_use]
pub fn build_app_spec() -> AppSpec<DesktopState> {
    AppSpec {
        on_key: Some(on_key),
        setup: Some(DesktopState::setup),
        poll: Some(|state, _, tx| {
            let changed = state.poll_live();
            let signed_in = state.follow_sign_in(tx);
            state.follow_title(tx);
            state.follow_grid(tx);
            state.follow_place(tx);
            signed_in || changed
        }),
        scenes: &[
            ("home", |s: &mut DesktopState| {
                s.show_transport_overlay =
                    s.player.is_some() || (s.is_live() && !s.room.room_id.is_empty());
                s.focus = FocusTarget::HeroCta;
            }),
            ("room", |s: &mut DesktopState| {
                s.open_rooms();
                s.show_transport_overlay = true;
            }),
            ("player", |s: &mut DesktopState| {
                s.show_transport_overlay = true;
                s.select_tile(1, 0);
                use playback::{PlaybackBackend, VideoSurface};
                s.cinema.surface = s.video.native_surface().clone();
                s.player = Some((s.active_title.clone(), s.video.telemetry()));
                s.focus = FocusTarget::Transport(state::TransportControl::PlayPause);
            }),
        ],
        ..AppSpec::new(
            "Multiplex",
            DEFAULT_WINDOW_SIZE,
            DesktopState::demo,
            view::view,
        )
    }
}

/// Builds a headless Rune [`Runtime`] wired with the full `AppSpec` key routing and Multiplex view.
#[must_use]
pub fn headless_runtime(size: (f32, f32), scale: f32) -> Runtime<DesktopState> {
    App::new(build_app_spec()).headless_runtime(size, Env::new(true, scale))
}
