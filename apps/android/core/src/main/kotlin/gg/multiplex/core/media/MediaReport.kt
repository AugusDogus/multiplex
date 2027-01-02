package gg.multiplex.core.media

import java.util.Locale

/** One labelled value in Get Info. */
data class InfoRow(val label: String, val value: String)

data class StreamReport(val kind: StreamKind, val title: String, val rows: List<InfoRow>)

data class PartReport(val file: String?, val rows: List<InfoRow>, val streams: List<StreamReport>)

data class VersionReport(val label: String, val rows: List<InfoRow>, val parts: List<PartReport>)

/** One audio or subtitle track on one line: its [language], and what else tells it apart. */
data class TrackLine(val language: String, val details: List<String>)

/** One file in short: what people look for first, then its tracks. [label] tells it from the item's other files. */
data class FileBrief(val label: String?, val file: String?, val facts: List<InfoRow>, val audio: List<TrackLine>, val subtitles: List<TrackLine>)

/** What Get Info and an item's Video / Audio / Subtitles strip say about its files. */
object MediaReport {
    private val SIZE_UNITS = listOf("B", "KB", "MB", "GB", "TB")

    /** `H.264`, `HEVC`, `AC3`. */
    fun codec(codec: String): String = if (codec.equals("h264", ignoreCase = true)) "H.264" else codec.uppercase()

    /** `1.4 GB`. */
    fun fileSize(bytes: Long): String {
        var value = bytes.toDouble()
        var unit = 0
        while (value >= 1024 && unit < SIZE_UNITS.lastIndex) {
            value /= 1024
            unit++
        }
        return if (unit == 0 || value >= 100) "%.0f %s".format(Locale.ROOT, value, SIZE_UNITS[unit]) else "%.1f %s".format(Locale.ROOT, value, SIZE_UNITS[unit])
    }

    /** `8.2 Mbps`, `640 kbps`. */
    fun bitrate(kbps: Long): String = if (kbps >= 1_000) "%.1f Mbps".format(Locale.ROOT, kbps / 1_000.0) else "$kbps kbps"

    private fun rows(vararg entries: Pair<String, String?>): List<InfoRow> =
        entries.mapNotNull { (label, value) -> value?.takeIf(String::isNotBlank)?.let { InfoRow(label, it) } }

    private fun size(width: Int?, height: Int?): String? = if (width != null && height != null) "$width×$height" else null

    private fun yes(flag: Boolean): String? = if (flag) "Yes" else null

    private fun decimal(value: Double): String = "%.3f".format(Locale.ROOT, value).trimEnd('0').trimEnd('.')

    /** Every version, file and stream; empty for items with no files of their own, such as shows. */
    fun of(item: MediaItem): List<VersionReport> = item.media.mapIndexed { index, media ->
        val pixels = size(media.width, media.height)
        VersionReport(
            label = if (item.media.size > 1) "Version ${index + 1}" else "Media",
            rows = rows(
                "Container" to media.container?.uppercase(),
                "Resolution" to (media.videoResolution?.let(::resolution)?.let { if (pixels == null) it else "$it ($pixels)" } ?: pixels),
                "Video codec" to media.videoCodec?.let(::codec),
                "Frame rate" to media.videoFrameRate,
                "Bitrate" to media.bitrate?.takeIf { it > 0 }?.let(::bitrate),
                "Audio codec" to media.audioCodec?.let(::codec),
                "Audio channels" to media.audioChannels?.toString(),
            ),
            parts = media.parts.map { part ->
                PartReport(
                    file = part.file,
                    rows = rows(
                        "Size" to part.size?.takeIf { it > 0 }?.let(::fileSize),
                        "Duration" to part.duration?.takeIf { it > 0 }?.let(MediaFormat::duration),
                    ),
                    streams = part.streams.mapNotNull { stream -> stream.kind?.let { StreamReport(it, stream.label, streamRows(it, stream)) } },
                )
            },
        )
    }

    /** Every file of [item] in short, for a screen one scrolls with a finger; empty for items without files of their own. */
    fun brief(item: MediaItem): List<FileBrief> = item.media.flatMapIndexed { version, media ->
        media.parts.mapIndexed { index, part ->
            val video = part.streams(StreamKind.Video).firstOrNull()
            val audio = part.streams(StreamKind.Audio)
            val sound = audio.firstOrNull { it.selected } ?: audio.firstOrNull { it.default } ?: audio.firstOrNull()
            val pixels = size(media.width ?: video?.width, media.height ?: video?.height)
            val resolution = media.videoResolution?.let(::resolution)
            FileBrief(
                label = listOfNotNull("Version ${version + 1}".takeIf { item.media.size > 1 }, "Part ${index + 1}".takeIf { media.parts.size > 1 }).joinToString(", ").ifEmpty { null },
                file = part.file,
                facts = rows(
                    "Size" to part.size?.takeIf { it > 0 }?.let(::fileSize),
                    "Length" to (part.duration ?: media.duration)?.takeIf { it > 0 }?.let(MediaFormat::duration),
                    "Resolution" to (resolution?.let { if (pixels == null) it else "$it ($pixels)" } ?: pixels),
                    "HDR" to video?.let(::range),
                    "Sound" to (sound?.let { trackLine(it).run { (listOf(language) + details).joinToString(" ") } } ?: media.audioCodec?.let(::codec)),
                    "Video" to (video?.codec ?: media.videoCodec)?.let(::codec),
                    "Bitrate" to media.bitrate?.takeIf { it > 0 }?.let(::bitrate),
                ),
                audio = audio.map(::trackLine),
                subtitles = part.streams(StreamKind.Subtitle).map(::trackLine),
            )
        }
    }

    /** What [tracks] are, on one line: the language of the only one, or how many there are. */
    fun count(tracks: List<TrackLine>): String {
        val languages = tracks.map { it.language }.distinct().size
        return when (tracks.size) {
            1 -> tracks.first().language
            languages -> "$languages languages"
            else -> "${tracks.size} tracks"
        }
    }

    /** `Dolby Vision`, `HDR10`, `HLG`; `No` for a picture in the standard range. */
    private fun range(video: Stream): String? = when {
        video.dolbyVisionProfile != null -> "Dolby Vision"
        video.colorTrc == "smpte2084" -> "HDR10"
        video.colorTrc == "arib-std-b67" -> "HLG"
        // Servers leave the curve out of what they did not look into.
        video.colorTrc == null && video.bitDepth == null -> null
        else -> "No"
    }

    private fun trackLine(stream: Stream): TrackLine {
        val language = stream.language ?: stream.languageCode ?: "Unknown language"
        val channels = stream.channels?.let { CHANNELS[it] ?: "$it channels" }
        val format = (stream.codec ?: stream.format)?.let(::codec)
        return TrackLine(
            language,
            listOfNotNull(
                format,
                channels.takeIf { stream.kind == StreamKind.Audio },
                "Forced".takeIf { stream.forced },
                "SDH".takeIf { stream.hearingImpaired },
                stream.title?.takeIf { it.isNotBlank() && !it.equals(language, ignoreCase = true) },
            ),
        )
    }

    private val CHANNELS = mapOf(1 to "Mono", 2 to "Stereo", 6 to "5.1", 7 to "6.1", 8 to "7.1")

    private fun streamRows(kind: StreamKind, stream: Stream): List<InfoRow> {
        val codec = "Codec" to stream.codec?.let(::codec)
        val bitrate = "Bitrate" to stream.bitrate?.takeIf { it > 0 }?.let(::bitrate)
        return when (kind) {
            StreamKind.Video -> rows(
                codec,
                "Resolution" to size(stream.width, stream.height),
                "Bit depth" to stream.bitDepth?.let { "$it-bit" },
                "Frame rate" to stream.frameRate?.let { "${decimal(it)} fps" },
                "Profile" to stream.profile,
                bitrate,
            )
            StreamKind.Audio -> rows(
                codec,
                "Channels" to (stream.audioChannelLayout ?: stream.channels?.toString()),
                "Language" to stream.language,
                bitrate,
                "Selected" to yes(stream.selected),
                "Default" to yes(stream.default),
            )
            StreamKind.Subtitle -> rows(
                codec,
                "Language" to stream.language,
                "Format" to stream.format,
                "Forced" to yes(stream.forced),
                "SDH" to yes(stream.hearingImpaired),
                "Default" to yes(stream.default),
            )
        }
    }

    /** Plex's `1080`, `4k` and `sd` as people write them: 1080p, 4K, SD. */
    private fun resolution(plex: String): String = if (plex.all(Char::isDigit)) "${plex}p" else plex.uppercase()

    /** The Video / Audio / Subtitles strip: the picture, the audio that plays, and the subtitles on offer. */
    fun strip(item: MediaItem): List<InfoRow> {
        val media = item.media.firstOrNull()
        val part = item.firstPart ?: return emptyList()
        val video = part.streams(StreamKind.Video).firstOrNull()
        val audio = part.streams(StreamKind.Audio).let { all -> all.firstOrNull { it.selected } ?: all.firstOrNull { it.default } ?: all.firstOrNull() }
        val subtitles = part.streams(StreamKind.Subtitle).let { all -> all.firstOrNull { it.selected } ?: all.firstOrNull() }
        val resolution = (media?.videoResolution ?: (media?.height ?: video?.height)?.toString())?.let(::resolution)
        val codec = (video?.codec ?: media?.videoCodec)?.let(::codec)
        return rows(
            "Video" to if (resolution != null && codec != null) "$resolution ($codec)" else resolution ?: codec,
            "Audio" to audio?.label,
            "Subtitles" to subtitles?.label,
        )
    }
}
