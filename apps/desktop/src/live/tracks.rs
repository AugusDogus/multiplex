//! Switching audio and subtitles, and going back when a switch fails.
use super::{Update, Worker, plex_selection};
use crate::{
    catalog::PlaybackDetails,
    in_window::Setting,
    net::{Error, PlexTracks, Result, TrackPlayback},
    playback_defaults::{Language, Pick},
    quality::{Quality, Subtitles},
};

fn select(details: &mut PlaybackDetails, kind: u8, id: u64) {
    for s in &mut details.streams {
        if s.stream_type == kind {
            s.selected = s.id == id;
        }
    }
}

impl Worker {
    fn local_track(&mut self, setting: Setting) -> Result<()> {
        let player = self.player.as_mut().ok_or(Error::Media)?;
        if let Setting::External(id) = setting {
            let key = self
                .details
                .streams
                .iter()
                .find(|s| s.stream_type == 3 && s.id == id)
                .and_then(|s| s.key.as_deref())
                .ok_or(Error::Media)?;
            player.external(&self.session, key)
        } else {
            Ok(player.configure(setting)?)
        }
    }

    // A ready HLS stream already contains the new audio, but a text sidecar
    // still has to load. On failure the unburned video can keep playing.
    pub(super) fn commit_reload(&mut self, mut candidate: PlaybackDetails) -> Result<()> {
        let mut result = Ok(());
        if self.transcode.is_some() {
            self.apply_tracks = false;
            if let Some(stream) = candidate.selected(3)
                && stream.key.is_some()
                && !stream.bitmap()
            {
                result = self.local_track(Setting::External(stream.id));
                if result.is_err() {
                    self.picking = false;
                    select(&mut candidate, 3, 0);
                }
            }
        }
        self.commit_streams(candidate);
        result
    }

    /// Tells the app when it changes whether the server has to convert this title in any case.
    pub(super) fn tell_converted(&mut self) {
        let audio = self.details.effective_audio().map(|s| s.id);
        let converted = self.direct_failed || (audio.is_some() && self.missing_audio == audio);
        if std::mem::replace(&mut self.told_converted, converted) != converted {
            (self.send)(Update::Converted(converted));
        }
    }

    fn commit_streams(&mut self, candidate: PlaybackDetails) {
        let audio = self.details.selected_index(2);
        let subtitle = self.details.selected(3).map(|s| s.id);
        self.details.streams = candidate.streams;
        self.tell_converted();
        if let Some(index) = self.details.selected_index(2)
            && Some(index) != audio
        {
            (self.send)(Update::Setting(Setting::Audio(index)));
        }
        let selected = self.details.selected(3);
        if selected.map(|s| s.id) != subtitle {
            let setting = match selected {
                Some(stream) if stream.key.is_some() => Setting::External(stream.id),
                _ => Setting::Subtitle(self.details.selected_index(3)),
            };
            (self.send)(Update::Setting(setting));
        }
        if std::mem::take(&mut self.picking)
            && let Some(video) = self.video()
        {
            let pick = Pick {
                video,
                audio: self.details.effective_audio().map(|s| s.id),
                subtitle: self.details.selected(3).map(|s| s.id),
            };
            self.picks.remember(pick.clone());
            (self.send)(Update::Picked(pick));
        }
    }

    /// The video playing, by the name picks go under.
    fn video(&self) -> Option<String> {
        let part = self.details.part_id?;
        let machine = &self.session.endpoint.machine_identifier;
        Some(format!("{machine}/{part}"))
    }

    /// Selects what the video in `self.details` starts with: the tracks picked for it before, else
    /// the viewer's defaults. Returns whether they differ from what Plex has selected.
    pub(super) fn select_starting_tracks(&mut self) -> bool {
        let chosen = |details: &PlaybackDetails| {
            let audio = details.effective_audio().map(|s| s.id);
            (audio, details.selected(3).map(|s| s.id))
        };
        let plex = chosen(&self.details);
        let picked = self.video().and_then(|video| {
            let pick = self.picks.get(&video)?;
            // The file may have been replaced since.
            let known = |id: Option<u64>| {
                id.is_none_or(|id| self.details.streams.iter().any(|s| s.id == id))
            };
            (known(pick.audio) && known(pick.subtitle)).then_some((pick.audio, pick.subtitle))
        });
        let (audio, subtitle) = picked.unwrap_or_else(|| {
            let device = Language::of_device().map(|language| language.tag.as_str());
            self.defaults.tracks(&self.details, device)
        });
        if (audio, subtitle) == plex {
            return false;
        }
        if let Some(audio) = audio {
            select(&mut self.details, 2, audio);
        }
        select(&mut self.details, 3, subtitle.unwrap_or(0));
        true
    }

    pub(super) fn restore_tracks(&mut self) -> Result<()> {
        if self.transcode.is_none()
            && let Some(index) = self.details.selected_index(2)
        {
            self.switch_track(Setting::Audio(index))?;
            if self.transcode.is_some() {
                // A missing local audio track triggered a new HLS load.
                return Ok(());
            }
        }
        if let Some(stream) = self.details.selected(3)
            && !stream.bitmap()
        {
            if stream.key.is_some() {
                if let Err(error) = self.local_track(Setting::External(stream.id)) {
                    select(&mut self.details, 3, 0);
                    (self.send)(Update::Setting(Setting::Subtitle(None)));
                    return Err(error);
                }
            } else if self.transcode.is_none()
                && let Some(index) = self.details.selected_index(3)
            {
                self.switch_track(Setting::Subtitle(Some(index)))?;
            }
        }
        Ok(())
    }

    pub(super) fn switch_track(&mut self, setting: Setting) -> Result<()> {
        let (kind, id) = match setting {
            Setting::Subtitle(None) => (3, 0),
            Setting::External(id)
                if self
                    .details
                    .streams
                    .iter()
                    .any(|s| s.id == id && s.stream_type == 3 && s.key.is_some()) =>
            {
                (3, id)
            }
            Setting::Audio(i) | Setting::Subtitle(Some(i)) => {
                let kind = if matches!(setting, Setting::Audio(_)) {
                    2
                } else {
                    3
                };
                let stream = self
                    .details
                    .embedded(kind)
                    .nth(usize::try_from(i).map_err(|_| Error::Media)?)
                    .ok_or(Error::Media)?;
                (kind, stream.id)
            }
            _ => return Err(Error::Media),
        };
        let bitmap = self
            .details
            .streams
            .iter()
            .any(|s| s.id == id && s.bitmap());
        let hls = self.transcode.is_some()
            || self
                .direct
                .as_ref()
                .is_some_and(|url| url.path().ends_with(".m3u8"));
        let replan = hls
            || bitmap
            || match self.local_track(setting) {
                Ok(()) => false,
                Err(Error::Playback(crate::playback::PlaybackError::MissingTrack))
                    if !matches!(setting, Setting::External(_)) =>
                {
                    true
                }
                Err(error) => return Err(error),
            };
        let mut next = self.active_details().clone();
        let restore_direct = matches!(setting, Setting::Subtitle(None))
            && self.quality == Quality::Original
            && self.transcode.is_some()
            && Subtitles::for_details(&next) == Subtitles::Burn
            && next
                .effective_audio()
                .is_none_or(|s| self.missing_audio != Some(s.id));
        select(&mut next, kind, id);
        if replan {
            let (audio, subtitle) = plex_selection(&next);
            if let Err(cause) = self
                .persist_streams(audio, subtitle)
                .and_then(|()| self.replan(&next, self.quality, !restore_direct))
            {
                return Err(self.abandon_switch(cause));
            }
        }
        if kind == 2 && !hls {
            self.missing_audio = replan.then_some(id);
        }
        if !replan && self.pending_switch.is_none() {
            self.commit_streams(next);
        } else if self.player.as_ref().is_some_and(|p| p.ready()) {
            self.pending_switch = None;
            self.commit_reload(next)?;
        } else {
            // Keep the previous selection until the replacement stream plays.
            self.pending_switch = Some(next);
        }
        Ok(())
    }

    pub(super) fn active_details(&self) -> &PlaybackDetails {
        self.pending_switch.as_ref().unwrap_or(&self.details)
    }

    // Restore the tracks of the surviving pipeline, even if still prerolling. A refusal leaves
    // the affected tracks unknown, so the next HLS plan reasserts them before it loads.
    pub(super) fn abandon_switch(&mut self, cause: Error) -> Error {
        self.picking = false;
        let (audio, subtitle) = plex_selection(self.active_details());
        let plex = match self.persist_streams(audio, subtitle) {
            Ok(()) => PlexTracks::Committed,
            Err(_) => PlexTracks::Drifted,
        };
        let playback = if self.player.is_some() {
            TrackPlayback::Kept
        } else {
            TrackPlayback::Stopped
        };
        Error::TrackSwitch {
            cause: Box::new(cause),
            playback,
            plex,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{
        in_window::{InWindowPlayer, LivePlayer},
        live::{
            Command, ServerTrack, ServerTracks, support,
            tests::{
                AsyncPlayer, Fixture, Preroll, TestResult, async_transcode, with_direct_play,
                with_fixture,
            },
        },
        net::Client,
        playback::{MockVideoSurface, PlaybackBackend, PlaybackError, TransportState},
        playback_defaults::PlaybackDefaults,
    };
    use mpx_protocol::MediaKind;
    use std::{
        sync::Arc,
        thread,
        time::{Duration, Instant},
    };

    #[test]
    fn titles_start_with_the_viewers_defaults_until_they_pick_tracks() -> TestResult {
        with_fixture(|worker, fx| {
            for (id, code) in [(5, "eng"), (6, "jpn"), (10, "eng")] {
                let stream = worker.details.streams.iter_mut().find(|s| s.id == id);
                stream.ok_or("missing stream")?.language_code = Some(code.into());
            }
            let plex = worker.details.clone();
            let playing = |worker: &Worker| {
                let subtitle = worker.details.selected(3).map(|s| s.id);
                (worker.details.effective_audio().map(|s| s.id), subtitle)
            };
            assert!(!worker.select_starting_tracks());
            worker.handle(Command::Defaults(
                Box::new(PlaybackDefaults {
                    audio: Some("en".into()),
                    ..Default::default()
                }),
                Box::default(),
            ))?;
            assert!(worker.select_starting_tracks());
            assert_eq!(playing(worker), (Some(5), None));
            // Direct play picks them out of the file, so Plex is not told.
            assert!(fx.requests.try_recv().is_err());

            // A pick is remembered, and wins from then on.
            while fx.updates.try_recv().is_ok() {}
            worker.handle(Command::Configure(Setting::Audio(2)))?;
            let picked = fx.updates.try_iter().find_map(|update| match update {
                Update::Picked(pick) => Some(pick),
                _ => None,
            });
            let picked = picked.ok_or("the pick was not remembered")?;
            assert!(picked.video.ends_with("/42"));
            assert_eq!((picked.audio, picked.subtitle), (Some(7), None));
            worker.details = plex.clone();
            assert!(worker.select_starting_tracks());
            assert_eq!(playing(worker), (Some(7), None));

            // Unless the file was replaced by one without that track.
            worker.details = plex;
            worker.details.streams.retain(|s| s.id != 7);
            assert!(worker.select_starting_tracks());
            assert_eq!(playing(worker), (Some(5), None));
            Ok(())
        })
    }

    #[test]
    fn a_pick_that_fails_is_not_remembered_and_a_picked_quality_is_kept() -> TestResult {
        with_fixture(|worker, fx| {
            assert!(
                worker
                    .handle(Command::Configure(Setting::Audio(9)))
                    .is_err()
            );
            assert!(!worker.picking);
            let mut updates = fx.updates.try_iter();
            assert!(!updates.any(|update| matches!(update, Update::Picked(_))));
            worker.handle(Command::Configure(Setting::Quality(Quality::P720)))?;
            assert_eq!(worker.picked_quality, Some(Quality::P720));
            Ok(())
        })
    }

    #[test]
    fn failed_hls_track_switch_keeps_committed_tracks_and_reconciles_pms() -> TestResult {
        with_direct_play(|worker, requests| {
            worker.change_quality(Quality::P720, false)?;
            assert!(worker.transcode.is_some());
            assert!(requests.try_recv().is_err());

            let saved_direct = worker.direct.take();
            let Err(err) = worker.switch_track(Setting::Audio(2)) else {
                return Err("plan without direct stream should fail".into());
            };
            assert!(matches!(
                err,
                Error::TrackSwitch {
                    playback: TrackPlayback::Kept,
                    plex: PlexTracks::Committed,
                    ..
                }
            ));
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(audio(worker), Some(6));
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert!(worker.player.is_some());

            // Simulate a refused restore leaving PMS drifted, then verify the
            // next quality change reconciles PMS back to committed audio 6.
            worker.direct = saved_direct;
            worker.server_tracks = confirmed(7, None);
            let old_session = worker.transcode.ok_or("missing HLS session")?;
            worker.change_quality(Quality::P480, false)?;
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(
                requests.try_recv()?,
                format!("/video/:/transcode/universal/stop?session={old_session}")
            );
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert_eq!(audio(worker), Some(6));
            Ok(())
        })
    }

    fn confirmed(audio: u64, subtitle: Option<u64>) -> ServerTracks {
        ServerTracks {
            audio: ServerTrack::Confirmed(Some(audio)),
            subtitle: ServerTrack::Confirmed(subtitle),
        }
    }

    fn audio(worker: &Worker) -> Option<u64> {
        worker.details.effective_audio().map(|stream| stream.id)
    }

    fn stop_request(worker: &Worker) -> std::result::Result<String, &'static str> {
        let session = worker.transcode.ok_or("missing HLS session")?;
        Ok(format!(
            "/video/:/transcode/universal/stop?session={session}"
        ))
    }

    fn default_french_audio() -> serde_json::Value {
        serde_json::json!([
            {"id":5,"streamType":2,"language":"English"},
            {"id":6,"streamType":2,"language":"French","default":true}
        ])
    }

    #[test]
    fn direct_play_restores_default_french_audio_on_playbin() -> TestResult {
        use gstreamer::prelude::ObjectExt;

        let dir = tempfile::tempdir()?;
        let path = dir.path().join("bilingual.mp4");
        assert!(
            std::process::Command::new("ffmpeg")
                .args(["-loglevel", "error"])
                .args(["-f", "lavfi", "-i", "testsrc2=size=96x64"])
                .args(["-f", "lavfi", "-i", "sine=frequency=440"])
                .args(["-f", "lavfi", "-i", "sine=frequency=880"])
                .args(["-map", "0:v", "-map", "1:a", "-map", "2:a"])
                .args([
                    "-metadata:s:a:0",
                    "language=eng",
                    "-metadata:s:a:1",
                    "language=fra"
                ])
                .args(["-disposition:a:0", "0", "-disposition:a:1", "default"])
                .args(["-c:v", "libx264", "-c:a", "aac", "-t", "2"])
                .arg(&path)
                .status()?
                .success()
        );
        with_direct_play(|worker, requests| {
            worker.details.streams = serde_json::from_value(default_french_audio())?;
            worker.server_tracks = ServerTracks::from_details(&worker.details);
            let mut player = InWindowPlayer::new(rune::NativeSurface::new())?;
            let playbin = player.playbin();
            let sink = gstreamer::ElementFactory::make("fakesink")
                .property("sync", true)
                .build()?;
            playbin.set_property("audio-sink", &sink);
            let url = url::Url::from_file_path(path).map_err(|_| "clip path")?;
            player.load(url.as_str(), MediaKind::Movie, 2000)?;
            let start = Instant::now();
            while !player.ready() {
                assert!(
                    start.elapsed() < Duration::from_secs(6),
                    "audio preroll timed out"
                );
                thread::sleep(Duration::from_millis(10));
                player.tick(0)?;
            }
            assert_eq!(playbin.property::<i32>("n-audio"), 2);
            let wait_for_audio = |index| {
                let start = Instant::now();
                while playbin.property::<i32>("current-audio") != index
                    && start.elapsed() < Duration::from_secs(3)
                {
                    thread::sleep(Duration::from_millis(10));
                }
                assert_eq!(playbin.property::<i32>("current-audio"), index);
            };
            // Force a real switch even if the demuxer already honored the container default.
            player.configure(Setting::Audio(0))?;
            wait_for_audio(0);
            player.pause()?;
            worker.player = Some(Box::new(player));
            worker.restore_tracks()?;
            // playbin reports the new track once audio buffers flow again.
            worker.player.as_mut().ok_or("player")?.play()?;
            wait_for_audio(1);
            assert!(worker.transcode.is_none());
            assert!(requests.try_recv().is_err());
            Ok(())
        })
    }

    #[test]
    fn picker_direct_play_and_pms_recovery_use_the_same_audio() -> TestResult {
        let selected = serde_json::json!([
            {"id":5,"streamType":2,"default":true},{"id":6,"streamType":2,"selected":true}
        ]);
        let unflagged = serde_json::json!([{"id":5,"streamType":2},{"id":7,"streamType":2}]);
        for (streams, index, id, other) in [
            (selected, 1, 6, 5),
            (default_french_audio(), 1, 6, 5),
            (unflagged, 0, 5, 7),
        ] {
            with_fixture(|worker, fx| {
                worker.details.streams = serde_json::from_value(streams)?;
                worker.server_tracks = ServerTracks::from_details(&worker.details);
                let picker =
                    crate::state::Cinema::new(rune::NativeSurface::new(), worker.details.clone());
                assert_eq!(picker.audio, index);
                let configured = std::rc::Rc::new(std::cell::Cell::new(None));
                worker.player = Some(Box::new(AsyncPlayer {
                    surface: MockVideoSurface::new(16, 16)?,
                    preroll: std::rc::Rc::new(std::cell::Cell::new(Preroll::Ready)),
                    configured_audio: configured.clone(),
                }));
                worker.restore_tracks()?;
                assert_eq!(configured.get(), Some(index));
                assert!(worker.transcode.is_none());
                assert!(fx.requests.try_recv().is_err());

                worker.change_quality(Quality::P720, false)?;
                fx.puts.send(support::PutReply::Drop)?;
                assert!(matches!(
                    worker.switch_track(Setting::Audio(1 - index)),
                    Err(Error::TrackSwitch {
                        plex: PlexTracks::Committed,
                        ..
                    })
                ));
                assert_eq!(
                    fx.requests.try_recv()?,
                    format!("/library/parts/42?audioStreamID={other}&allParts=1")
                );
                assert_eq!(
                    fx.requests.try_recv()?,
                    format!("/library/parts/42?audioStreamID={id}&allParts=1")
                );
                assert_eq!(worker.server_tracks, confirmed(id, None));
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn default_audio_flag_wins_over_first_track_for_picker_and_recovery() -> TestResult {
        with_fixture(|worker, fx| {
            worker.details.streams = serde_json::from_value(serde_json::json!([
                {"id":5,"streamType":2},{"id":6,"streamType":2,"default":true},{"id":7,"streamType":2}
            ]))?;
            worker.server_tracks = ServerTracks::from_details(&worker.details);
            assert_eq!(worker.details.selected_index(2), Some(1));
            assert_eq!(worker.server_tracks, confirmed(6, None));
            worker.change_quality(Quality::P720, false)?;
            fx.puts.send(support::PutReply::Drop)?;
            assert!(matches!(
                worker.switch_track(Setting::Audio(2)),
                Err(Error::TrackSwitch {
                    plex: PlexTracks::Committed,
                    ..
                })
            ));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(worker.details.selected_index(2), Some(1));
            worker.switch_track(Setting::Audio(2))?;
            assert_eq!(worker.details.selected_index(2), Some(2));
            Ok(())
        })
    }

    #[test]
    fn ambiguous_audio_put_preserves_saved_external_subtitle_on_recovery() -> TestResult {
        with_fixture(|worker, fx| {
            select(&mut worker.details, 3, 10);
            worker.server_tracks = ServerTracks::from_details(&worker.details);
            worker.change_quality(Quality::P720, false)?;
            fx.puts.send(support::PutReply::Drop)?;
            assert!(matches!(
                worker.switch_track(Setting::Audio(2)),
                Err(Error::TrackSwitch {
                    plex: PlexTracks::Committed,
                    ..
                })
            ));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert!(fx.requests.try_recv().is_err());
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert_eq!(worker.details.selected(3).map(|s| s.id), Some(10));
            Ok(())
        })
    }

    #[test]
    fn dropped_audio_put_restores_the_first_track_without_selected_flags() -> TestResult {
        for refused in [false, true] {
            with_fixture(|worker, fx| {
                select(&mut worker.details, 2, 0);
                worker.server_tracks = ServerTracks::from_details(&worker.details);
                assert_eq!(worker.server_tracks, confirmed(5, None));
                assert_eq!(worker.details.selected_index(2), Some(0));
                worker.change_quality(Quality::P720, false)?;
                assert!(fx.requests.try_recv().is_err());
                fx.puts.send(support::PutReply::Drop)?;
                if refused {
                    fx.puts.send(support::PutReply::Refuse(503))?;
                }
                assert!(matches!(
                    worker.switch_track(Setting::Audio(2)),
                    Err(Error::TrackSwitch { .. })
                ));
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=7&allParts=1"
                );
                let restore = "/library/parts/42?audioStreamID=5&allParts=1";
                assert_eq!(fx.requests.try_recv()?, restore);
                assert_eq!(
                    worker.server_tracks,
                    if refused {
                        ServerTracks {
                            audio: ServerTrack::Unknown,
                            subtitle: ServerTrack::Confirmed(None),
                        }
                    } else {
                        confirmed(5, None)
                    }
                );

                let stop = stop_request(worker)?;
                worker.change_quality(Quality::P480, false)?;
                if refused {
                    assert_eq!(fx.requests.try_recv()?, restore);
                }
                assert_eq!(fx.requests.try_recv()?, stop);
                assert_eq!(worker.server_tracks, confirmed(5, None));
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn ambiguous_put_failure_reasserts_committed_tracks_before_next_transcode() -> TestResult {
        with_fixture(|worker, fx| {
            worker.change_quality(Quality::P1080, false)?;
            assert!(fx.requests.try_recv().is_err());

            // PMS applies audio 7 but the response is lost, then refuses the restore.
            fx.puts.send(support::PutReply::Drop)?;
            fx.puts.send(support::PutReply::Refuse(503))?;
            let Err(Error::TrackSwitch {
                cause,
                playback,
                plex,
            }) = worker.switch_track(Setting::Audio(2))
            else {
                return Err("an unacknowledged PUT should fail the switch".into());
            };
            assert!(matches!(*cause, Error::Transport(_)));
            assert_eq!((playback, plex), (TrackPlayback::Kept, PlexTracks::Drifted));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(
                worker.server_tracks,
                ServerTracks {
                    audio: ServerTrack::Unknown,
                    subtitle: ServerTrack::Confirmed(None)
                }
            );
            assert_eq!(audio(worker), Some(6));

            let stop = stop_request(worker)?;
            worker.change_quality(Quality::P720, false)?;
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert_eq!(fx.requests.try_recv()?, stop);
            assert_eq!(worker.server_tracks, confirmed(6, None));

            let stop = stop_request(worker)?;
            worker.change_quality(Quality::P480, false)?;
            assert_eq!(fx.requests.try_recv()?, stop);
            assert!(fx.requests.try_recv().is_err());
            Ok(())
        })
    }

    #[test]
    fn refused_subtitle_restore_clears_the_burned_pick_before_next_transcode() -> TestResult {
        with_fixture(|worker, fx| {
            let saved_direct = worker.direct.take();
            fx.puts.send(support::PutReply::Apply)?;
            fx.puts.send(support::PutReply::Refuse(503))?;
            let Err(Error::TrackSwitch { playback, plex, .. }) =
                worker.switch_track(Setting::Subtitle(Some(0)))
            else {
                return Err("plan without direct stream should fail".into());
            };
            assert_eq!((playback, plex), (TrackPlayback::Kept, PlexTracks::Drifted));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=8&allParts=1"
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=0&allParts=1"
            );
            assert_eq!(
                worker.server_tracks,
                ServerTracks {
                    audio: ServerTrack::Confirmed(Some(6)),
                    subtitle: ServerTrack::Unknown
                }
            );
            assert!(worker.details.selected(3).is_none());

            worker.direct = saved_direct;
            worker.change_quality(Quality::P720, false)?;
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=0&allParts=1"
            );
            assert_eq!(worker.server_tracks, confirmed(6, None));

            let stop = stop_request(worker)?;
            worker.change_quality(Quality::P480, false)?;
            assert_eq!(fx.requests.try_recv()?, stop);
            assert!(fx.requests.try_recv().is_err());
            Ok(())
        })
    }

    /// Moves playback to a prerolled 720p transcode on an [`AsyncPlayer`], then
    /// switches to audio 7, which stays pending until the test resolves its preroll.
    fn pending_audio_switch(
        worker: &mut Worker,
        fx: &Fixture,
    ) -> std::result::Result<std::rc::Rc<std::cell::Cell<Preroll>>, Box<dyn std::error::Error>>
    {
        let preroll = async_transcode(worker, fx)?;
        let stop = stop_request(worker)?;
        worker.handle(Command::Configure(Setting::Audio(2)))?;
        assert_eq!(
            fx.requests.try_recv()?,
            "/library/parts/42?audioStreamID=7&allParts=1"
        );
        assert_eq!(fx.requests.try_recv()?, stop);
        worker.tick()?;
        assert_eq!(preroll.get(), Preroll::Loading);
        assert_eq!(audio(worker), Some(6));
        assert!(worker.pending_switch.is_some());
        assert!(
            !fx.updates
                .try_iter()
                .any(|update| matches!(update, Update::Setting(_)))
        );
        Ok(preroll)
    }

    #[test]
    fn subtitle_switch_during_audio_preroll_preserves_pending_audio_and_emits_both_settings()
    -> TestResult {
        for refused in [false, true] {
            with_fixture(|worker, fx| {
                let preroll = pending_audio_switch(worker, fx)?;
                let stop = stop_request(worker)?;
                if refused {
                    fx.puts.send(support::PutReply::Refuse(503))?;
                }
                let result = worker.handle(Command::Configure(Setting::Subtitle(Some(0))));
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=7&subtitleStreamID=8&allParts=1"
                );
                if refused {
                    assert!(matches!(
                        result,
                        Err(Error::TrackSwitch {
                            playback: TrackPlayback::Kept,
                            plex: PlexTracks::Committed,
                            ..
                        })
                    ));
                    assert_eq!(
                        fx.requests.try_recv()?,
                        "/library/parts/42?audioStreamID=7&subtitleStreamID=0&allParts=1"
                    );
                } else {
                    result?;
                    assert_eq!(fx.requests.try_recv()?, stop);
                }
                assert_eq!(audio(worker), Some(6));
                assert!(worker.details.selected(3).is_none());
                assert!(
                    !fx.updates
                        .try_iter()
                        .any(|u| matches!(u, Update::Setting(_)))
                );
                preroll.set(Preroll::Ready);
                worker.tick()?;
                let subtitle = (!refused).then_some(8);
                assert_eq!(audio(worker), Some(7));
                assert_eq!(worker.details.selected(3).map(|s| s.id), subtitle);
                assert_eq!(worker.server_tracks, confirmed(7, subtitle));
                let mut settings = fx
                    .updates
                    .try_iter()
                    .filter(|u| matches!(u, Update::Setting(_)));
                assert!(matches!(
                    settings.next(),
                    Some(Update::Setting(Setting::Audio(2)))
                ));
                if !refused {
                    assert!(matches!(
                        settings.next(),
                        Some(Update::Setting(Setting::Subtitle(Some(0))))
                    ));
                }
                assert!(settings.next().is_none());
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn preroll_commit_preserves_up_next_dismissal() -> TestResult {
        with_fixture(|worker, fx| {
            let episode = worker.session.children("205")?.pop();
            let episode = episode.and_then(|item| item.playable("multiplex-local-pms"));
            worker.details.next = Some(Box::new(episode.ok_or("missing fixture episode")?));
            let preroll = pending_audio_switch(worker, fx)?;
            worker.handle(Command::Dismiss)?;
            assert!(worker.details.next.is_none());
            preroll.set(Preroll::Ready);
            worker.tick()?;
            assert_eq!(audio(worker), Some(7));
            assert!(worker.details.next.is_none());
            Ok(())
        })
    }

    #[test]
    fn refused_second_pick_restores_the_prerolling_audio_until_it_resolves() -> TestResult {
        for outcome in [Preroll::Ready, Preroll::Fails] {
            with_fixture(|worker, fx| {
                let preroll = pending_audio_switch(worker, fx)?;
                fx.puts.send(support::PutReply::Refuse(503))?;
                let Err(Error::TrackSwitch {
                    cause,
                    playback: TrackPlayback::Kept,
                    ..
                }) = worker.handle(Command::Configure(Setting::Audio(0)))
                else {
                    return Err("the second pick should fail without replacing audio 7".into());
                };
                assert!(matches!(*cause, Error::Status(_, 503)));
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=5&allParts=1"
                );
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=7&allParts=1"
                );
                assert_eq!(worker.server_tracks, confirmed(7, None));
                assert_eq!(audio(worker), Some(6));

                let stop = stop_request(worker)?;
                preroll.set(outcome);
                if outcome == Preroll::Ready {
                    worker.tick()?;
                    assert_eq!(audio(worker), Some(7));
                    assert_eq!(worker.server_tracks, confirmed(7, None));
                } else {
                    assert!(matches!(worker.tick(), Err(Error::TrackSwitch { .. })));
                    assert_eq!(fx.requests.try_recv()?, stop);
                    assert_eq!(
                        fx.requests.try_recv()?,
                        "/library/parts/42?audioStreamID=6&allParts=1"
                    );
                    assert_eq!(audio(worker), Some(6));
                    assert_eq!(worker.server_tracks, confirmed(6, None));
                }
                assert!(worker.pending_switch.is_none());
                assert!(fx.requests.try_recv().is_err());
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn local_subtitle_pick_supersedes_pending_off_on_return_to_direct_play() -> TestResult {
        with_fixture(|worker, fx| {
            worker.handle(Command::Configure(Setting::Subtitle(Some(0))))?;
            assert!(
                fx.updates
                    .try_iter()
                    .any(|u| matches!(u, Update::Setting(Setting::Subtitle(Some(0)))))
            );
            let preroll = std::rc::Rc::new(std::cell::Cell::new(Preroll::Ready));
            worker.player = Some(Box::new(AsyncPlayer {
                surface: MockVideoSurface::new(16, 16)?,
                preroll: preroll.clone(),
                configured_audio: Default::default(),
            }));
            worker.handle(Command::Configure(Setting::Subtitle(None)))?;
            assert!(worker.transcode.is_none());
            assert_eq!(preroll.get(), Preroll::Loading);
            worker.handle(Command::Configure(Setting::Subtitle(Some(1))))?;
            preroll.set(Preroll::Ready);
            worker.tick()?;
            assert_eq!(worker.details.selected(3).map(|s| s.id), Some(9));
            let mut settings = fx
                .updates
                .try_iter()
                .filter(|u| matches!(u, Update::Setting(_)));
            assert!(matches!(
                settings.next(),
                Some(Update::Setting(Setting::Subtitle(Some(1))))
            ));
            assert!(settings.next().is_none());
            Ok(())
        })
    }

    #[test]
    fn saved_sidecar_needs_no_clear_and_a_failed_reattach_keeps_new_audio() -> TestResult {
        with_fixture(|worker, fx| {
            select(&mut worker.details, 3, 10);
            worker.server_tracks = ServerTracks::from_details(&worker.details);
            worker.change_quality(Quality::P720, false)?;
            assert!(fx.requests.try_recv().is_err());
            assert!(matches!(
                worker.handle(Command::Configure(Setting::Audio(2))),
                Err(Error::Status(_, 404))
            ));
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=7&allParts=1"
            );
            assert_eq!(audio(worker), Some(7));
            assert!(worker.details.selected(3).is_none());
            let mut settings = fx
                .updates
                .try_iter()
                .filter(|u| matches!(u, Update::Setting(_)));
            assert!(matches!(
                settings.next(),
                Some(Update::Setting(Setting::Audio(2)))
            ));
            assert!(matches!(
                settings.next(),
                Some(Update::Setting(Setting::Subtitle(None)))
            ));
            Ok(())
        })
    }

    #[test]
    fn missing_external_subtitle_keeps_the_direct_play_selection() -> TestResult {
        with_fixture(|worker, fx| {
            worker.handle(Command::Configure(Setting::Subtitle(Some(1))))?;
            assert!(
                fx.updates
                    .try_iter()
                    .any(|u| matches!(u, Update::Setting(Setting::Subtitle(Some(1)))))
            );
            assert!(matches!(
                worker.handle(Command::Configure(Setting::External(10))),
                Err(Error::Status(_, 404))
            ));
            assert_eq!(worker.details.selected(3).map(|s| s.id), Some(9));
            assert!(
                !fx.updates
                    .try_iter()
                    .any(|u| matches!(u, Update::Setting(_)))
            );
            Ok(())
        })
    }

    #[test]
    fn missing_external_subtitle_after_preroll_reports_off_and_keeps_playing() -> TestResult {
        with_fixture(|worker, fx| {
            let preroll = async_transcode(worker, fx)?;
            worker.handle(Command::Configure(Setting::Subtitle(Some(0))))?;
            preroll.set(Preroll::Ready);
            worker.tick()?;
            assert_eq!(worker.server_tracks, confirmed(6, Some(8)));
            worker.handle(Command::Configure(Setting::External(10)))?;
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert_eq!(preroll.get(), Preroll::Loading);
            assert_eq!(worker.details.selected(3).map(|stream| stream.id), Some(8));
            preroll.set(Preroll::Ready);
            worker.tick()?;
            assert!(worker.details.selected(3).is_none());
            assert!(worker.player.is_some());
            let updates: Vec<_> = fx.updates.try_iter().collect();
            assert!(
                !updates
                    .iter()
                    .any(|u| matches!(u, Update::Setting(Setting::External(_))))
            );
            assert!(
                updates
                    .iter()
                    .any(|u| matches!(u, Update::Setting(Setting::Subtitle(None))))
            );
            assert!(
                updates
                    .iter()
                    .any(|u| matches!(u, Update::Status(message) if message.contains("does not have that any more")))
            );
            Ok(())
        })
    }

    #[test]
    fn async_track_switch_commits_once_the_stream_plays() -> TestResult {
        for quality in [None, Some(Quality::P480)] {
            with_fixture(|worker, fx| {
                let preroll = pending_audio_switch(worker, fx)?;
                if let Some(quality) = quality {
                    let stop = stop_request(worker)?;
                    worker.change_quality(quality, false)?;
                    assert_eq!(fx.requests.try_recv()?, stop);
                    assert_eq!(audio(worker), Some(6));
                }
                preroll.set(Preroll::Ready);
                worker.tick()?;
                assert_eq!(audio(worker), Some(7));
                assert!(worker.pending_switch.is_none());
                assert!(
                    fx.updates
                        .try_iter()
                        .any(|update| matches!(update, Update::Setting(Setting::Audio(2))))
                );
                assert_eq!(worker.server_tracks, confirmed(7, None));
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn failed_quality_load_during_audio_preroll_restores_committed_pms_audio() -> TestResult {
        with_fixture(|worker, fx| {
            let preroll = pending_audio_switch(worker, fx)?;
            let stop = stop_request(worker)?;
            preroll.set(Preroll::FailLoad);
            assert!(matches!(
                worker.change_quality(Quality::P480, false),
                Err(Error::TrackSwitch {
                    playback: TrackPlayback::Stopped,
                    plex: PlexTracks::Committed,
                    ..
                })
            ));
            assert_eq!(fx.requests.try_recv()?, stop);
            assert!(
                fx.requests
                    .try_recv()?
                    .starts_with("/video/:/transcode/universal/stop?session=")
            );
            assert_eq!(
                fx.requests.try_recv()?,
                "/library/parts/42?audioStreamID=6&allParts=1"
            );
            assert!(fx.requests.try_recv().is_err());
            assert_eq!(worker.server_tracks, confirmed(6, None));
            assert!(worker.player.is_none());
            assert!(worker.pending_switch.is_none());
            Ok(())
        })
    }

    #[test]
    fn async_track_switch_failure_keeps_committed_tracks_and_restores_pms() -> TestResult {
        for (restore, expected_plex, expected_server) in [
            (
                support::PutReply::Apply,
                PlexTracks::Committed,
                confirmed(6, None),
            ),
            (
                support::PutReply::Refuse(503),
                PlexTracks::Drifted,
                ServerTracks {
                    audio: ServerTrack::Unknown,
                    subtitle: ServerTrack::Confirmed(None),
                },
            ),
        ] {
            with_fixture(|worker, fx| {
                let preroll = pending_audio_switch(worker, fx)?;
                let stop = stop_request(worker)?;
                fx.puts.send(restore)?;
                preroll.set(Preroll::Fails);
                let Err(Error::TrackSwitch {
                    cause,
                    playback,
                    plex,
                }) = worker.tick()
                else {
                    return Err("an async load failure should fail the pending switch".into());
                };
                assert!(matches!(
                    *cause,
                    Error::Playback(PlaybackError::Pipeline(_))
                ));
                assert_eq!((playback, plex), (TrackPlayback::Stopped, expected_plex));
                assert_eq!(fx.requests.try_recv()?, stop);
                assert_eq!(
                    fx.requests.try_recv()?,
                    "/library/parts/42?audioStreamID=6&allParts=1"
                );
                assert_eq!(worker.server_tracks, expected_server);
                assert_eq!(audio(worker), Some(6));
                assert!(worker.player.is_none());
                assert!(worker.pending_switch.is_none());
                assert!(
                    !fx.updates
                        .try_iter()
                        .any(|update| matches!(update, Update::Setting(_)))
                );
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn the_app_hears_when_the_server_has_to_convert_a_title_in_any_case() -> TestResult {
        with_fixture(|worker, fx| {
            let told = || -> Vec<bool> {
                let updates = fx.updates.try_iter();
                let converted = |update| match update {
                    Update::Converted(converted) => Some(converted),
                    _ => None,
                };
                updates.filter_map(converted).collect()
            };
            // An image subtitle alone says nothing about the file.
            worker.switch_track(Setting::Subtitle(Some(0)))?;
            worker.switch_track(Setting::Subtitle(None))?;
            assert!(told().is_empty());
            worker.missing_audio = worker.details.effective_audio().map(|s| s.id);
            worker.tell_converted();
            assert_eq!(told(), [true]);
            // This player has the other track.
            worker.switch_track(Setting::Audio(2))?;
            assert_eq!(told(), [false]);
            worker.fallback = true;
            worker.direct_failed = true;
            worker.switch_track(Setting::Audio(1))?;
            assert_eq!(told(), [true]);
            Ok(())
        })
    }

    #[test]
    fn missing_audio_and_transcoded_subtitles_replace_sessions_at_the_current_time()
    -> std::result::Result<(), Box<dyn std::error::Error>> {
        let listener = std::net::TcpListener::bind("127.0.0.1:0")?;
        let origin = format!("http://{}", listener.local_addr()?);
        let server = thread::spawn(move || support::serve(listener));
        let session = Client::new(Some(&origin))?.connect_with_token("account")?;
        let catalog = session.catalog()?;
        let mut worker = Worker::new(session, catalog, Arc::new(|_| {}), false);
        worker.playing_key = "101".into();
        worker.direct = Some(worker.session.stream("/library/parts/42/video.mp4")?);
        worker.details.part_id = Some(42);
        worker.details.streams = serde_json::from_value(serde_json::json!([
            {"id":7,"streamType":2},{"id":8,"streamType":3,"codec":"pgs"},
            {"id":9,"streamType":3,"codec":"srt","selected":true},
            {"id":10,"streamType":3,"codec":"ass","key":"/sidecar.ass"}
        ]))?;
        let details = worker.details.clone();
        assert_eq!(
            worker.plan(&details, Quality::Original, false, 0)?.path(),
            "/library/parts/42/video.mp4"
        );
        worker.details.streams[2].selected = false;
        worker.details.streams[3].selected = true;
        let external = worker.session.hls(
            "101",
            Quality::P720,
            uuid::Uuid::new_v4(),
            Subtitles::for_details(&worker.details),
            0,
        )?;
        assert!(
            external
                .query_pairs()
                .any(|(k, v)| k == "subtitles" && v == "none")
        );
        worker.details.streams[3].selected = false;
        let mut player = MockVideoSurface::new(16, 16)?;
        player.load("101", MediaKind::Movie, 120000)?;
        player.pause()?;
        player.seek_ms(25000)?;
        player.set_rate(1.5)?;
        worker.player = Some(Box::new(player));
        worker.switch_track(Setting::Subtitle(Some(1)))?;
        assert!(worker.transcode.is_none());
        worker.change_quality(Quality::P720, false)?;
        worker.restore_tracks()?;
        worker.change_quality(Quality::Original, false)?;
        worker.switch_track(Setting::Subtitle(None))?;
        let mut previous = None;
        for (setting, copy) in [
            (Setting::Audio(0), "1"),
            (Setting::Subtitle(Some(0)), "0"),
            (Setting::Subtitle(Some(1)), "0"),
            (Setting::Subtitle(None), "1"),
        ] {
            worker.switch_track(setting)?;
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(
                (tel.state, tel.position_ms, tel.playback_rate),
                (TransportState::Paused, 25000, 1.5)
            );
            let url = url::Url::parse(&tel.media_key)?;
            let params: std::collections::HashMap<_, _> = url.query_pairs().collect();
            assert_eq!(params["directStream"], copy);
            assert_eq!(params["directPlay"], "0");
            if copy == "0" {
                assert_eq!(params["subtitles"], "burn");
                assert_eq!(params["subtitleSize"], "100");
                // The mock rejects text track zero, which burned HLS does not expose.
                worker.restore_tracks()?;
            } else {
                assert_eq!(params["subtitles"], "none");
            }
            assert_eq!(
                worker.transcode,
                Some(uuid::Uuid::parse_str(&params["session"])?)
            );
            assert_ne!(worker.transcode, previous);
            previous = worker.transcode;
        }
        worker.stop();
        assert!(worker.transcode.is_none());
        worker.session.leave("room-1")?;
        server
            .join()
            .map_err(|_| "fixture thread")?
            .map_err(|e| e.to_string())?;
        Ok(())
    }
}
