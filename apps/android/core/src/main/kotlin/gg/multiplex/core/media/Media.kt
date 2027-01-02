package gg.multiplex.core.media

import gg.multiplex.core.net.LenientBoolean
import gg.multiplex.core.net.LenientInt
import gg.multiplex.core.net.LenientLong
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

/** [art] is the library's picture, and [composite] Plex's mosaic of what is in it. Most servers name neither. */
@Serializable
data class Section(
    val key: String,
    val type: String,
    val title: String,
    val art: String? = null,
    val composite: String? = null,
    @Serializable(with = LenientInt::class) val updatedAt: Int? = null,
) {
    /**
     * What stands for this library alone: Plex gives those without art of their own a stock picture of their
     * type. The mosaic is at its address also where the listing leaves it out.
     */
    val picture: String? get() = art?.takeUnless { it.startsWith(STOCK) } ?: composite ?: updatedAt?.let { "/library/sections/$key/composite/$it" } ?: art
}

/** Where Plex keeps the pictures that are the same on every server. */
private const val STOCK = "/:/resources/"

/** Plex `Stream.streamType`: 1 video, 2 audio, 3 subtitle. Other stream types are ignored. */
enum class StreamKind(val wire: Int) {
    Video(1),
    Audio(2),
    Subtitle(3),
    ;

    companion object {
        fun fromWire(type: Int): StreamKind? = entries.firstOrNull { it.wire == type }
    }
}

/** One `Media.Part.Stream` as reported by `/library/metadata/{id}`. */
@Serializable
data class Stream(
    val id: Long,
    val streamType: Int,
    val index: Int? = null,
    val codec: String? = null,
    val language: String? = null,
    val languageCode: String? = null,
    val title: String? = null,
    val displayTitle: String? = null,
    val extendedDisplayTitle: String? = null,
    val selected: Boolean = false,
    val default: Boolean = false,
    val forced: Boolean = false,
    /** Audio channel count (`2`, `6`, `8`); null when PMS does not report it. */
    val channels: Int? = null,
    /** Subtitles for the deaf and hard of hearing (SDH), as newer PMS versions flag them. */
    val hearingImpaired: Boolean = false,
    /** Server-relative path of a sidecar subtitle file (`/library/streams/{id}`); null for embedded streams. */
    val key: String? = null,
    /** Sidecar subtitle format as PMS reports it (`srt`, `ass`, `vtt`, ...). */
    val format: String? = null,
    val width: Int? = null,
    val height: Int? = null,
    val bitDepth: Int? = null,
    /** Transfer curve: `smpte2084` (HDR10, Dolby Vision) or `arib-std-b67` (HLG) for HDR. */
    val colorTrc: String? = null,
    /** Dolby Vision profile; null when the video is not Dolby Vision. */
    @SerialName("DOVIProfile") val dolbyVisionProfile: Int? = null,
    val frameRate: Double? = null,
    val profile: String? = null,
    /** Kilobits per second. */
    val bitrate: Long? = null,
    /** `5.1(side)`, `stereo`. */
    val audioChannelLayout: String? = null,
) {
    val kind: StreamKind? get() = StreamKind.fromWire(streamType)

    val isHdr: Boolean get() = colorTrc == "smpte2084" || colorTrc == "arib-std-b67"

    /** A subtitle file next to the media rather than a track inside it. */
    val isExternal: Boolean get() = key != null

    /** Human label, preferring Plex's rendered titles over raw language codes. */
    val label: String get() = extendedDisplayTitle ?: displayTitle ?: title ?: language ?: languageCode ?: codec ?: "Track $id"
}

@Serializable
data class Part(
    val key: String,
    val container: String? = null,
    val id: Long? = null,
    /** Path of the file on the server. */
    val file: String? = null,
    /** File size in bytes. */
    val size: Long? = null,
    val duration: Long? = null,
    /** Plex can list captions built into the video before it gives them an id. They cannot be picked without one, and are left out. */
    @SerialName("Stream") val streams: List<Stream> = emptyList(),
) {
    fun streams(kind: StreamKind): List<Stream> = streams.filter { it.kind == kind }
}

/** Plex chapter markers. Only intros and credits drive skip prompts; others are kept for display. */
enum class MarkerKind { Intro, Credits, Other }

/** `Marker` from `?includeMarkers=1`, offsets in milliseconds on the media timeline. */
@Serializable
data class Marker(
    val type: String,
    val startTimeOffset: Long,
    val endTimeOffset: Long,
) {
    val kind: MarkerKind
        get() = when (type) {
            "intro" -> MarkerKind.Intro
            "credits" -> MarkerKind.Credits
            else -> MarkerKind.Other
        }

    fun contains(positionMs: Long): Boolean = positionMs in startTimeOffset until endTimeOffset
}

/** Plex `Media` element. EPG grid entries reuse it with channel and airing fields. */
@Serializable
data class MediaInfo(
    val container: String? = null,
    val duration: Long? = null,
    val videoCodec: String? = null,
    val audioCodec: String? = null,
    val width: Int? = null,
    val height: Int? = null,
    /** Kilobits per second. */
    val bitrate: Long? = null,
    /** `1080`, `4k`, `sd`. */
    val videoResolution: String? = null,
    /** `24p`, `NTSC`. */
    val videoFrameRate: String? = null,
    val audioChannels: Int? = null,
    val channelIdentifier: String? = null,
    val beginsAt: Long? = null,
    val endsAt: Long? = null,
    val onAir: Boolean? = null,
    @SerialName("Part") val parts: List<Part> = emptyList(),
) {
    /** Bits per color of the video; null when PMS does not list the file's streams. */
    val bitDepth: Int? get() = videoStream?.bitDepth

    /** Null for video that is not Dolby Vision, or when PMS does not list the file's streams. */
    val dolbyVisionProfile: Int? get() = videoStream?.dolbyVisionProfile

    private val videoStream: Stream? get() = parts.firstOrNull()?.streams(StreamKind.Video)?.firstOrNull()
}

/** A Plex tag: a genre, a director, or a cast member with the [role] they play. */
@Serializable
data class Tag(
    val tag: String,
    val role: String? = null,
    val thumb: String? = null,
    /** The listing parameter for everything with this tag, such as `actor=5`. */
    val filter: String? = null,
    val id: Long? = null,
)

/** One picture of an item by what it is for: `coverPoster`, `background`, `clearLogo`. */
@Serializable
data class ItemImage(val type: String, val url: String)

/** `Chapter` from `?includeChapters=1`, offsets in milliseconds on the media timeline. */
@Serializable
data class Chapter(
    val startTimeOffset: Long,
    val endTimeOffset: Long? = null,
    val index: Int? = null,
    val tag: String? = null,
    val thumb: String? = null,
) {
    val label: String get() = tag?.takeIf(String::isNotBlank) ?: index?.let { "Chapter $it" } ?: "Chapter"
}

@Serializable
data class MediaItem(
    val ratingKey: String,
    val key: String,
    val type: String,
    val title: String,
    /** Plex's agent id; `plex://movie/<id>` names the same title on Discover. */
    val guid: String? = null,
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
    val grandparentThumb: String? = null,
    val grandparentArt: String? = null,
    val viewCount: Int? = null,
    @Serializable(with = LenientInt::class) val leafCount: Int? = null,
    val viewedLeafCount: Int? = null,
    val contentRating: String? = null,
    /** Critic and audience scores, 0 to 10. */
    val rating: Double? = null,
    val audienceRating: Double? = null,
    /** Unix seconds this item was last played. */
    val lastViewedAt: Long? = null,
    /** Unix seconds this item came into its library. */
    @Serializable(with = LenientLong::class) val addedAt: Long? = null,
    /** The day it first came out, `2024-03-01`. */
    val originallyAvailableAt: String? = null,
    val parentThumb: String? = null,
    /** Seasons of a show, albums of an artist, items of a collection. */
    @Serializable(with = LenientInt::class) val childCount: Int? = null,
    /** A playlist that fills itself, whose order and titles nobody can change; null when the server does not say. */
    @Serializable(with = LenientBoolean::class) val smart: Boolean? = null,
    /** The place in the playlist this was listed for, which tells a title that is in there twice apart. */
    val playlistItemID: Long? = null,
    /** The library the item is in; list rows on some servers leave it out. */
    @Serializable(with = LenientInt::class) val librarySectionID: Int? = null,
    val librarySectionTitle: String? = null,
    @SerialName("Genre") val genres: List<Tag> = emptyList(),
    /** Credits come only with an item's own `/library/metadata/{id}`, never with list rows. */
    @SerialName("Director") val directors: List<Tag> = emptyList(),
    @SerialName("Role") val roles: List<Tag> = emptyList(),
    @SerialName("Media") val media: List<MediaInfo> = emptyList(),
    @SerialName("Marker") val markers: List<Marker> = emptyList(),
    @SerialName("Chapter") val chapters: List<Chapter> = emptyList(),
    @SerialName("Image") val images: List<ItemImage> = emptyList(),
) {
    val firstPart: Part? get() = media.firstOrNull()?.parts?.firstOrNull()

    /** Fully watched: a played leaf, or a container whose every leaf has been played. */
    val isWatched: Boolean
        get() {
            val leaves = leafCount
            return if (leaves != null && leaves > 0) (viewedLeafCount ?: 0) >= leaves else (viewCount ?: 0) > 0
        }

    /** Any recorded watch state (in progress or watched), so Mark Unwatched applies. */
    val hasWatchProgress: Boolean
        get() = isWatched || (viewOffset ?: 0L) > 0L || (viewCount ?: 0) > 0 || (viewedLeafCount ?: 0) > 0

    /** The intro or credits marker covering [positionMs], if any. */
    fun activeMarker(positionMs: Long): Marker? =
        markers.firstOrNull { it.kind != MarkerKind.Other && it.contains(positionMs) }

    val isPlayable: Boolean get() = type in PLAYABLE_TYPES && firstPart != null

    /** Whether Play always starts this from the beginning. Music libraries hold spoken books too, whose place is worth keeping. */
    val isShortSong: Boolean get() = type == "track" && (duration ?: 0) < LONG_SONG_MS

    /** Where Play goes on from, with [savedMs] as the place kept somewhere, or 0. */
    fun placeOf(savedMs: Long?): Long = if (isShortSong) 0 else savedMs ?: 0

    /** Where Play goes on from by what the server knows, or 0. */
    val resumeMs: Long get() = placeOf(viewOffset)

    /** Progress in 0..1 for resume bars; null when there is nothing to go on with. */
    val progress: Float?
        get() {
            val total = duration ?: return null
            return if (total <= 0 || resumeMs <= 0) null else (resumeMs.toFloat() / total).coerceIn(0f, 1f)
        }

    companion object {
        private val PLAYABLE_TYPES = setOf("movie", "episode", "track", "photo", "channel", "clip")
        private const val LONG_SONG_MS = 20 * 60 * 1000L
    }
}

/** A presented library: one Plex section mapped to a Multiplex media kind, with whichever of its [items] have been looked up. */
data class Library(val kind: MediaKind, val section: Section, val items: List<MediaItem>)

/** Someone search found. [key] lists what they are in. */
@Serializable
data class HubPerson(val tag: String? = null, val key: String? = null, val thumb: String? = null, val librarySectionTitle: String? = null)

/** A `/hubs/...` row (Continue Watching, or one search result type such as `movie` or `episode`). */
@Serializable
data class Hub(
    val hubIdentifier: String? = null,
    /** Empty when the server gives none. Its items still count where hubs are not shown as rows. */
    val title: String = "",
    val type: String? = null,
    val size: Int? = null,
    /** Server path of everything in the hub, not only the [items] it came with. */
    val key: String? = null,
    /** Whether [key] holds more than [items]. */
    @Serializable(with = LenientBoolean::class) val more: Boolean = false,
    @SerialName("Metadata") val items: List<MediaItem> = emptyList(),
    /** People and tags, which search lists instead of items. */
    @SerialName("Directory") val people: List<HubPerson> = emptyList(),
) {
    /** The path of the full grid, when there is more to see than the row shows. */
    val fullKey: String? get() = key?.takeIf { items.isNotEmpty() && (more || (size ?: 0) > items.size) }

    /** Continue Watching has its own row on Home and must not repeat as a hub. */
    val isContinueWatching: Boolean get() = CONTINUE_PATTERNS.any { hubIdentifier?.contains(it) == true }

    private companion object {
        val CONTINUE_PATTERNS = listOf(".continue", ".inprogress", "home.ondeck")
    }
}

/** A Plex collection from `/library/sections/{key}/collections`; its items are at `/library/collections/{ratingKey}/children`. */
@Serializable
data class MediaCollection(
    val ratingKey: String,
    val key: String,
    val title: String,
    val thumb: String? = null,
    val art: String? = null,
    val summary: String? = null,
    @Serializable(with = LenientInt::class) val childCount: Int? = null,
) {
    /** The collection as a browsable container, so the details sheet can drill into it. */
    fun asItem(): MediaItem = MediaItem(ratingKey = ratingKey, key = key, type = TYPE, title = title, thumb = thumb, art = art, summary = summary, leafCount = childCount)

    companion object {
        const val TYPE = "collection"
    }
}

/** `X-Plex-Container-Start` / `X-Plex-Container-Size` window over a section listing. */
data class Page(val start: Int, val size: Int) {
    init {
        require(start >= 0 && size > 0) { "Page needs start >= 0 and size > 0, got start=$start size=$size" }
    }

    val query: String get() = "X-Plex-Container-Start=$start&X-Plex-Container-Size=$size"
}

/** Plex `sort=` value over an attribute such as `titleSort`, `addedAt` or `originallyAvailableAt`. */
data class LibrarySort(val attribute: String, val descending: Boolean = false) {
    val wire: String get() = if (descending) "$attribute:desc" else attribute
}

/**
 * A window of a section listing plus the total the server reported, for infinite scroll. [missing] are the
 * places in the listing of titles that could not be read, so that the ones after them keep theirs. [asked]
 * is how many were asked for.
 */
data class ItemsPage(val items: List<MediaItem>, val start: Int, val totalSize: Int?, val missing: List<Int> = emptyList(), val asked: Int? = null) {
    private val received: Int get() = items.size + missing.size

    /** Where the next page starts. */
    val next: Int get() = start + received

    /** Without a total, a full page may have another after it. */
    val hasMore: Boolean get() = if (totalSize != null) received > 0 && next < totalSize else asked != null && received >= asked

    companion object {
        /** [rows] as they came for [page], null for each that could not be read. */
        fun of(rows: List<MediaItem?>, page: Page, totalSize: Int?): ItemsPage =
            ItemsPage(rows.filterNotNull(), page.start, totalSize, rows.indices.filter { rows[it] == null }.map { page.start + it }, page.size)
    }
}

// Live TV

@Serializable
data class Channel(
    val id: String,
    val title: String,
    val callSign: String? = null,
    val vcn: String? = null,
    val thumb: String? = null,
)

/** A PMS DVR. Real servers may omit [epgIdentifier]; such a DVR has channels but no guide. */
@Serializable
data class Dvr(val key: String, val epgIdentifier: String? = null, val lineup: String)

/**
 * A channel Plex tuned for this device. It holds one of the server's tuners until it is reported
 * stopped. [id] is what the tune, the stream and every report call it: PMS serves no media to
 * another name.
 */
data class TunedSession(val id: String, val key: String, val ratingKey: String)

/** One EPG airing window on a channel, in epoch milliseconds. */
data class EpgAiring(
    val ratingKey: String,
    val channelIdentifier: String,
    val title: String,
    val startsAtMs: Long,
    val endsAtMs: Long,
    val onAir: Boolean,
    val partKey: String?,
    /** What is on, as the guide describes it; null when all that is known is the title. */
    val program: MediaItem? = null,
    /** Whether the guide gave its times. Without them it is on, but how far along nobody knows. */
    val exact: Boolean = true,
) {
    /** Whether time left can be told. A listing longer than a day fills a channel without a guide. */
    val isTimed: Boolean get() = exact && endsAtMs - startsAtMs <= LONGEST_PROGRAM_MS

    fun isOn(nowMs: Long): Boolean = nowMs in startsAtMs until endsAtMs

    companion object {
        private const val LONGEST_PROGRAM_MS = 24 * 3_600_000L

        /** Builds airings from a Plex `/{epg}/grid` response; entries without timing are dropped. */
        fun fromGrid(items: List<MediaItem>): List<EpgAiring> = airings(items, null)

        /** Some On Now providers omit times. Use the requested window only for those entries. */
        fun fromOnNow(items: List<MediaItem>, startMs: Long, endMs: Long): List<EpgAiring> =
            airings(items, startMs..<endMs)

        private fun airings(items: List<MediaItem>, fallback: OpenEndRange<Long>?): List<EpgAiring> = items.flatMap { item ->
            item.media.mapNotNull { media ->
                val channel = media.channelIdentifier ?: return@mapNotNull null
                val begins = media.beginsAt?.times(1_000) ?: fallback?.start ?: return@mapNotNull null
                val ends = media.endsAt?.times(1_000) ?: fallback?.endExclusive ?: return@mapNotNull null
                if (ends <= begins) return@mapNotNull null
                EpgAiring(item.ratingKey, channel, item.title, begins, ends, media.onAir ?: (fallback != null), media.parts.firstOrNull()?.key, item, exact = media.beginsAt != null && media.endsAt != null)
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

    /** What [channel] shows at [nowMs]. */
    fun airing(guide: List<EpgAiring>, channel: String, nowMs: Long): EpgAiring? = guide.firstOrNull { it.channelIdentifier == channel && it.isOn(nowMs) }

    /**
     * [fresh], with the programs that ended since [startMs] and that it leaves out: Plex drops a
     * program from its guide once it is over, though its half hour is still on screen.
     */
    fun refreshed(known: List<EpgAiring>, fresh: List<EpgAiring>, startMs: Long, nowMs: Long): List<EpgAiring> =
        known.filter { old ->
            old.endsAtMs <= nowMs && old.endsAtMs > startMs &&
                fresh.none { it.channelIdentifier == old.channelIdentifier && it.startsAtMs < old.endsAtMs && it.endsAtMs > old.startsAtMs }
        } + fresh

    /** Start of the slot containing [nowMs]. */
    fun slotStart(nowMs: Long, slotMinutes: Int): Long {
        val slotMs = slotMinutes * 60_000L
        return nowMs - Math.floorMod(nowMs, slotMs)
    }
}
