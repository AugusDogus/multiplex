package gg.multiplex.android.ui.screens

import gg.multiplex.core.media.MediaItem

/**
 * How a library grid or Home shelf orders its items, matching the Web and Desktop sort menu.
 * Sorting is stable, so items missing the sort field keep the server's order at the end.
 */
enum class LibraryOrder(val label: String) {
    RecentlyAdded("Recently Added"),
    Title("Title"),
    Year("Year"),
    ;

    fun sort(items: List<MediaItem>): List<MediaItem> = when (this) {
        RecentlyAdded -> items.sortedByDescending { it.addedAt ?: Long.MIN_VALUE }
        Title -> items.sortedBy { (it.titleSort ?: it.title).lowercase() }
        Year -> items.sortedByDescending { it.year ?: Int.MIN_VALUE }
    }
}

/** `869 items`, `1 item`. */
fun itemCountLabel(count: Int): String = if (count == 1) "1 item" else "$count items"
