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
            if (kind == StreamKind.Subtitle) {
                val matched = streams.takeIf { it.size == options.size }
                val labels = unique(options.mapIndexed { i, option -> subtitle(option, matched?.get(i)) }, emptyList())
                return options.mapIndexed { i, option -> option.copy(label = labels[i]) }
            }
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

    private val subtitleCodec = Regex(
        """(?i)\b(?:mov[_ -]?text|tx3g|srt|ass|ssa|webvtt|vtt|pgs|vobsub|hdmv_pgs_subtitle|dvd_subtitle|x-subrip|subrip|text/mp4)\b""",
    )
    private val whitespace = Regex("""\s+""")

    /** Labels for an item's Plex audio streams, told apart like relabeled player tracks. */
    fun audio(streams: List<Stream>): List<String> = unique(streams.map { it.label }, streams.map(::streamDetails))

    /** Labels for an item's Plex subtitle streams; an embedded and an external file of one language read apart. */
    fun subtitles(streams: List<Stream>): List<String> =
        unique(streams.map { subtitle(null, it) }, streams.map { listOfNotNull(it.title, "External".takeIf { _ -> it.isExternal }) })

    /** Viewer-facing channel layout (`Stereo`, `5.1`); null when the count is unknown. */
    fun channelLayout(channels: Int?): String? = when (channels) {
        null -> null
        1 -> "Mono"
        2 -> "Stereo"
        3 -> "2.1"
        6 -> "5.1"
        7 -> "6.1"
        8 -> "7.1"
        else -> "${channels}ch".takeIf { channels > 0 }
    }

    private val accessibilityCue = Regex("""(?i)\b(?:SDH|CC)\b""")
    private val forcedCue = Regex("""(?i)\bforced\b""")

    /** Keep language and accessibility cues. Container names are useless to a viewer. */
    private fun subtitle(option: TrackOption?, stream: Stream?): String {
        val language = stream?.language ?: (stream?.languageCode ?: option?.language)?.let {
            Locale.forLanguageTag(it).displayLanguage.ifBlank { it }
        }
        val raw = stream?.label ?: option?.label.orEmpty()
        val clean = raw.replace(subtitleCodec, "").replace("()", "").replace("[]", "")
            .trim(' ', '·', '-', ',').replace(whitespace, " ")
        val base = clean.ifBlank { language ?: "Subtitles" }
        val title = stream?.title
        val label = when {
            base in setOf("SDH", "CC", "Forced") && language != null -> "$language $base"
            title != null && title in setOf("SDH", "CC") && !base.contains(title, ignoreCase = true) -> "$base $title"
            else -> base
        }
        val sdh = stream?.hearingImpaired == true || option?.hearingImpaired == true
        val forced = stream?.forced == true || option?.forced == true
        val accessible = if (sdh && !accessibilityCue.containsMatchIn(label)) "$label SDH" else label
        return if (forced && !forcedCue.containsMatchIn(accessible)) "$accessible Forced" else accessible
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

    /** Plex's own titles first, then language, codec and channels, then how the stream is delivered. */
    private fun streamDetails(stream: Stream): List<String> = listOfNotNull(
        stream.displayTitle,
        stream.title,
        stream.language ?: stream.languageCode,
        stream.codec?.uppercase(Locale.ROOT),
        channelLayout(stream.channels),
        "SDH".takeIf { stream.hearingImpaired },
        "Forced".takeIf { stream.forced },
        "External".takeIf { stream.isExternal },
    ).distinct()

    private fun playerDetails(option: TrackOption): List<String> = listOfNotNull(
        option.language?.let { Locale.forLanguageTag(it).displayLanguage.ifBlank { it } },
        option.codec?.uppercase(Locale.ROOT),
        channelLayout(option.channels),
    ).distinct()
}
