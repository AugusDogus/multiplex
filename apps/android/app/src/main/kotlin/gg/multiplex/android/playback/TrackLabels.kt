package gg.multiplex.android.playback

import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.StreamKind
import java.util.Locale

object TrackLabels {
    /**
     * Relabels player tracks with Plex's rendered stream titles (for example "English (EAC3 5.1)")
     * when the player exposes the same number of tracks of that kind, which means they are the
     * same streams in the same order. Otherwise the player's own labels are kept. Either way,
     * tracks that would read the same are told apart (see [unique]).
     */
    fun withPlex(tracks: PlayerTracks, part: Part?): PlayerTracks {
        fun relabel(options: List<TrackOption>, kind: StreamKind): List<TrackOption> {
            val streams = part?.streams(kind).orEmpty()
            return if (streams.isNotEmpty() && streams.size == options.size) {
                val labels = unique(streams.map { it.label }, streams.map(::streamDetails))
                options.mapIndexed { i, option -> option.copy(label = labels[i]) }
            } else {
                val labels = unique(options.map { it.label }, options.map(::playerDetails))
                options.mapIndexed { i, option -> option.copy(label = labels[i]) }
            }
        }
        return PlayerTracks(relabel(tracks.audio, StreamKind.Audio), relabel(tracks.subtitles, StreamKind.Subtitle))
    }

    /**
     * Makes [labels] distinct: every label that collides gains its next detail (one level at a
     * time, skipping details it already shows), and anything still colliding is numbered.
     */
    fun unique(labels: List<String>, details: List<List<String>>): List<String> {
        var current = labels
        val depth = details.maxOfOrNull { it.size } ?: 0
        for (level in 0 until depth) {
            val counts = current.groupingBy { it }.eachCount()
            if (counts.values.all { it == 1 }) return current
            current = current.mapIndexed { i, label ->
                val detail = details.getOrNull(i)?.getOrNull(level)
                if ((counts[label] ?: 0) > 1 && detail != null && !label.contains(detail, ignoreCase = true)) "$label · $detail" else label
            }
        }
        val counts = current.groupingBy { it }.eachCount()
        val seen = mutableMapOf<String, Int>()
        return current.map { label ->
            if ((counts[label] ?: 0) > 1) {
                val n = (seen[label] ?: 0) + 1
                seen[label] = n
                "$label ($n)"
            } else {
                label
            }
        }
    }

    /** Plex's own titles first, then language and codec, then how the stream is delivered. */
    private fun streamDetails(stream: Stream): List<String> = listOfNotNull(
        stream.displayTitle,
        stream.title,
        stream.language ?: stream.languageCode,
        stream.codec?.uppercase(Locale.ROOT),
        "Forced".takeIf { stream.forced },
        "External".takeIf { stream.isExternal },
    ).distinct()

    private fun playerDetails(option: TrackOption): List<String> = listOfNotNull(
        option.language?.let { Locale.forLanguageTag(it).displayLanguage.ifBlank { it } },
        option.codec?.uppercase(Locale.ROOT),
    ).distinct()
}
