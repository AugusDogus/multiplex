//! Headless Rune verification suite for `mpx-desktop`.
//!
//! Verifies:
//! 1. Headless PNG rendering of Multiplex Home + Watch Together Room + Transport Player
//!    via Rune's real offscreen GPU renderer (valid PNG header, exact size, non-uniform pixels).
//! 2. Semantic element / accessibility tree dump containing expected Multiplex roles and labels.
//! 3. Scripted keyboard/D-pad focus navigation updating `DesktopState`, `SyncplayMachine`,
//!    and `MockVideoSurface`.
//! 4. `MockVideoSurface` and feature-gated `MpvPlaybackBackend` contracts.

use std::path::PathBuf;

use mpx_desktop::headless::{accessibility_dump, accessibility_json_string, render_headless_png};
use mpx_desktop::playback::{
    MockVideoSurface, MpvHwdecMode, MpvPlaybackBackend, MpvRenderContextConfig, PlaybackBackend,
    PlaybackError, TransportState, VideoSurface, ZeroCopyInteropHandle,
};
use mpx_desktop::state::{FocusTarget, LibraryPivot, LibraryTab, Screen, TransportControl};
use mpx_desktop::themes::{Appearance, Scheme, built_in};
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
        "multiplex-shelves",
        "tile-0-0",
        "tile-0-1",
        "tile-1-0",
        "tile-1-1",
        "tile-1-2",
        "tile-1-3",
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
        "Library Shelves",
        "Transport Player",
        "Active Video Surface",
        "Movie: Blade Runner 2049",
        "Episode: Severance, Hello, Ms. Cobel, S2 · E1",
        "Live TV: Evening News Live",
        "Track: Time (FLAC 24-bit)",
        "Photo: Kyoto Dusk",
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
fn header_nav_switches_between_home_library_and_rooms() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    rt.frame(0.);
    let tabs: Vec<String> = rt
        .elements()
        .into_iter()
        .filter_map(|e| e.key)
        .filter(|k| k.starts_with("nav-") || k.starts_with("kind-pill-"))
        .collect();
    assert_eq!(tabs, ["nav-home", "nav-more"]);
    assert!(rt.find("nav-rooms").is_none());
    assert!(rt.find("nav-library").is_none());

    // Off-canvas collapse removes the sidebar cleanly and restores it on second toggle.
    rt.click("sidebar-toggle");
    rt.frame(0.);
    assert!(rt.find("multiplex-sidebar").is_none());
    rt.click("sidebar-toggle");
    rt.frame(0.);
    assert!(rt.find("multiplex-sidebar").is_some());

    rt.click("nav-more");
    rt.frame(0.);
    assert!(rt.find("nav-back").is_some());
    rt.click("nav-more-shelf-shelf-movies");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Library(LibraryTab::Catalog));
    assert!(rt.find("library-tabs").is_some());
    // A library opens on what its server recommends.
    assert_eq!(rt.state.library_pivot, LibraryPivot::Recommended);
    for pivot in LibraryPivot::ALL {
        let key = format!("library-pivot-{}", pivot.label().to_lowercase());
        rt.click(&key);
        rt.frame(0.);
        assert_eq!(rt.state.library_pivot, pivot);
        assert_eq!(
            rt.find("poster-grid").is_some(),
            pivot == LibraryPivot::Library
        );
    }
    rt.click("nav-more-shelf-shelf-tv-live");
    rt.frame(0.);
    assert_eq!(rt.state.selection.0, 1);
    assert_eq!(rt.state.library_pivot, LibraryPivot::Recommended);

    // Watch Together is a page of its own that lists everyone in the room.
    rt.update(|state, _| state.open_rooms());
    rt.frame(1.);
    rt.frame(1.);
    assert_eq!(rt.state.screen, Screen::Rooms);
    for key in [
        "lobby-hero",
        "room-seat-0",
        "room-seat-1",
        "room-seat-2",
        "room-invite",
        "room-copy-link",
        "room-leave",
    ] {
        assert!(rt.find(key).is_some(), "missing {key}");
    }
    assert!(rt.find("multiplex-shelves").is_none());

    rt.click("nav-back");
    rt.frame(0.);
    rt.click("nav-home");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Home);
    assert!(rt.find("multiplex-shelves").is_some());
}

#[test]
fn room_readiness_is_read_only() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    rt.state.open_rooms();
    for ready in [true, false] {
        rt.state.room.participants[0].is_ready = ready;
        rt.frame(0.);
        assert!(rt.find("room-ready").is_none());
        for label in ["I'm ready", "Not ready", "Ready", "Buffering"] {
            assert!(rt.find_by_role("button", label).is_err());
        }
    }
}

#[test]
fn only_the_host_can_invite_and_anyone_can_copy_the_room_link() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.0);
    let board = rune::clipboard::memory();
    rt.use_clipboard(&board);
    rt.state.open_rooms();
    rt.frame(0.);
    assert!(rt.find("room-invite").is_some());
    rt.update(|s, _| s.room.local_user_id = 1002);
    rt.frame(0.);
    assert!(rt.find("room-invite").is_none());
    assert!(rt.find("room-start").is_none());
    assert!(board.content().is_none());
    rt.click("room-copy-link");
    rt.frame(0.);
    let copied = board.content().map(|content| content.text().to_owned());
    let link = format!("https://multiplex.gg/room/{}", rt.state.room.room_id);
    assert_eq!(copied, Some(link));
    assert!(rt.find_by_role("button", "Copied").is_ok());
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
    assert_eq!(rt.state.video.telemetry().position_ms, position - 10_000);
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
    assert!(rt.state.is_room_visible());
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
    assert!(rt.state.key_events_handled >= 6);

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
    assert!(rt.find("multiplex-shelves").is_none());
    assert!(rt.find("video-surface").is_some());
    assert!(rt.find("transport-buffered").is_some());
    assert!(rt.find("transport-played").is_none());
    rt.click("player-settings");
    rt.frame(0.);
    rt.click("setting-quality");
    rt.frame(0.);
    assert!(rt.find("quality-720").is_some());
    rt.update(|state, _| {
        state.handle_key(&Key::Escape);
        state.handle_key(&Key::Escape);
    });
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
    rt.state.show_transport_overlay = false;
    rt.frame(0.);
    assert!(rt.find("multiplex-transport").is_none());
    rt.update(|s, _| {
        s.player = Some(("Solo".into(), s.video.telemetry()));
        s.show_transport_overlay = true;
    });
    rt.frame(0.);
    rt.click("player-settings");
    rt.frame(0.);
    rt.click("setting-playback-speed");
    rt.frame(0.);
    for key in [
        "speed-0.5",
        "speed-0.75",
        "speed-1",
        "speed-1.25",
        "speed-1.5",
        "speed-1.75",
        "speed-2",
    ] {
        assert!(rt.find(key).is_some(), "{key}");
    }
    rt.click("settings-back");
    rt.frame(0.);
    rt.click("setting-quality");
    rt.frame(0.);
    assert!(rt.find("quality-original").is_some());
    let nodes = accessibility_dump(&rt).nodes;
    let checked: Vec<_> = nodes
        .iter()
        .filter(|(_, node)| node.toggled() == Some(rune::a11y::Toggled::True))
        .filter_map(|(_, node)| node.label())
        .collect();
    assert!(checked.contains(&"Original"), "{checked:?}");
    assert!(!checked.iter().any(|label| label.starts_with("720p")));
}

#[test]
fn the_theme_restyles_the_library_and_leaves_the_player_dark() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    let fill = |rt: &rune::Runtime<mpx_desktop::state::DesktopState>, key: &str| {
        rt.elements()
            .into_iter()
            .find(|e| e.key.as_deref() == Some(key))
            .map(|e| e.fill)
    };
    rt.update(|s, _| {
        s.set_scheme(Scheme::Dark);
        s.room = mpx_desktop::state::WatchTogetherState::empty("", &[]);
        s.player = Some(("Solo".into(), s.video.telemetry()));
    });
    rt.frame(1.);
    let player = fill(&rt, "multiplex-root");
    rt.update(|s, _| s.set_scheme(Scheme::Light));
    rt.frame(1.);
    assert_eq!(fill(&rt, "multiplex-root"), player);

    // Light, dark and a theme each draw the library in their own colors, in the same boxes.
    rt.update(|s, _| s.player = None);
    rt.frame(1.);
    let light = fill(&rt, "multiplex-content");
    let at_rest = rect_of(&rt, "tile-0-0");
    rt.update(|s, _| s.set_scheme(Scheme::Dark));
    rt.frame(1.);
    let dark = fill(&rt, "multiplex-content");
    let ocean = &built_in()[2].dark;
    rt.update(|s, _| s.choose_theme(Appearance::Dark, Some(ocean.id.clone())));
    rt.frame(1.);
    let themed = fill(&rt, "multiplex-content");
    assert!(light != dark && dark != themed && light != themed);
    assert_eq!(rect_of(&rt, "tile-0-0"), at_rest);
}

#[test]
fn settings_choose_a_scheme_and_a_theme_for_each_side() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.frame(0.);
    rt.click("user-menu");
    rt.frame(0.);
    rt.click("menu-settings");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Settings);
    rt.click("scheme-light");
    assert_eq!(rt.state.prefs.scheme, Scheme::Light);
    let grove = &built_in()[1];
    rt.click(&format!("swatch-{}", grove.light.id));
    assert_eq!(
        rt.state.prefs.themes.chosen(Appearance::Light),
        Some(&*grove.light.id)
    );
    // The dark side keeps its own choice.
    assert_eq!(rt.state.prefs.themes.chosen(Appearance::Dark), None);
    rt.frame(0.);
    rt.click("settings-back");
    rt.frame(0.);
    assert_eq!(rt.state.screen, Screen::Home);
}

fn rect_of(rt: &rune::Runtime<mpx_desktop::state::DesktopState>, key: &str) -> [f32; 4] {
    rt.elements()
        .into_iter()
        .find(|e| e.key.as_deref() == Some(key))
        .map_or([0.; 4], |e| e.rect)
}

#[test]
fn keyboard_focus_ring_appears_only_after_navigation_and_keeps_card_boxes() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state.room = mpx_desktop::state::WatchTogetherState::empty("", &[]);
    rt.state.focus = FocusTarget::ShelfTile {
        shelf_idx: 0,
        tile_idx: 0,
    };
    rt.frame(0.);
    assert!(rt.find("tile-focus-0-0").is_none(), "no ring before keys");
    let at_rest = [rect_of(&rt, "tile-0-0"), rect_of(&rt, "tile-0-1")];
    assert!(
        at_rest.iter().all(|r| r[2] > 0. && r[3] > 0.),
        "tiles laid out"
    );

    send_key(&mut rt, Key::Right);
    send_key(&mut rt, Key::Left);
    assert!(rt.find("tile-focus-0-0").is_some(), "ring after arrow keys");
    let focused = rect_of(&rt, "tile-0-0");
    let neighbor = rect_of(&rt, "tile-0-1");
    assert_eq!(
        focused, at_rest[0],
        "focus must not move or resize the card"
    );
    assert_eq!(neighbor, at_rest[1]);
    assert_eq!(focused[1], neighbor[1]);
    assert_eq!(
        focused[2..],
        neighbor[2..],
        "same box, same caption baseline"
    );
}

#[test]
fn home_shelves_scroll_to_the_window_bottom_edge() {
    let mut rt = headless_runtime(DEFAULT_WINDOW_SIZE, 1.);
    rt.state.room = mpx_desktop::state::WatchTogetherState::empty("", &[]);
    rt.state.show_transport_overlay = false;
    rt.frame(0.);
    let [_, inset_y, _, inset_h] = rect_of(&rt, "multiplex-content");
    let inset_bottom = inset_y + inset_h;
    let [_, y, _, h] = rect_of(&rt, "multiplex-shelves");
    assert!(
        (y + h - inset_bottom).abs() < 1.5,
        "shelves end at {} instead of the inset canvas bottom {}",
        y + h,
        inset_bottom
    );
}
