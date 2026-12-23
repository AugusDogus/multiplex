package gg.multiplex.android

import gg.multiplex.core.media.MediaItem

/** Local watched-state projection so open shelves reflect a confirmed scrobble or unscrobble at once. */
internal fun MediaItem.withWatched(watched: Boolean): MediaItem = if (watched) {
    copy(
        viewCount = maxOf(viewCount ?: 0, 1),
        viewOffset = null,
        viewedLeafCount = leafCount ?: viewedLeafCount,
    )
} else {
    copy(
        viewCount = 0,
        viewOffset = null,
        viewedLeafCount = if (leafCount != null) 0 else null,
    )
}

/** Whether this item is [ratingKey] itself, or an episode, season or track somewhere under it. */
internal fun MediaItem.isWithin(ratingKey: String): Boolean =
    this.ratingKey == ratingKey || parentRatingKey == ratingKey || grandparentRatingKey == ratingKey

/** How many watched leaves marking this item adds to (or, when negative, takes from) what contains it. */
private fun MediaItem.leafChange(watched: Boolean): Int {
    val leaves = leafCount ?: 1
    val seen = if (leafCount != null) viewedLeafCount ?: 0 else if (isWatched) 1 else 0
    return (if (watched) leaves else 0) - seen
}

/**
 * Home once [marked] is watched or unwatched: the item and everything under it take the new state,
 * the show, artist or album containing it recounts its leaves, and nothing marked stays on Continue
 * Watching, since neither state has a resume point.
 */
internal fun Home.withWatched(marked: MediaItem, watched: Boolean): Home = withItems { it.after(marked, watched) }
    .copy(continueWatching = continueWatching.filterNot { it.isWithin(marked.ratingKey) })

/** This item once [marked] is watched or unwatched: it takes the new state, or recounts what it contains. */
internal fun MediaItem.after(marked: MediaItem, watched: Boolean): MediaItem {
    val leaves = leafCount
    return when {
        isWithin(marked.ratingKey) -> withWatched(watched)
        leaves != null && marked.isWithin(ratingKey) ->
            copy(viewedLeafCount = ((viewedLeafCount ?: 0) + marked.leafChange(watched)).coerceIn(0, leaves))
        else -> this
    }
}

/** Home with [update] applied to every library and hub item; Continue Watching is left to the caller. */
private fun Home.withItems(update: (MediaItem) -> MediaItem): Home = copy(
    libraries = libraries.map { library -> library.copy(items = library.items.map(update)) },
    hubs = hubs.map { hub -> hub.copy(items = hub.items.map(update)) },
)

/**
 * Takes a fresh Continue Watching list, and its resume points into the same titles on library
 * shelves. A title that just left the list no longer has one.
 */
internal fun Home.withContinueWatching(items: List<MediaItem>): Home {
    val resuming = items.associateBy { it.ratingKey }
    val left = continueWatching.map { it.ratingKey }.toSet() - resuming.keys
    fun update(item: MediaItem): MediaItem {
        val fresh = resuming[item.ratingKey]
        return when {
            fresh != null -> item.copy(viewOffset = fresh.viewOffset, viewCount = fresh.viewCount)
            item.ratingKey in left -> item.copy(viewOffset = null)
            else -> item
        }
    }
    return withItems(::update).copy(continueWatching = items)
}
