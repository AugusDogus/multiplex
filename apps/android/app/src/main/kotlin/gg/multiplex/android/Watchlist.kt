package gg.multiplex.android

import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.MediaItem

/** One tap on a Watchlist toggle: [add] or remove [item]. */
data class WatchlistChange(val item: WatchlistItem, val add: Boolean) {
    fun applyTo(list: List<WatchlistItem>): List<WatchlistItem> {
        val others = list.filterNot { it.ratingKey == item.ratingKey }
        return if (add) listOf(item) + others else others
    }
}

/**
 * The Discover Watchlist as stored ([saved]) plus taps still saving ([pending]). Toggles show at
 * once; a refused save drops its change, so the entry moves back to where Discover has it.
 */
data class Watchlist(val saved: List<WatchlistItem>, val pending: List<WatchlistChange> = emptyList()) {
    val visible: List<WatchlistItem> get() = pending.fold(saved) { list, change -> change.applyTo(list) }

    fun contains(ratingKey: String): Boolean = visible.any { it.ratingKey == ratingKey }

    fun isSaving(ratingKey: String): Boolean = pending.any { it.item.ratingKey == ratingKey }

    /** The tap that flips [item]; null while a tap on it is still saving. */
    fun toggle(item: WatchlistItem): WatchlistChange? =
        if (isSaving(item.ratingKey)) null else WatchlistChange(item, !contains(item.ratingKey))

    fun request(change: WatchlistChange): Watchlist = copy(pending = pending + change)

    fun confirm(change: WatchlistChange): Watchlist = Watchlist(change.applyTo(saved), pending - change)

    fun fail(change: WatchlistChange): Watchlist = copy(pending = pending - change)

    companion object {
        /** The guids of the titles on [watchlist], to look up on a server; none until it loads. */
        fun guids(watchlist: Remote<Watchlist>): Set<String> =
            (watchlist as? Remote.Loaded)?.value?.visible.orEmpty().mapNotNull { it.guid }.toSet()

        /** The item in [libraries] that is [entry], matched by Plex guid; null when this server does not have it. */
        fun match(entry: WatchlistItem, libraries: List<Library>): MediaItem? {
            val guid = entry.guid ?: return null
            return libraries.asSequence().flatMap { it.items }.firstOrNull { it.guid == guid }
        }
    }
}
