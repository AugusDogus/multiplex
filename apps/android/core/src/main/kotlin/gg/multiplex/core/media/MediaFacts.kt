package gg.multiplex.core.media

import kotlin.math.roundToInt

/** How an item describes itself on its page, on cards and in the player, in one place for every screen. */
object MediaFacts {
    private const val DAY_MS = 86_400_000L

    fun typeLabel(type: String): String = when (type) {
        "movie" -> "Movie"
        "show" -> "TV Show"
        "season" -> "Season"
        "episode" -> "Episode"
        "artist" -> "Artist"
        "album" -> "Album"
        "track" -> "Track"
        "collection" -> "Collection"
        "playlist" -> "Playlist"
        "photo" -> "Photo"
        "photoalbum" -> "Photo Album"
        "clip" -> "Video"
        else -> type.replaceFirstChar(Char::uppercaseChar)
    }

    /** The large title: an episode or a season is headed by its show. */
    fun title(item: MediaItem): String = when (item.type) {
        "episode" -> item.grandparentTitle?.takeIf(String::isNotBlank)
        "season" -> item.parentTitle?.takeIf(String::isNotBlank)
        else -> null
    } ?: item.title

    /** The episode's or season's own name under [title], or who an album is by; null when there is nothing to add. */
    fun secondaryTitle(item: MediaItem): String? =
        if (item.type == "album") item.parentTitle?.takeIf(String::isNotBlank) else item.title.takeIf { it != title(item) }

    /** `Directed by Mara Voss`. */
    fun directedBy(item: MediaItem): String? =
        item.directors.map { it.tag }.filter(String::isNotBlank).ifEmpty { null }?.joinToString(prefix = "Directed by ")

    fun seasonCount(count: Int): String = if (count == 1) "1 season" else "$count seasons"

    fun episodeCount(count: Int): String = if (count == 1) "1 episode" else "$count episodes"

    private fun runtime(item: MediaItem): String? = item.duration?.takeIf { it > 0 }?.let(MediaFormat::duration)

    private fun positive(count: Int?): Int? = count?.takeIf { it > 0 }

    /** Year, runtime and rating; for shows, how many seasons and episodes; for episodes, the number too. */
    fun facts(item: MediaItem): List<String> = when (item.type) {
        "show" -> listOfNotNull(
            item.year?.toString(),
            positive(item.childCount)?.let(::seasonCount),
            positive(item.leafCount)?.let(::episodeCount),
            item.contentRating,
        )
        "season" -> listOfNotNull(positive(item.leafCount)?.let(::episodeCount))
        "episode" -> listOfNotNull(runtime(item), item.contentRating, MediaFormat.episodeCode(item.parentIndex, item.index))
        "collection", "playlist" -> listOfNotNull((item.leafCount ?: item.childCount)?.let(MediaFormat::itemCount))
        else -> listOfNotNull(item.year?.toString(), runtime(item), item.contentRating)
    }

    /** `87%`, from the audience score, else the critics'. */
    fun score(item: MediaItem): String? =
        (item.audienceRating ?: item.rating)?.takeIf { it > 0 }?.let { "${(if (it <= 10) it * 10 else it).roundToInt()}%" }

    /** `Episode 3 • 45m`. */
    fun episodeLine(item: MediaItem): String = listOfNotNull(item.index?.let { "Episode $it" }, runtime(item)).joinToString(" • ")

    /** The badges over a Continue Watching item's options. */
    fun chips(item: MediaItem): List<String> = listOfNotNull(
        typeLabel(item.type),
        MediaFormat.episodeCode(item.parentIndex, item.index).takeIf { item.type == "episode" },
        item.year?.toString(),
        item.contentRating,
        runtime(item),
    )

    /** `Watched today`, `Watched 3 days ago`, or `Played` for a song; [date] words anything a week or older. */
    fun lastWatched(item: MediaItem, nowMs: Long, date: (Long) -> String): String? {
        val watched = item.lastViewedAt?.takeIf { it > 0 }?.times(1_000) ?: return null
        val verb = if (item.type == "track") "Played" else "Watched"
        return when (val days = (nowMs - watched).coerceAtLeast(0) / DAY_MS) {
            0L -> "$verb today"
            1L -> "$verb yesterday"
            in 2L..6L -> "$verb $days days ago"
            else -> "$verb ${date(watched)}"
        }
    }

    /** The 2:3 poster: an episode shows its show's, a season falls back to it. */
    fun poster(item: MediaItem): String? = when (item.type) {
        "episode" -> item.grandparentThumb ?: item.parentThumb ?: item.thumb
        "season" -> item.thumb ?: item.parentThumb
        else -> item.thumb
    }

    /** The art behind a page; a title without any uses its poster. */
    fun backdrop(item: MediaItem): String? = item.art ?: item.grandparentArt ?: poster(item)

    /** The title drawn as art over a clear background, when the server has it. */
    fun titleArt(item: MediaItem): String? = item.images.firstOrNull { it.type == "clearLogo" }?.url

    /** The listing of everything [person] is in, in the same library as [item]. */
    fun castPath(item: MediaItem, person: Tag): String? {
        val section = item.librarySectionID ?: return null
        return person.filter?.takeIf(String::isNotBlank)?.let { "/library/sections/$section/all?$it" }
    }

    /** The lines under a card's title. An episode gives its name and number; an undated item says what it is. */
    fun cardLines(item: MediaItem): List<String> = when (item.type) {
        "episode" -> listOfNotNull(item.title.takeIf { it != title(item) }, MediaFormat.episodeCode(item.parentIndex, item.index))
        "collection", "playlist" -> listOfNotNull((item.childCount ?: item.leafCount)?.let(MediaFormat::itemCount))
        "season" -> listOfNotNull(item.title.takeIf { it != title(item) } ?: positive(item.leafCount)?.let(::episodeCount))
        "album", "track" -> listOf(item.parentTitle ?: item.grandparentTitle ?: item.year?.toString() ?: typeLabel(item.type))
        "photo", "photoalbum" -> emptyList()
        else -> listOf(item.year?.toString() ?: typeLabel(item.type))
    }

    /** The parts of a search result's caption: what it belongs to, its number, its year and its type. */
    fun searchLine(item: MediaItem): String = listOfNotNull(
        when (item.type) {
            "episode", "track" -> item.grandparentTitle ?: item.parentTitle
            "season", "album" -> item.parentTitle
            "collection" -> (item.childCount ?: item.leafCount)?.let(MediaFormat::itemCount)
            else -> null
        },
        MediaFormat.episodeCode(item.parentIndex, item.index).takeIf { item.type == "episode" },
        item.year?.toString(),
        typeLabel(item.type),
    ).joinToString(" · ")
}
