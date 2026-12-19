package gg.multiplex.android.playback

import gg.multiplex.core.media.Part
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.media.StreamSelection

/** One row of the audio and subtitle sheet. */
data class TrackChoice(val label: String, val selected: Boolean, val request: TrackRequest)

/**
 * The audio and subtitle sheet. Rows come from the item's Plex streams when it lists any of
 * that kind, so tracks a transcode does not carry (embedded subtitles, other audio) can still be
 * picked; otherwise from the tracks this device can decode.
 */
data class TrackMenu(val audio: List<TrackChoice>, val subtitles: List<TrackChoice>) {
    val subtitlesOff: Boolean get() = subtitles.none { it.selected }

    /** Worth offering: a real audio choice, or any subtitles. */
    val hasChoices: Boolean get() = audio.size > 1 || subtitles.isNotEmpty()

    companion object {
        fun of(part: Part?, tracks: PlayerTracks, transport: Transport? = null): TrackMenu {
            val player = TrackLabels.withPlex(tracks, part)
            fun playerRows(options: List<TrackOption>) =
                options.filter { it.supported }.map { TrackChoice(it.label, it.selected, TrackRequest.Player(it)) }
            val audioStreams = part?.streams(StreamKind.Audio).orEmpty()
            val subtitleStreams = part?.streams(StreamKind.Subtitle).orEmpty()
            val audio = if (audioStreams.isEmpty()) {
                playerRows(player.audio)
            } else {
                // Only direct play exposes the source tracks. Leave ambiguous matches unchecked.
                val audioId = if (transport == Transport.Direct && tracks.audio.isNotEmpty()) {
                    TrackSwitching.playingAudioId(part, tracks)
                } else {
                    StreamSelection.of(part).audioStreamId
                }
                TrackLabels.audio(audioStreams).zip(audioStreams) { label, stream ->
                    TrackChoice(label, stream.id == audioId, TrackRequest.Audio(stream.id))
                }
            }
            val subtitles = if (subtitleStreams.isEmpty()) {
                playerRows(player.subtitles)
            } else {
                TrackLabels.subtitles(subtitleStreams).zip(subtitleStreams) { label, stream -> TrackChoice(label, stream.selected, TrackRequest.Subtitle(stream.id)) }
            }
            return TrackMenu(audio, subtitles)
        }
    }
}
