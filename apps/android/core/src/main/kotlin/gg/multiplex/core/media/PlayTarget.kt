package gg.multiplex.core.media

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexResult

/** What Play starts on something that holds titles. */
object PlayTarget {
    private val MediaItem.inProgress: Boolean get() = !isWatched && resumeMs > 0

    /** The episode being watched, else the first unwatched one; null when every one has been seen. */
    fun unfinished(episodes: List<MediaItem>): MediaItem? {
        val playable = episodes.filter { it.isPlayable }
        return playable.firstOrNull { it.inProgress } ?: playable.firstOrNull { !it.isWatched }
    }

    /** [unfinished], else the first episode to watch again. */
    fun of(episodes: List<MediaItem>): MediaItem? = unfinished(episodes) ?: episodes.firstOrNull { it.isPlayable }

    /** The first title of an album, an artist or a playlist, or the chapter a spoken book is at. Photos open instead. */
    fun ofList(items: List<MediaItem>): MediaItem? {
        val playable = items.filter { it.isPlayable && it.type != "photo" }
        return playable.firstOrNull { it.type == "track" && it.resumeMs > 0 } ?: playable.firstOrNull()
    }

    /** Seasons in watching order: Specials (season 0) come after the numbered ones. */
    fun order(seasons: List<MediaItem>): List<MediaItem> = seasons.sortedBy { if (it.index == 0) Int.MAX_VALUE else it.index ?: 1 }

    /**
     * Where to go on with a show: the first season, in watching order, with something left to see.
     * Seasons the server already counts as watched are not loaded.
     */
    suspend fun ofShow(client: LibraryClient, server: VerifiedServer, children: List<MediaItem>): PlexResult<MediaItem?> {
        // Shows set to hide seasons list their episodes directly.
        val direct = children.filter { it.type == "episode" }
        if (direct.isNotEmpty()) return PlexResult.ok(of(direct))
        val seasons = order(children.filter { it.type == "season" })
        for (season in seasons.filterNot { it.isWatched }) {
            when (val loaded = client.children(server, season.ratingKey)) {
                is PlexResult.Err -> return loaded
                is PlexResult.Ok -> unfinished(loaded.value)?.let { return PlexResult.ok(it) }
            }
        }
        for (season in seasons) {
            when (val loaded = client.children(server, season.ratingKey)) {
                is PlexResult.Err -> return loaded
                is PlexResult.Ok -> of(loaded.value)?.let { return PlexResult.ok(it) }
            }
        }
        return PlexResult.ok(null)
    }
}
