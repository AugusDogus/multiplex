//! Headless Rune verification suite for `mpx-desktop`.
//!
//! Verifies:
//! 1. Headless PNG rendering of Multiplex Home + Watch Together Room + Transport Player
//!    via Rune's real offscreen GPU renderer (valid PNG header, exact size, non-uniform pixels).
//! 2. Semantic element / accessibility tree dump containing expected Multiplex roles and labels.
//! 3. Scripted keyboard/D-pad focus navigation updating `DesktopState`, `SyncplayMachine`,
//!    `SocialLog`, and `MockVideoSurface`.
//! 4. `MockVideoSurface` and feature-gated `MpvPlaybackBackend` contracts.

use std::path::PathBuf;

use mpx_desktop::headless::{accessibility_dump, accessibility_json_string, render_headless_png};
use mpx_desktop::playback::{
    MockVideoSurface, MpvHwdecMode, MpvPlaybackBackend, MpvRenderContextConfig, PlaybackBackend,
    PlaybackError, TransportState, VideoSurface, ZeroCopyInteropHandle,
};
use mpx_desktop::state::{FocusTarget, TransportControl};
use mpx_desktop::{DEFAULT_WINDOW_SIZE, headless_runtime};
use mpx_protocol::MediaKind;
use rune::{Key, KeyEvent, Mods};

fn temp_png_path(name: &str) -> PathBuf {
    std::env::temp_dir().join(format!("mpx-desktop-{name}-{}.png", std::process::id()))
}

fn send_key(rt: &mut rune::Runtime<mpx_desktop::state::DesktopState>, key: Key) {
    rt.key(KeyEvent {
        key,
        mods: Mods::default(),
    });
    rt.frame(1.0 / 60.0);
}

#[test]
fn headless_renders_multiplex_home_room_and_verifies_element_tree() -> Result<(), String> {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    let png_path = temp_png_path("home-room");

    let report = render_headless_png(&mut rt, 1280, 720, &png_path)
        .map_err(|err| format!("headless PNG capture failed: {err}"))?;
    println!(
        "[mpx-desktop headless] renderer={} size={}x{} png_bytes={} frame_ms={:.2} render_readback_ms={:.2} total_ms={:.2} distinct_rgb={}",
        report.renderer,
        report.width,
        report.height,
        report.png_bytes,
        report.frame_ms,
        report.render_and_readback_ms,
        report.total_ms,
        report.distinct_rgb_samples
    );

    assert!(
        report.png_bytes > 4_096,
        "expected rich rendered PNG, got {} bytes",
        report.png_bytes
    );
    assert!(
        report.distinct_rgb_samples >= 8,
        "expected non-uniform cinema UI pixels, got {} distinct RGB samples",
        report.distinct_rgb_samples
    );

    // Verify expected keyed Multiplex regions exist and are laid out on screen.
    for key in [
        "multiplex-root",
        "multiplex-header",
        "multiplex-hero",
        "hero-cta",
        "multiplex-shelves",
        "tile-0-0",
        "tile-0-1",
        "tile-1-0",
        "tile-1-1",
        "tile-1-2",
        "tile-1-3",
        "multiplex-room",
        "room-seat-0",
        "room-seat-1",
        "room-seat-2",
        "room-chat",
        "room-reactions",
        "multiplex-transport",
        "video-surface",
        "transport-play-pause",
    ] {
        assert!(
            rt.find(key).is_some(),
            "expected keyed Multiplex element `{key}` in presented tree"
        );
    }

    // Verify Rune's semantic accessibility tree + JSON dump expose Multiplex roles and labels.
    let tree = accessibility_dump(&rt);
    assert!(
        tree.nodes.len() >= 10,
        "expected rich semantic tree, got {} nodes",
        tree.nodes.len()
    );

    let json = accessibility_json_string(&rt);
    for expected in [
        "Multiplex Desktop",
        "Featured Hero",
        "Play Featured",
        "Library Shelves",
        "Watch Together Room",
        "Seat Augie",
        "Seat Maya",
        "Seat Kenji",
        "Transport Player",
        "Active Video Surface",
        "MOVIE: Blade Runner 2049",
        "TV: Severance S02E01",
        "LIVE: 4.1 KRON-HD",
        "MUSIC: Time (FLAC 24-bit)",
        "PHOTO: Kyoto Dusk",
    ] {
        assert!(
            json.contains(expected),
            "expected `{expected}` in Rune accessibility JSON tree"
        );
    }

    let _ = std::fs::remove_file(&png_path);
    Ok(())
}

#[test]
fn copying_a_room_invite_shows_temporary_feedback() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    let board = rune::clipboard::memory();
    rt.use_clipboard(&board);
    rt.frame(0.);
    rt.click("copy-invite");
    rt.frame(0.);
    assert_eq!(
        board.content(),
        Some(rune::ClipboardContent::new(format!(
            "https://multiplex.gg/r/{}",
            rt.state.room.room_id
        )))
    );
    assert!(rt.find_by_role("status", "Invite link copied").is_ok());
    rt.frame(3.);
    assert!(rt.find_by_role("status", "Invite link copied").is_err());
}

#[test]
fn transport_dock_centers_playback_and_keeps_audio_local() -> Result<(), String> {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    rt.frame(0.0);

    let center_x = |key: &str| {
        rt.find(key)
            .map(|p| p.0)
            .ok_or_else(|| format!("Missing {key}"))
    };
    let center = center_x("multiplex-transport")?;
    let play = center_x("transport-play-pause")?;
    assert!((play - center).abs() <= 1.0);
    assert!(center_x("transport-seek-back")? < play);
    assert!(center_x("transport-seek-forward")? > play);
    assert!(rt.find_by_role("button", "Pause").is_ok());
    rt.click("transport-play-pause");
    assert!(rt.find_by_role("button", "Play").is_ok());
    let position = rt.state.video.telemetry().position_ms;
    send_key(&mut rt, Key::Left);
    send_key(&mut rt, Key::Enter);
    assert_eq!(rt.state.video.telemetry().position_ms, position - 15_000);
    rt.click("transport-seek-forward");
    assert_eq!(rt.state.video.telemetry().position_ms, position);
    rt.click("transport-scrubber");
    let tel = rt.state.video.telemetry();
    assert_eq!(tel.position_ms, tel.duration_ms / 2);

    let command = rt.state.room.syncplay.snapshot().command_id;
    rt.click("transport-volume");
    assert_eq!(rt.state.volume, 50);
    rt.click("transport-mute");
    assert!(rt.state.muted);
    assert!(rt.find_by_role("button", "Unmute").is_ok());
    rt.click("transport-mute");
    assert!(!rt.state.muted);
    assert_eq!(rt.state.volume, 50);
    rt.click("transport-toggle-room");
    assert!(!rt.state.show_room_panel);
    assert_eq!(rt.state.room.syncplay.snapshot().command_id, command);
    Ok(())
}

#[test]
fn scripted_dpad_and_keyboard_navigation_drives_focus_and_syncplay() -> Result<(), String> {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    rt.frame(0.0);

    assert_eq!(rt.state.focus, FocusTarget::HeroCta);
    let initial_cmd_id = rt.state.room.syncplay.snapshot().command_id;

    // D-pad Down from Hero CTA -> Shelf 0, Tile 0 (Movies: Blade Runner 2049)
    send_key(&mut rt, Key::Down);
    assert_eq!(
        rt.state.focus,
        FocusTarget::ShelfTile {
            shelf_idx: 0,
            tile_idx: 0
        }
    );

    // D-pad Right -> Shelf 0, Tile 1 (Dune: Part Two)
    send_key(&mut rt, Key::Right);
    assert_eq!(
        rt.state.focus,
        FocusTarget::ShelfTile {
            shelf_idx: 0,
            tile_idx: 1
        }
    );

    // D-pad Down -> Shelf 1, Tile 1 (Live TV: 4.1 KRON-HD)
    send_key(&mut rt, Key::Down);
    assert_eq!(
        rt.state.focus,
        FocusTarget::ShelfTile {
            shelf_idx: 1,
            tile_idx: 1
        }
    );

    // Enter activates Live TV tile -> updates MockVideoSurface + SyncPlay broadcast command_id
    send_key(&mut rt, Key::Enter);
    assert_eq!(rt.state.active_kind, MediaKind::LiveTv);
    assert_eq!(rt.state.active_title, "4.1 KRON-HD");
    assert!(
        rt.state.room.syncplay.snapshot().command_id > initial_cmd_id,
        "selecting media must advance SyncPlay command_id"
    );

    // Tab moves focus into Watch Together Room seat 0; Enter triggers an ephemeral reaction burst
    send_key(&mut rt, Key::Tab);
    assert_eq!(rt.state.focus, FocusTarget::RoomSeat { seat_idx: 0 });
    send_key(&mut rt, Key::Enter);
    let last_rx = rt.state.room.social.last_reaction();
    assert_eq!(last_rx.map(|rx| rx.emoji.as_str()), Some("CLAP"));

    // Tab moves focus to Transport controls; Space toggles pause through SyncPlay + MockVideoSurface
    send_key(&mut rt, Key::Tab);
    assert_eq!(
        rt.state.focus,
        FocusTarget::Transport(TransportControl::PlayPause)
    );
    assert!(!rt.state.is_paused());
    send_key(&mut rt, Key::Text(String::from(" ")));
    assert!(rt.state.is_paused());

    // Render post-navigation state headlessly to prove updated state paints cleanly to PNG
    let navigated_png = temp_png_path("navigated");
    let report = render_headless_png(&mut rt, 1280, 720, &navigated_png)
        .map_err(|err| format!("post-navigation PNG capture failed: {err}"))?;
    assert!(report.png_bytes > 4_096);
    assert!(report.distinct_rgb_samples >= 8);
    assert!(rt.state.key_events_handled >= 7);

    let _ = std::fs::remove_file(&navigated_png);
    Ok(())
}

#[test]
fn playback_backends_honor_deterministic_mock_and_feature_gated_mpv_contracts() -> Result<(), String>
{
    assert_eq!(
        MockVideoSurface::new(0, 180).err(),
        Some(PlaybackError::InvalidDimensions {
            width: 0,
            height: 180
        })
    );

    let mut mock = MockVideoSurface::new(320, 180)
        .map_err(|err| format!("failed to construct MockVideoSurface: {err}"))?;
    assert_eq!(mock.dimensions(), (320, 180));
    assert_eq!(
        mock.interop_handle(),
        ZeroCopyInteropHandle::CpuByteFrame {
            width: 320,
            height: 180
        }
    );

    mock.load("tv-severance-s02e01", MediaKind::Tv, 3_120_000)
        .map_err(|err| format!("mock load failed: {err}"))?;
    mock.set_rate(1.02)
        .map_err(|err| format!("mock set_rate failed: {err}"))?;
    mock.tick(1_000)
        .map_err(|err| format!("mock tick failed: {err}"))?;
    let tel = mock.telemetry();
    assert_eq!(tel.state, TransportState::Playing);
    assert_eq!(tel.media_kind, MediaKind::Tv);
    assert_eq!(tel.position_ms, 1_020);
    assert!(tel.presented_frames >= 3);

    // Verify zero-copy interop descriptors for all 3 desktop platforms.
    assert!(matches!(
        MpvPlaybackBackend::planned_interop(&MpvRenderContextConfig {
            hwdec: MpvHwdecMode::LinuxVulkanDmaBuf,
            ..MpvRenderContextConfig::default()
        }),
        ZeroCopyInteropHandle::LinuxVulkanDmaBuf { plane_count: 2, .. }
    ));
    assert!(matches!(
        MpvPlaybackBackend::planned_interop(&MpvRenderContextConfig {
            hwdec: MpvHwdecMode::MacOsVideoToolboxIoSurface,
            ..MpvRenderContextConfig::default()
        }),
        ZeroCopyInteropHandle::MacOsMetalIoSurface { .. }
    ));
    assert!(matches!(
        MpvPlaybackBackend::planned_interop(&MpvRenderContextConfig {
            hwdec: MpvHwdecMode::WindowsD3d11SharedHandle,
            ..MpvRenderContextConfig::default()
        }),
        ZeroCopyInteropHandle::WindowsD3d11SharedHandle {
            keyed_mutex: true,
            ..
        }
    ));

    // Without `--features mpv`, MpvPlaybackBackend::new returns a typed error cleanly.
    #[cfg(not(feature = "mpv"))]
    {
        assert_eq!(
            MpvPlaybackBackend::new(MpvRenderContextConfig::default()).err(),
            Some(PlaybackError::MpvFeatureDisabled)
        );
    }

    Ok(())
}

#[test]
fn full_window_player_keeps_buffered_time_separate_from_playback() -> Result<(), String> {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    let mut tel = rt.state.video.telemetry();
    tel.position_ms = 0;
    tel.buffered_ms = 10_000;
    rt.state.player = Some(("First Light".into(), tel.clone()));
    rt.frame(0.);
    assert!(rt.find("multiplex-hero").is_none());
    assert!(rt.find("video-surface").is_some());
    assert!(rt.find("transport-buffered").is_some());
    assert!(rt.find("transport-played").is_none());
    rt.click("player-settings");
    rt.frame(0.);
    assert!(rt.find("quality-720").is_some());
    rt.click("close-picker");
    tel.position_ms = 25000;
    rt.update(|s, _| s.player = Some(("First Light".into(), tel)));
    rt.frame(0.);
    assert!(rt.find("transport-played").is_some());
    Ok(())
}

#[test]
fn idle_home_and_solo_player_only_show_relevant_controls() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state.room = mpx_desktop::state::WatchTogetherState::empty("", &[]);
    rt.state.show_room_panel = false;
    rt.frame(0.);
    assert!(rt.find("multiplex-transport").is_none());
    rt.update(|s, _| s.player = Some(("Solo".into(), s.video.telemetry())));
    rt.frame(0.);
    rt.click("player-speed");
    rt.frame(0.);
    for key in [
        "speed-0.5",
        "speed-0.75",
        "speed-1",
        "speed-1.25",
        "speed-1.5",
        "speed-2",
    ] {
        assert!(rt.find(key).is_some(), "{key}");
    }
    rt.click("close-picker");
    rt.frame(0.);
    rt.click("player-settings");
    rt.frame(0.);
    assert!(rt.find("quality-original").is_some());
    assert!(rt.accessibility_json().to_string().contains("✓   Original"));
}
