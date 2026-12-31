//! Planning a stream: Direct Play or a transcode, and the tracks Plex must hold for it.
use super::{Flow, Update, Worker};
use crate::{
    catalog::PlaybackDetails,
    in_window::Setting,
    net::{Error, Result},
    playback::TransportState,
    quality::{Quality, Subtitles},
};

/// A failed PUT may have reached PMS. Only the tracks it included need recovery.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) enum ServerTrack {
    Confirmed(Option<u64>),
    Unknown,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(super) struct ServerTracks {
    pub(super) audio: ServerTrack,
    /// Only burned subtitles. A saved text sidecar needs no PMS change.
    pub(super) subtitle: ServerTrack,
}

/// The audio and burned subtitle PMS must hold to transcode `details`.
pub(super) fn plex_selection(details: &PlaybackDetails) -> (Option<u64>, Option<u64>) {
    let burned = details
        .selected(3)
        .filter(|_| Subtitles::for_details(details) == Subtitles::Burn);
    (
        details.effective_audio().map(|stream| stream.id),
        burned.map(|stream| stream.id),
    )
}

impl ServerTracks {
    pub(super) fn from_details(details: &PlaybackDetails) -> Self {
        let (audio, subtitle) = plex_selection(details);
        Self {
            audio: ServerTrack::Confirmed(audio),
            subtitle: ServerTrack::Confirmed(subtitle),
        }
    }
}

impl Worker {
    pub(super) fn stop_transcode(&mut self) {
        if let Some(id) = self.transcode.take()
            && let Err(e) = self.session.stop_transcode(id)
        {
            (self.send)(Update::Status(e.to_string()));
        }
    }

    // Direct Play changes tracks locally. PMS transcodes the selections saved on the part.
    // Subtitle 0 turns subtitles off. Never clear a saved sidecar on audio-only recovery.
    pub(super) fn persist_streams(
        &mut self,
        audio: Option<u64>,
        subtitle: Option<u64>,
    ) -> Result<()> {
        let send_subtitle = (self.server_tracks.subtitle != ServerTrack::Confirmed(subtitle))
            .then_some(subtitle.unwrap_or(0));
        // Include a prerolling audio change in the replacement subtitle selection.
        let pending_audio = send_subtitle.is_some()
            && self.pending_switch.is_some()
            && self.details.effective_audio().map(|s| s.id) != audio;
        let send_audio = audio
            .filter(|_| pending_audio || self.server_tracks.audio != ServerTrack::Confirmed(audio));
        if send_audio.is_none() && send_subtitle.is_none() {
            return Ok(());
        }
        let part = self.details.part_id.ok_or(Error::Media)?;
        let result = self.session.select_streams(part, send_audio, send_subtitle);
        let after_put = |id| {
            if result.is_ok() {
                ServerTrack::Confirmed(id)
            } else {
                ServerTrack::Unknown
            }
        };
        if send_audio.is_some() {
            self.server_tracks.audio = after_put(audio);
        }
        if send_subtitle.is_some() {
            self.server_tracks.subtitle = after_put(subtitle);
        }
        result
    }

    // Plans `details`, which a track switch commits only after its stream loads. Whoever loads it
    // seeks to `at_ms`.
    pub(super) fn plan(
        &mut self,
        details: &PlaybackDetails,
        quality: Quality,
        force_hls: bool,
        at_ms: u64,
    ) -> Result<url::Url> {
        let direct = self.direct.as_ref().ok_or(Error::Media)?;
        let subtitles = Subtitles::for_details(details);
        let use_hls = force_hls
            || quality != Quality::Original
            || details.selected(3).is_some_and(|stream| stream.bitmap())
            || direct.path() == "/video/:/transcode/universal/start.m3u8";
        let id = uuid::Uuid::new_v4();
        let url = if use_hls {
            // Also reconciles a pick left on PMS by a failed restore. A refusal
            // aborts here, before the current stream stops.
            let (audio, subtitle) = plex_selection(details);
            self.persist_streams(audio, subtitle)?;
            let hls = self
                .session
                .hls(&self.playing_key, quality, id, subtitles, at_ms)?;
            self.session.prime_transcode(&hls)?;
            hls
        } else {
            direct.clone()
        };
        self.stop_transcode();
        self.transcode = use_hls.then_some(id);
        self.quality = quality;
        self.apply_tracks = true;
        self.fallback = !use_hls && !url.path().ends_with(".m3u8");
        Ok(url)
    }

    pub(super) fn change_quality(&mut self, quality: Quality, force_hls: bool) -> Result<()> {
        let switching = self.pending_switch.is_some();
        let details = self.active_details().clone();
        self.replan(&details, quality, force_hls).map_err(|error| {
            // A failed reload stops the pending pipeline. Planning errors leave it intact.
            if switching && self.player.is_none() {
                self.abandon_switch(error)
            } else {
                error
            }
        })
    }

    // Playback continues if planning fails. A failed load stops it, because the
    // player has already dropped the old stream.
    pub(super) fn replan(
        &mut self,
        details: &PlaybackDetails,
        quality: Quality,
        force_hls: bool,
    ) -> Result<()> {
        let player = self.player.as_mut().ok_or(Error::Media)?;
        let mut tel = player.telemetry();
        if matches!(self.flow, Flow::Stopped(_)) {
            tel.position_ms = self.place_ms;
            tel.state = match &self.lost {
                Some(lost) if !lost.plays() => TransportState::Paused,
                _ => TransportState::Playing,
            };
            if let Some(room) = &self.room {
                let (clock, now_ms) = (&room.state.syncplay, crate::net::now_ms());
                // It went on meanwhile, unless nobody in it had a picture.
                let back = self.still.as_ref().filter(|still| still.was_gone);
                tel.position_ms = back
                    .and_then(|_| room.goes_back_to(now_ms))
                    .unwrap_or_else(|| clock.projected_position_ms(now_ms));
                tel.state = if clock.snapshot().paused {
                    TransportState::Paused
                } else {
                    TransportState::Playing
                };
            }
        } else if let Some(ms) = player.sample()? {
            tel.position_ms = ms;
        }
        let at_ms = player.prepared_from(tel.position_ms);
        let url = self.plan(details, quality, force_hls, at_ms)?;
        self.report_readiness(false);
        let player = self.player.as_mut().ok_or(Error::Media)?;
        let mut reload = || -> Result<()> {
            player.configure(Setting::Subtitle(None))?;
            self.chase.opens(crate::net::now_ms());
            player.load(url.as_str(), tel.media_kind, tel.duration_ms)?;
            if tel.state == TransportState::Paused {
                player.pause()?;
            }
            if tel.position_ms > 0 {
                player.seek_ms(tel.position_ms)?;
            }
            player.set_rate(tel.playback_rate)?;
            Ok(())
        };
        if let Err(error) = reload() {
            self.stop();
            return Err(error);
        }
        self.flows_anew();
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::live::tests::{TestResult, with_direct_play};

    #[test]
    fn lowering_quality_persists_local_audio_and_subtitles_before_hls() -> TestResult {
        for (subtitle, query) in [
            (None, "audioStreamID=7"),
            (Some(1), "audioStreamID=7&subtitleStreamID=9"),
        ] {
            with_direct_play(|worker, requests| {
                worker.switch_track(Setting::Audio(2))?;
                if let Some(index) = subtitle {
                    worker.switch_track(Setting::Subtitle(Some(index)))?;
                }
                assert!(worker.transcode.is_none());
                assert!(requests.try_recv().is_err());

                worker.change_quality(Quality::P720, false)?;
                assert_eq!(
                    requests.try_recv()?,
                    format!("/library/parts/42?{query}&allParts=1")
                );
                let tel = worker.player.as_ref().ok_or("player")?.telemetry();
                let url = url::Url::parse(&tel.media_key)?;
                assert_eq!(url.path(), "/video/:/transcode/universal/start.m3u8");

                let session = worker.transcode.ok_or("missing HLS session")?;
                worker.change_quality(Quality::P480, false)?;
                assert_eq!(
                    requests.try_recv()?,
                    format!("/video/:/transcode/universal/stop?session={session}")
                );
                Ok(())
            })?;
        }
        Ok(())
    }

    #[test]
    fn disabling_burned_subtitles_at_original_stops_hls_and_restores_direct_play() -> TestResult {
        with_direct_play(|worker, requests| {
            worker.switch_track(Setting::Subtitle(Some(0)))?;
            let burn = worker.transcode.ok_or("missing burn session")?;
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=8&allParts=1"
            );

            worker.switch_track(Setting::Subtitle(None))?;
            worker.restore_tracks()?;
            let tel = worker.player.as_ref().ok_or("player")?.telemetry();
            assert_eq!(
                url::Url::parse(&tel.media_key)?.path(),
                "/library/parts/42/video.mp4"
            );
            assert!(worker.transcode.is_none());
            assert_eq!(
                requests.try_recv()?,
                "/library/parts/42?subtitleStreamID=0&allParts=1"
            );
            assert_eq!(
                requests.try_recv()?,
                format!("/video/:/transcode/universal/stop?session={burn}")
            );
            Ok(())
        })
    }
}
