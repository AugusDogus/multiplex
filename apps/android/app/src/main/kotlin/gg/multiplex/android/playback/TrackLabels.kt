package gg.multiplex.android.playback

import gg.multiplex.core.media.Part
import gg.multiplex.core.media.StreamKind

object TrackLabels {
    /**
     * Relabels player tracks with Plex's rendered stream titles (for example "English (EAC3 5.1)")
     * when the player exposes the same number of tracks of that kind, which means they are the
     * same embedded streams in the same order. Otherwise the player's own labels are kept.
     */
    fun withPlex(tracks: PlayerTracks, part: Part?): PlayerTracks {
        if (part == null) return tracks
        fun relabel(options: List<TrackOption>, kind: StreamKind): List<TrackOption> {
            val streams = part.streams(kind)
            return if (streams.size == options.size) options.zip(streams) { option, stream -> option.copy(label = stream.label) } else options
        }
        return PlayerTracks(relabel(tracks.audio, StreamKind.Audio), relabel(tracks.subtitles, StreamKind.Subtitle))
    }
}
