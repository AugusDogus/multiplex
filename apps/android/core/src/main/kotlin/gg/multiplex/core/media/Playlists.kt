package gg.multiplex.core.media

import gg.multiplex.core.net.LenientBoolean
import gg.multiplex.core.net.LenientInt
import kotlinx.serialization.Serializable

/** Plex `playlistType`: what a playlist can hold. */
enum class PlaylistType(val wire: String) {
    Video("video"),
    Audio("audio"),
    Photo("photo"),
    ;

    companion object {
        fun fromWire(wire: String?): PlaylistType? = entries.firstOrNull { it.wire == wire }

        /** The playlist type that can hold [item]; null for containers such as shows, seasons and albums. */
        fun forItem(item: MediaItem): PlaylistType? = when (item.type) {
            "movie", "episode", "clip" -> Video
            "track" -> Audio
            "photo" -> Photo
            else -> null
        }

        /** The playlists shown with a library of [kind]; Live TV has none. */
        fun forKind(kind: MediaKind): PlaylistType? = when (kind) {
            MediaKind.Movies, MediaKind.Tv -> Video
            MediaKind.Music -> Audio
            MediaKind.Photos -> Photo
            MediaKind.LiveTv -> null
        }
    }
}

/** A regular or smart Plex playlist from `GET /playlists`; its items are at `/playlists/{ratingKey}/items`. */
data class Playlist(
    val ratingKey: String,
    val key: String,
    val title: String,
    val type: PlaylistType,
    val smart: Boolean,
    val leafCount: Int?,
    val durationMs: Long?,
    /** Plex's mosaic of the first items, falling back to [thumb]. */
    val composite: String?,
    val thumb: String?,
) {
    /** The playlist as a browsable container, so the details sheet can list and play its items. */
    fun asItem(): MediaItem =
        MediaItem(ratingKey = ratingKey, key = key, type = TYPE, title = title, thumb = composite ?: thumb, leafCount = leafCount, duration = durationMs, smart = smart)

    companion object {
        const val TYPE = "playlist"
    }
}

/** A playlist as PMS sends it; one with an unknown `playlistType` is dropped rather than guessed. */
@Serializable
internal data class RawPlaylist(
    val ratingKey: String,
    val key: String,
    val title: String,
    val playlistType: String? = null,
    @Serializable(with = LenientBoolean::class) val smart: Boolean = false,
    @Serializable(with = LenientInt::class) val leafCount: Int? = null,
    val duration: Long? = null,
    val composite: String? = null,
    val thumb: String? = null,
) {
    fun toPlaylist(): Playlist? = PlaylistType.fromWire(playlistType)?.let { type ->
        Playlist(ratingKey, key, title, type, smart, leafCount, duration, composite, thumb)
    }
}

/** A playlist name as the user typed it, trimmed and non-blank, validated before anything is sent. */
@JvmInline
value class PlaylistTitle private constructor(val value: String) {
    companion object {
        private const val MAX_LENGTH = 200

        fun parse(raw: String): PlaylistTitle? = raw.trim().takeIf { it.isNotEmpty() && it.length <= MAX_LENGTH }?.let(::PlaylistTitle)
    }
}
