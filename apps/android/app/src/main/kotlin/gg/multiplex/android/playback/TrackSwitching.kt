package gg.multiplex.android.playback

import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.playback.AudioMime
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import java.util.Locale

/** How the playing video reaches the player, which decides how a track change is applied. */
sealed interface Transport {
    /** A direct-played file (server or download); the player demuxes every embedded track. */
    data object Direct : Transport

    /** A universal-transcoder session; [burnedSubtitleStreamId] is drawn into the video frames. */
    data class Transcode(val burnedSubtitleStreamId: Long?) : Transport

    /** HLS the server serves as-is (Live TV, `.m3u8` parts); only the player's own tracks change. */
    data object Fixed : Transport

    companion object {
        fun of(intent: PlaybackIntent): Transport = when (intent) {
            is PlaybackIntent.Direct -> Direct
            is PlaybackIntent.Hls -> if (intent.transcodeSession != null) Transcode(intent.burnedSubtitleStreamId) else Fixed
            is PlaybackIntent.Image -> Fixed
        }
    }
}

/** A pick in the audio and subtitle sheet. */
sealed interface TrackRequest {
    data class Audio(val streamId: Long) : TrackRequest
    data class Subtitle(val streamId: Long) : TrackRequest
    data object SubtitlesOff : TrackRequest

    /** A player track of an item without Plex streams of that kind (Live TV, failed metadata). */
    data class Player(val option: TrackOption) : TrackRequest
}

sealed interface PlayerTrackAction {
    data class Select(val option: TrackOption) : PlayerTrackAction
    data object DisableSubtitles : PlayerTrackAction
}

sealed interface TrackSwitch {
    /** Switch in the player right away, with no reload. */
    data class Native(val action: PlayerTrackAction) : TrackSwitch

    /** Replace the stream at the current position; the transcoder reads the persisted selection. */
    data class Replan(val burnSubtitles: Boolean, val transcodeAudioId: Long? = null) : TrackSwitch

    /** Cannot be applied here; [message] says why and that the current track keeps playing. */
    data class Unavailable(val message: String) : TrackSwitch
}

/** Apply overrides in place unless a selected stream first needs a replacement HLS session. */
data class TrackLoad(
    val overrides: List<PlayerTrackAction> = emptyList(),
    val audioTranscodeRequired: Long? = null,
    val burnRequired: Long? = null,
)

/** Pure rules for applying Plex stream choices to the player or the transcoder. */
object TrackSwitching {
    const val NEEDS_SERVER = "Switching this track restarts the stream on the server, which is unreachable right now. " +
        "The current track keeps playing; reconnect and try again."
    private const val MISSING = "That track is no longer listed for this item. The current track keeps playing; reopen the item to refresh its tracks."
    private const val NO_AUDIO_TRACKS = "The player cannot decode that track while its audio list is empty. Reopen the track picker and retry."
    private const val FIXED = "This stream is served as-is, so that track cannot be switched. The current track keeps playing."

    /** How [request] reaches the screen given what plays now. */
    fun decide(request: TrackRequest, transport: Transport, part: Part?, tracks: PlayerTracks, canReplan: Boolean): TrackSwitch {
        fun replan(burn: Boolean): TrackSwitch = if (canReplan) TrackSwitch.Replan(burn) else TrackSwitch.Unavailable(NEEDS_SERVER)
        fun native(option: TrackOption?): TrackSwitch? = option?.takeIf { it.supported }?.let { TrackSwitch.Native(PlayerTrackAction.Select(it)) }
        val burned = (transport as? Transport.Transcode)?.burnedSubtitleStreamId
        return when (request) {
            is TrackRequest.Player -> TrackSwitch.Native(PlayerTrackAction.Select(request.option))
            // Burned subtitles are part of the picture; only a new stream without them removes them.
            TrackRequest.SubtitlesOff -> if (burned != null) replan(burn = false) else TrackSwitch.Native(PlayerTrackAction.DisableSubtitles)
            is TrackRequest.Audio -> {
                val stream = part?.stream(StreamKind.Audio, request.streamId) ?: return TrackSwitch.Unavailable(MISSING)
                when (transport) {
                    // The transcoder mixes one audio track into the stream; a new one needs a new session.
                    is Transport.Transcode -> replan(burn = burned != null)
                    Transport.Direct -> {
                        val option = match(stream, part, tracks)
                        when {
                            // A whole group can disappear during a save. A reset tells us nothing about this codec.
                            tracks.audio.isEmpty() -> TrackSwitch.Unavailable(NO_AUDIO_TRACKS)
                            option?.supported == true && AudioMime.of(stream.codec) != null -> TrackSwitch.Native(PlayerTrackAction.Select(option))
                            !canReplan -> TrackSwitch.Unavailable(NEEDS_SERVER)
                            else -> TrackSwitch.Replan(burnSubtitles = false, transcodeAudioId = stream.id)
                        }
                    }
                    Transport.Fixed -> TrackSwitch.Unavailable(FIXED)
                }
            }
            is TrackRequest.Subtitle -> {
                val stream = part?.stream(StreamKind.Subtitle, request.streamId) ?: return TrackSwitch.Unavailable(MISSING)
                val sidecar = PlaybackPlanner.sideLoadable(stream)
                when (transport) {
                    is Transport.Transcode -> when {
                        !sidecar -> replan(burn = true)
                        burned != null -> replan(burn = false)
                        // Attached files switch in the player; one it does not list yet arrives with a new stream.
                        else -> native(match(stream, part, tracks)) ?: replan(burn = false)
                    }
                    // The player renders embedded text and image tracks it can decode; others are burned in.
                    Transport.Direct -> native(match(stream, part, tracks)) ?: replan(burn = !sidecar)
                    Transport.Fixed -> native(match(stream, part, tracks)) ?: TrackSwitch.Unavailable(FIXED)
                }
            }
        }
    }

    /** The selection to persist for [request], or null when it is a player-only choice. */
    fun selection(request: TrackRequest, current: StreamSelection): StreamSelection? = when (request) {
        is TrackRequest.Audio -> current.copy(audioStreamId = request.streamId)
        is TrackRequest.Subtitle -> current.copy(subtitleStreamId = request.streamId)
        TrackRequest.SubtitlesOff -> current.copy(subtitleStreamId = null)
        is TrackRequest.Player -> null
    }

    /**
     * Player overrides that make a freshly loaded stream show [part]'s selection: on direct play
     * the effective audio and explicitly selected subtitle, on a transcode the selected side-loaded file (or
     * none when subtitles are off or burned in, so a default file never doubles them).
     */
    fun onLoad(transport: Transport, part: Part?, tracks: PlayerTracks): TrackLoad {
        if (part == null || transport == Transport.Fixed) return TrackLoad()
        val selection = StreamSelection.of(part)
        val audioId = selection.audioStreamId?.takeIf { transport == Transport.Direct && tracks.audio.isNotEmpty() }
        val option = audioId?.let { part.stream(StreamKind.Audio, it) }?.let { match(it, part, tracks) }
        val audio = option?.takeIf { it.supported && !it.selected }?.let(PlayerTrackAction::Select)
        val subtitle = if (part.streams(StreamKind.Subtitle).isEmpty() || tracks.subtitles.isEmpty()) {
            null
        } else {
            val stream = selection.subtitleStreamId?.let { part.stream(StreamKind.Subtitle, it) }
            val burned = (transport as? Transport.Transcode)?.burnedSubtitleStreamId
            if (stream == null || burned != null) {
                PlayerTrackAction.DisableSubtitles
            } else {
                match(stream, part, tracks)?.takeIf { it.supported && !it.selected }?.let(PlayerTrackAction::Select)
            }
        }
        return TrackLoad(
            overrides = listOfNotNull(audio, subtitle),
            audioTranscodeRequired = audioId.takeUnless { option?.supported == true },
            burnRequired = undecodableSubtitle(transport, part, tracks),
        )
    }

    /** Never guess which stream is playing if the player omitted tracks and languages collide. */
    fun playingAudioId(part: Part?, tracks: PlayerTracks): Long? =
        part?.streams(StreamKind.Audio)?.singleOrNull { stream ->
            match(stream, part, tracks)?.let { it.supported && it.selected } == true
        }?.id

    /**
     * The selected embedded subtitle of [part] that a direct-played stream loaded without a
     * decodable player track for, so only a burn can show it. Null when subtitles are off, the
     * selection is a file (the planner burns files the player cannot side-load), the player
     * renders it, or the stream is not direct play.
     */
    fun undecodableSubtitle(transport: Transport, part: Part?, tracks: PlayerTracks): Long? {
        if (part == null || transport != Transport.Direct) return null
        val stream = StreamSelection.of(part).subtitleStreamId?.let { part.stream(StreamKind.Subtitle, it) } ?: return null
        if (stream.isExternal) return null
        return stream.id.takeUnless { match(stream, part, tracks)?.supported == true }
    }

    /**
     * The player track showing Plex [stream]. Side-loaded files match by stream id. Embedded
     * tracks match by order when the player lists as many as Plex does; otherwise (the player
     * skipped a codec it cannot demux) only by a language both sides have exactly once.
     */
    fun match(stream: Stream, part: Part, tracks: PlayerTracks): TrackOption? {
        val kind = stream.kind ?: return null
        val options = when (kind) {
            StreamKind.Audio -> tracks.audio
            StreamKind.Subtitle -> tracks.subtitles
            StreamKind.Video -> return null
        }
        if (stream.isExternal) return options.firstOrNull { it.sidecarStreamId == stream.id }
        val plex = part.streams(kind).filterNot { it.isExternal }
        val player = options.filter { it.embeddedIndex != null }.sortedBy { it.embeddedIndex }
        if (plex.size == player.size) return player.getOrNull(plex.indexOfFirst { it.id == stream.id })
        val language = iso3(stream.languageCode) ?: return null
        if (plex.count { iso3(it.languageCode) == language } != 1) return null
        return player.singleOrNull { iso3(it.language) == language }
    }

    private fun Part.stream(kind: StreamKind, id: Long): Stream? = streams(kind).firstOrNull { it.id == id }

    /** ISO 639-2 code for a BCP 47 (`en`) or ISO 639-2 (`eng`) tag; null when unknown. */
    private fun iso3(tag: String?): String? =
        tag?.let { runCatching { Locale.forLanguageTag(it).isO3Language }.getOrNull() }?.takeIf { it.isNotEmpty() }
}
