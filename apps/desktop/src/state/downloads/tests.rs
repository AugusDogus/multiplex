use super::*;
use crate::{
    live::Update,
    playback::SeekTarget,
    state::{
        Mode, WatchTogetherState,
        tests::{TestResult, online},
    },
};

#[test]
fn offline_controls_switch_embedded_tracks_and_poll_captions()
-> Result<(), Box<dyn std::error::Error>> {
    let dir = tempfile::tempdir()?;
    let path = dir.path().join("local.mp4");
    let sub = dir.path().join("spanish.srt");
    std::fs::write(&sub, "1\n00:00:00,250 --> 00:00:04,000\nHola\n\n")?;
    assert!(
        std::process::Command::new("ffmpeg")
            .args(["-loglevel", "error"])
            .args(["-f", "lavfi", "-i", "testsrc2=size=160x90:rate=24"])
            .args(["-f", "lavfi", "-i", "anullsrc"])
            .arg("-i")
            .arg(sub)
            .args(["-map", "0:v", "-map", "1:a", "-map", "1:a", "-map", "2:s"])
            .args(["-metadata:s:a:0", "language=eng"])
            .args(["-metadata:s:a:1", "language=spa"])
            .args(["-metadata:s:s:0", "language=spa"])
            .args([
                "-t", "5", "-c:v", "libx264", "-c:a", "aac", "-c:s", "mov_text"
            ])
            .arg(&path)
            .status()?
            .success()
    );
    let mut rt = crate::headless_runtime(crate::DEFAULT_WINDOW_SIZE, 1.);
    rt.state.mode = Mode::Offline;
    rt.state.room = WatchTogetherState::empty("", &[]);
    rt.state.start_local(
        "Test".into(),
        url::Url::from_file_path(&path).map_err(|_| "local clip")?,
        None,
    )?;
    let start = std::time::Instant::now();
    while rt.state.local.as_ref().is_some_and(|l| !l.player.ready()) {
        assert!(start.elapsed().as_secs() < 60);
        std::thread::sleep(std::time::Duration::from_millis(10));
        rt.state.poll_local();
    }
    let streams = &rt.state.cinema.details.streams;
    assert_eq!(
        streams
            .iter()
            .map(crate::catalog::Stream::label)
            .collect::<Vec<_>>(),
        ["English", "Spanish", "Spanish"],
        "{}",
        rt.state.status
    );
    rt.frame(0.);
    let open_pane = |rt: &mut rune::Runtime<DesktopState>, pane: &str| {
        if !matches!(rt.state.panel, Panel::Menu(_)) {
            rt.click("player-settings");
            rt.frame(0.);
        }
        rt.click(pane);
        rt.frame(0.);
    };
    rt.click("player-settings");
    rt.frame(0.);
    // A file on this device has one quality and nothing to autoplay.
    assert!(rt.find("setting-quality").is_none());
    assert!(rt.find("setting-auto-play").is_none());
    open_pane(&mut rt, "setting-audio-stream");
    rt.click("stream-2");
    rt.frame(0.);
    assert_eq!(rt.state.cinema.audio, 1);
    open_pane(&mut rt, "setting-subtitles");
    rt.click("stream-3");
    rt.frame(0.);
    assert_eq!(rt.state.cinema.subtitle, Some(0));
    rt.state.send(Command::Seek(SeekTarget::Absolute(500)));
    loop {
        rt.frame(0.);
        if rt.state.cinema.caption.as_deref() == Some("Hola")
            && rt.find("player-subtitle").is_some()
        {
            break;
        }
        assert!(start.elapsed().as_secs() < 6, "{}", rt.state.status);
        std::thread::sleep(std::time::Duration::from_millis(10));
    }
    rt.state.send(Command::Pause(true));
    open_pane(&mut rt, "setting-subtitles");
    rt.click("sub-off");
    rt.frame(0.);
    assert_eq!(rt.state.cinema.subtitle, None);
    rt.state.poll_local();
    assert!(rt.state.cinema.caption.is_none());
    Ok(())
}

/// Any readable file: it starts loading like a saved video, and the test never waits for it.
fn start_download(state: &mut DesktopState, saved: Option<Saved>) -> TestResult {
    let file = std::env::current_exe()?;
    let url = url::Url::from_file_path(file).map_err(|()| "file URL")?;
    state.start_local("Heat".into(), url, saved)?;
    Ok(())
}

#[test]
fn a_download_opens_its_player_after_one_was_closed_from_the_bar() -> TestResult {
    let (mut rt, _commands, updates) = online()?;
    rt.state.player = Some(("Dune".into(), rt.state.video.telemetry()));
    rt.state.minimize_player();
    updates.send(Update::Stopped)?;
    rt.frame(0.);
    start_download(&mut rt.state, None)?;
    assert!(rt.state.player_open());
    Ok(())
}

#[test]
fn a_download_that_is_playing_is_not_deleted() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    let saved = Saved::for_tests("101", "Heat")?;
    rt.state.downloads.rows = vec![saved.clone(), Saved::for_tests("102", "Dune")?];
    start_download(&mut rt.state, Some(saved))?;
    rt.state.delete_download("101");
    assert_eq!(rt.state.downloads.rows.len(), 2);
    assert_eq!(rt.state.status, "Close this video before deleting it.");
    Ok(())
}

#[test]
fn playing_a_download_says_what_is_in_the_way() -> TestResult {
    let (mut rt, _commands, _updates) = online()?;
    rt.state.downloads.rows = vec![Saved::for_tests("101", "Heat")?];
    rt.state.player = Some(("Dune".into(), rt.state.video.telemetry()));
    rt.state.minimize_player();
    rt.state.play_download("101");
    assert_eq!(
        rt.state.status,
        "Close the player before playing a download."
    );
    rt.state.room.room_id = "room-1".into();
    rt.state.play_download("101");
    assert_eq!(
        rt.state.status,
        "Leave Watch Together before playing a download."
    );
    assert!(rt.state.downloads.verifying.is_none());
    Ok(())
}

#[test]
fn the_volume_set_on_a_download_reaches_the_next_stream() -> TestResult {
    let (mut rt, commands, _updates) = online()?;
    rt.state.server_name = Some("Haus".into());
    start_download(&mut rt.state, None)?;
    rt.state.set_volume(30);
    assert!(
        commands
            .try_iter()
            .any(|cmd| matches!(cmd, Command::Audio { volume: 30, .. }))
    );
    Ok(())
}

#[test]
fn a_download_that_failed_keeps_its_poster_and_can_be_tried_again() -> TestResult {
    use crate::{
        downloads::{About, DownloadError, Step, Wanted},
        net::Error,
    };
    let (mut rt, commands, updates) = online()?;
    let scope = Saved::for_tests("101", "Heat")?.scope;
    updates.send(Update::Downloads(scope.clone(), vec![], Default::default()))?;
    rt.state.open_downloads();
    let begin = |percent| {
        let wanted = Wanted {
            key: "101".into(),
            kind: MediaKind::Movie,
            title: "Heat".into(),
            about: About::default(),
        };
        let step = Step {
            percent,
            is_waiting: false,
            size: 2 << 30,
        };
        Update::Progress(scope.clone(), wanted, step, Control::default())
    };
    let end = |error| Update::Downloaded(scope.clone(), Err(Error::Download(error)));
    updates.send(begin(42))?;
    rt.frame(0.);
    rt.frame(0.);
    let tree = rt.accessibility_json().to_string();
    assert!(tree.contains("Downloading Heat, 42% of 2.0 GB"), "{tree}");
    updates.send(end(DownloadError::Verification))?;
    rt.frame(0.);
    rt.frame(0.);
    assert!(rt.find("download-transfer").is_none() && rt.state.status.is_empty());
    rt.click("retry-download-0");
    let mut sent = commands.try_iter();
    assert!(sent.any(|cmd| matches!(cmd, Command::DownloadAgain(key) if key == "101")));
    // It is one download, however often it is tried. Canceling it leaves nothing.
    updates.send(begin(0))?;
    rt.frame(0.);
    rt.frame(0.);
    assert!(rt.state.downloads.failed.is_empty() && rt.find("cancel-download").is_some());
    updates.send(end(DownloadError::Canceled))?;
    rt.frame(0.);
    assert!(rt.state.downloads.failed.is_empty() && rt.state.downloads.transfer.is_none());
    // Somewhere else in the app, a message says it.
    rt.state.open_home();
    rt.state.status.clear();
    updates.send(begin(1))?;
    updates.send(end(DownloadError::Verification))?;
    rt.frame(0.);
    assert!(rt.state.status.starts_with("Heat was not downloaded."));
    Ok(())
}
