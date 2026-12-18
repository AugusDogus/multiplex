package gg.multiplex.core.media

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

/** The five first-class Multiplex media kinds. */
enum class MediaKind(val label: String) {
    Movies("Movies"),
    Tv("TV Shows"),
    LiveTv("Live TV"),
    Music("Music"),
    Photos("Photos"),
    ;

    companion object {
        /** Plex section `type` to the kind it is presented as; unknown section types are skipped. */
        fun fromSectionType(type: String): MediaKind? = when (type) {
            "movie" -> Movies
            "show" -> Tv
            "livetv" -> LiveTv
            "artist" -> Music
            "photo" -> Photos
            else -> null
        }
    }
}

@Serializable
data class Section(val key: String, val type: String, val title: String)

@Serializable
data class Part(val key: String, val container: String? = null)

/** Plex `Media` element. EPG grid entries reuse it with channel and airing fields. */
@Serializable
data class MediaInfo(
    val container: String? = null,
    val duration: Long? = null,
    val videoCodec: String? = null,
    val audioCodec: String? = null,
    val width: Int? = null,
    val height: Int? = null,
    val bitrate: Long? = null,
    val videoDynamicRange: String? = null,
    val channelIdentifier: String? = null,
    val channelCallSign: String? = null,
    val channelTitle: String? = null,
    val beginsAt: Long? = null,
    val endsAt: Long? = null,
    val onAir: Boolean? = null,
    @SerialName("Part") val parts: List<Part> = emptyList(),
)

@Serializable
data class MediaItem(
    val ratingKey: String,
    val key: String,
    val type: String,
    val title: String,
    val summary: String? = null,
    val thumb: String? = null,
    val art: String? = null,
    val year: Int? = null,
    val index: Int? = null,
    val parentIndex: Int? = null,
    val parentTitle: String? = null,
    val grandparentTitle: String? = null,
    val duration: Long? = null,
    val viewOffset: Long? = null,
    val parentRatingKey: String? = null,
    val grandparentRatingKey: String? = null,
    @SerialName("Media") val media: List<MediaInfo> = emptyList(),
) {
    val firstPart: Part? get() = media.firstOrNull()?.parts?.firstOrNull()

    val isPlayable: Boolean get() = type in PLAYABLE_TYPES && firstPart != null

    /** Progress in 0..1 for resume bars; null when nothing has been watched. */
    val progress: Float?
        get() {
            val total = duration ?: return null
            val offset = viewOffset ?: return null
            return if (total <= 0) null else (offset.toFloat() / total).coerceIn(0f, 1f)
        }

    private companion object {
        val PLAYABLE_TYPES = setOf("movie", "episode", "track", "photo", "channel", "clip")
    }
}

/** A presented library: one Plex section mapped to a Multiplex media kind. */
data class Library(val kind: MediaKind, val section: Section, val items: List<MediaItem>)

// Live TV

@Serializable
data class Channel(
    val id: String,
    val title: String,
    val callSign: String? = null,
    val vcn: String? = null,
    val thumb: String? = null,
)

@Serializable
data class Dvr(val key: String, val epgIdentifier: String, val lineup: String)

/** One EPG airing window on a channel, in epoch milliseconds. */
data class EpgAiring(
    val ratingKey: String,
    val channelIdentifier: String,
    val title: String,
    val startsAtMs: Long,
    val endsAtMs: Long,
    val onAir: Boolean,
    val partKey: String?,
) {
    companion object {
        /** Builds airings from a Plex `/{epg}/grid` response; entries without timing are dropped. */
        fun fromGrid(items: List<MediaItem>): List<EpgAiring> = items.flatMap { item ->
            item.media.mapNotNull { media ->
                val channel = media.channelIdentifier ?: return@mapNotNull null
                val begins = media.beginsAt ?: return@mapNotNull null
                val ends = media.endsAt ?: return@mapNotNull null
                EpgAiring(item.ratingKey, channel, item.title, begins * 1_000, ends * 1_000, media.onAir ?: false, media.parts.firstOrNull()?.key)
            }
        }
    }
}

/** Placement of an airing on a guide whose columns are [slotMinutes] wide. */
data class EpgCell(val airing: EpgAiring, val startSlot: Float, val spanSlots: Float)

object EpgGrid {
    /** Clips airings to [windowStartMs, windowEndMs) and returns them per channel in start order. */
    fun layout(
        airings: List<EpgAiring>,
        windowStartMs: Long,
        windowEndMs: Long,
        slotMinutes: Int,
    ): Map<String, List<EpgCell>> {
        val slotMs = slotMinutes * 60_000f
        return airings
            .filter { it.endsAtMs > windowStartMs && it.startsAtMs < windowEndMs }
            .sortedBy { it.startsAtMs }
            .groupBy { it.channelIdentifier }
            .mapValues { (_, list) ->
                list.map { airing ->
                    val start = maxOf(airing.startsAtMs, windowStartMs)
                    val end = minOf(airing.endsAtMs, windowEndMs)
                    EpgCell(airing, (start - windowStartMs) / slotMs, (end - start) / slotMs)
                }
            }
    }

    /** Start of the slot containing [nowMs]. */
    fun slotStart(nowMs: Long, slotMinutes: Int): Long {
        val slotMs = slotMinutes * 60_000L
        return nowMs - Math.floorMod(nowMs, slotMs)
    }
}

// Music

enum class RepeatMode { Off, One, All }

/** Ordered audio queue. Pure transitions keep the mini-player and background service in agreement. */
data class AudioQueue(
    val tracks: List<MediaItem>,
    val index: Int,
    val repeat: RepeatMode = RepeatMode.Off,
) {
    val current: MediaItem? get() = tracks.getOrNull(index)

    /** Next queue state after the current track ends or the user skips; null when the queue is done. */
    fun next(userInitiated: Boolean): AudioQueue? = when {
        tracks.isEmpty() -> null
        repeat == RepeatMode.One && !userInitiated -> this
        index + 1 < tracks.size -> copy(index = index + 1)
        repeat == RepeatMode.All -> copy(index = 0)
        else -> null
    }

    fun previous(): AudioQueue = copy(index = maxOf(0, index - 1))

    companion object {
        fun of(tracks: List<MediaItem>, startAt: MediaItem): AudioQueue =
            AudioQueue(tracks, maxOf(0, tracks.indexOfFirst { it.ratingKey == startAt.ratingKey }))
    }
}
