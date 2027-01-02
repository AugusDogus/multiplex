package gg.multiplex.core.media

import gg.multiplex.core.net.LenientInt
import gg.multiplex.core.net.Listing
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import java.net.URLDecoder

/** One filter the server offers for a type. A [flag] is on or off; any other is set to one of its values. */
@Serializable
data class BrowseFilter(
    /** Query parameter, such as `genre` or `unwatched`. */
    val filter: String,
    val filterType: String,
    /** Server path that lists the filter's values. */
    val key: String,
    val title: String,
) {
    val flag: Boolean get() = filterType == "boolean"
}

/** One sort the server offers, such as `titleSort` shown as "Title". */
@Serializable
data class BrowseSort(val key: String, val title: String, val defaultDirection: String? = null) {
    /** The sort as first chosen, in the server's default direction. */
    val initial: LibrarySort get() = LibrarySort(key, descending = defaultDirection == "desc")
}

/** One kind of item a section can list (TV Shows, Seasons, Episodes) with its own filters and sorts. */
@Serializable
data class BrowseType(
    val key: String,
    val type: String,
    val title: String,
    val active: Boolean = false,
    @SerialName("Filter") val filters: List<BrowseFilter> = emptyList(),
    @SerialName("Sort") val sorts: List<BrowseSort> = emptyList(),
) {
    /** Plex's number for the type, from the `type=` in [key]. */
    val number: String? get() = queryParameters(key).firstOrNull { it.first == TYPE }?.second

    /** Flags first (Unwatched), as the menu lists them. */
    val flags: List<BrowseFilter> get() = filters.filter { it.flag }
    val choices: List<BrowseFilter> get() = filters.filterNot { it.flag }
}

/** One value of a filter: a genre, a year, a content rating. */
@Serializable
data class FilterValue(val key: String, val title: String)

/** A genre tile. [key] is the section listing already filtered to it. */
@Serializable
data class LibraryCategory(val key: String, val title: String, val thumb: String? = null) {
    val query: LibraryQuery get() = LibraryQuery.of(key)
}

@Serializable
internal data class BrowseMeta(@Listing @SerialName("Type") val types: List<BrowseType> = emptyList())

@Serializable
internal data class BrowseMetaBody(@SerialName("Meta") val meta: BrowseMeta? = null) {
    val types: List<BrowseType> get() = meta?.types.orEmpty()
}

@Serializable
internal data class FilterValuesBody(@Listing @SerialName("Directory") val values: List<FilterValue> = emptyList())

@Serializable
internal data class CategoriesBody(@Listing @SerialName("Directory") val categories: List<LibraryCategory> = emptyList())

@Serializable
internal data class RawLetter(val title: String, @Serializable(with = LenientInt::class) val size: Int = 0)

@Serializable
internal data class LettersBody(@Listing @SerialName("Directory") val letters: List<RawLetter> = emptyList())

/** One letter, and the position of its first title in the listing. */
data class LetterStart(val letter: String, val start: Int)

/** The alphabet of a listing in title order, for jumping through it. */
data class LetterIndex(val starts: List<LetterStart>) {
    /** The letter the title at [position] is under. */
    fun at(position: Int): LetterStart? = starts.lastOrNull { it.start <= position }

    /** The same alphabet in a listing of [total] titles from Z to A. */
    fun reversed(total: Int): LetterIndex =
        LetterIndex(starts.mapIndexed { index, letter -> letter.copy(start = total - (starts.getOrNull(index + 1)?.start ?: total)) }.reversed())

    companion object {
        /** Only a listing from A to Z has letters to jump to. */
        fun applies(query: LibraryQuery): Boolean = query.sort == LibraryQuery.ByTitle

        internal fun of(letters: List<RawLetter>): LetterIndex {
            var start = 0
            return LetterIndex(letters.filter { it.size > 0 }.map { letter -> LetterStart(letter.title, start).also { start += letter.size } })
        }
    }
}

private const val TYPE = "type"
private const val SORT = "sort"

/** What the Library tab lists: a type, the filters on it, and the order. Title ascending unless changed. */
data class LibraryQuery(
    /** Plex's number for the item type; null lists whatever the section holds. */
    val type: String? = null,
    val filters: Map<String, String> = emptyMap(),
    val sort: LibrarySort = ByTitle,
) {
    val filtered: Boolean get() = filters.isNotEmpty()

    /** Another type has its own filters and sorts, so both start over. */
    fun withType(next: BrowseType): LibraryQuery = LibraryQuery(type = next.number)

    fun toggle(filter: BrowseFilter): LibraryQuery =
        copy(filters = if (filter.filter in filters) filters - filter.filter else filters + (filter.filter to ON))

    /** Sets [filter] to [value]; choosing the value it already has clears it. */
    fun select(filter: BrowseFilter, value: FilterValue): LibraryQuery =
        copy(filters = if (filters[filter.filter] == value.key) filters - filter.filter else filters + (filter.filter to value.key))

    fun cleared(): LibraryQuery = copy(filters = emptyMap())

    /** Choosing the active sort flips its direction; another starts in its default one. */
    fun sortBy(next: BrowseSort): LibraryQuery =
        copy(sort = if (next.key == sort.attribute) sort.copy(descending = !sort.descending) else next.initial)

    val parameters: List<Pair<String, String>>
        get() = listOfNotNull(type?.let { TYPE to it }) + filters.toList() + (SORT to sort.wire)

    companion object {
        const val ON = "1"
        val ByTitle = LibrarySort("titleSort")

        /** The number Plex gives a section's own items, so a listing never mixes shows with their episodes. */
        fun defaultType(sectionType: String): String? = when (sectionType) {
            "movie" -> "1"
            "show" -> "2"
            "artist" -> "8"
            else -> null
        }

        /** The query a server listing path such as `/library/sections/1/all?genre=6` stands for. */
        fun of(key: String): LibraryQuery {
            val parameters = queryParameters(key).toMap()
            val sort = parameters[SORT]?.split(':')?.let { LibrarySort(it.first(), descending = it.getOrNull(1) == "desc") }
            return LibraryQuery(type = parameters[TYPE], filters = parameters - TYPE - SORT, sort = sort ?: ByTitle)
        }
    }
}

private fun queryParameters(path: String): List<Pair<String, String>> =
    path.substringAfter('?', "").split('&').filter { '=' in it }.map { pair ->
        URLDecoder.decode(pair.substringBefore('='), "UTF-8") to URLDecoder.decode(pair.substringAfter('='), "UTF-8")
    }
