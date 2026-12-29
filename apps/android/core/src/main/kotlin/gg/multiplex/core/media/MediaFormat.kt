package gg.multiplex.core.media

/**
 * The one set of display formats every Android screen uses, matching Web, Desktop, Apple and the
 * consoles (vectors in `spec/conformance/parity.contract.json`).
 */
object MediaFormat {
    private const val MINUTE_MS = 60_000L

    /** `S1 · E1`; `E3` or `S2` when Plex knows only one of them; null when it knows neither. */
    fun episodeCode(season: Int?, episode: Int?): String? =
        listOfNotNull(season?.let { "S$it" }, episode?.let { "E$it" }).joinToString(" · ").ifEmpty { null }

    /** `1m`, `45m`, `1h`, `2h 1m`, rounded up to whole minutes. */
    fun duration(ms: Long): String {
        val minutes = (ms.coerceAtLeast(0) + MINUTE_MS - 1) / MINUTE_MS
        val hours = minutes / 60
        val rest = minutes % 60
        return when {
            hours == 0L -> "${rest}m"
            rest == 0L -> "${hours}h"
            else -> "${hours}h ${rest}m"
        }
    }

    /** `45m left`, `2h 1m left`: what remains after [viewOffsetMs] of [durationMs]. */
    fun remainingTime(durationMs: Long, viewOffsetMs: Long): String = "${duration(durationMs - viewOffsetMs)} left"

    /** `0 items`, `1 item`, `42 items`. */
    fun itemCount(count: Int): String = if (count == 1) "1 item" else "$count items"

    /** How many [items] there are, by what they are: `4 songs`, `1 album`; mixed ones are items. */
    fun count(items: List<MediaItem>): String = when (items.map { it.type }.distinct().singleOrNull()) {
        "track" -> if (items.size == 1) "1 song" else "${items.size} songs"
        "album" -> if (items.size == 1) "1 album" else "${items.size} albums"
        else -> itemCount(items.size)
    }
}
