package gg.multiplex.core.playback

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.resolveUrl
import gg.multiplex.core.net.valueOrNull
import okhttp3.HttpUrl
import java.util.UUID

enum class MediaTrack { Video, Audio }

/**
 * A subtitle file PMS serves next to the media (`Stream.key`), attached to the player as a
 * side-loaded track. [url] is authenticated and always on the verified server's origin.
 */
data class SubtitleSidecar(
    val streamId: Long,
    val url: String,
    val mimeType: String,
    val language: String?,
    val label: String,
    val forced: Boolean,
    val selected: Boolean,
)

/** How this device plays an item. Exactly one transport per plan. */
sealed interface PlaybackIntent {
    data class Direct(
        val media: MediaTrack,
        val url: String,
        val container: String,
        val subtitles: List<SubtitleSidecar> = emptyList(),
    ) : PlaybackIntent

    /**
     * HLS; on-demand playlists always carry `waitForSegments=1` so PMS never serves an empty manifest.
     * [transcodeSession] names the universal-transcoder session to stop when playback ends; null
     * for HLS the server already serves as-is (Live TV, `.m3u8` parts).
     */
    data class Hls(
        val media: MediaTrack,
        val url: String,
        val live: Boolean,
        val startMs: Long,
        val subtitles: List<SubtitleSidecar> = emptyList(),
        val transcodeSession: String? = null,
    ) : PlaybackIntent

    data class Image(val url: String) : PlaybackIntent
}

/** What the device decoders can handle. The Android app answers from `MediaCodecList`; tests inject fakes. */
fun interface DecoderSupport {
    fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo): Boolean
}

data class Viewport(val width: Float, val height: Float)

/** Video ceiling sent to the PMS universal transcoder. */
data class TranscodeCap(val maxVideoBitrateKbps: Int, val width: Int, val height: Int) {
    val resolution: String get() = "${width}x$height"
}

/**
 * Personal video quality. [Original] direct plays whenever the decoders allow it; every capped
 * step forces a universal-transcoder HLS session at that bitrate and resolution.
 */
enum class PlaybackQuality(val label: String, val cap: TranscodeCap?) {
    Original("Original", null),
    P1080("1080p · 8 Mbps", TranscodeCap(maxVideoBitrateKbps = 8_000, width = 1920, height = 1080)),
    P720("720p · 4 Mbps", TranscodeCap(maxVideoBitrateKbps = 4_000, width = 1280, height = 720)),
    P480("480p · 1.5 Mbps", TranscodeCap(maxVideoBitrateKbps = 1_500, width = 720, height = 480)),
    ;

    /** The next step down, which the playback error recovery offers; null at the lowest step. */
    fun lower(): PlaybackQuality? = entries.getOrNull(ordinal + 1)
}

/** Media3-compatible MIME types for the sidecar formats PMS serves. */
object SubtitleMime {
    fun of(format: String?): String? = when (format?.lowercase()) {
        "srt", "subrip" -> "application/x-subrip"
        "ass", "ssa" -> "text/x-ssa"
        "vtt", "webvtt" -> "text/vtt"
        "ttml", "dfxp" -> "application/ttml+xml"
        else -> null
    }
}

object PlaybackPlanner {
    fun plan(
        identity: ClientIdentity,
        server: VerifiedServer,
        item: MediaItem,
        decoders: DecoderSupport,
        offsetMs: Long,
        viewport: Viewport,
        quality: PlaybackQuality = PlaybackQuality.Original,
        newSession: () -> String = { UUID.randomUUID().toString() },
    ): PlexResult<PlaybackIntent> {
        val media = item.media.firstOrNull()
        val part = media?.parts?.firstOrNull()
        if (media == null || part == null) return unsupported(item, "it has no playable media part")
        val container = (part.container ?: media.container ?: "").lowercase()

        if (item.type == "photo") {
            val url = LibraryClient.imageUrl(server, part.key, viewport.width, viewport.height)
                ?: return unsupported(item, "the server address is invalid")
            return PlexResult.ok(PlaybackIntent.Image(url))
        }

        val track = if (item.type == "track") MediaTrack.Audio else MediaTrack.Video
        val live = item.type == "channel" || (container == "m3u8" && item.duration == null)
        val startMs = if (live) 0 else maxOf(0, offsetMs)
        val subtitles = if (track == MediaTrack.Video && !live) sidecars(server, item) else emptyList()

        if (container == "m3u8") {
            val url = session(identity, server, part.key) { builder ->
                if (!live) {
                    builder.setQueryParameter("offset", (startMs / 1_000).toString())
                    builder.setQueryParameter("waitForSegments", "1")
                }
            } ?: return unsupported(item, "its media part key is not a path on ${server.name}")
            return PlexResult.ok(PlaybackIntent.Hls(track, url, live, startMs, subtitles))
        }

        // Quality only caps video; music always plays at the source bitrate.
        val cap = quality.cap.takeIf { track == MediaTrack.Video }
        if (cap == null && decoders.canDirectPlay(track, container, media)) {
            val direct = resolveUrl("Direct play", server.uri, part.key).valueOrNull()?.newBuilder()
                ?.setQueryParameter("X-Plex-Token", server.accessToken)?.build()?.toString()
                ?: return unsupported(item, "its media part key is not a path on ${server.name}")
            return PlexResult.ok(PlaybackIntent.Direct(track, direct, container, subtitles))
        }

        val path = if (track == MediaTrack.Video) "/video/:/transcode/universal/start.m3u8" else "/music/:/transcode/universal/start.m3u8"
        // A fresh id per plan, so replacing a session (quality change, next item) can stop the old one.
        val transcodeSession = newSession()
        val burn = track == MediaTrack.Video && burnSubtitles(item)
        val url = session(identity, server, path) { builder ->
            builder.setQueryParameter("session", transcodeSession)
            builder.setQueryParameter("X-Plex-Session-Identifier", transcodeSession)
            builder.setQueryParameter("path", item.key)
            // HLS cannot carry PGS / VobSub tracks, so the selected image subtitle is drawn into the video.
            if (burn) builder.setQueryParameter("subtitles", "burn")
            builder.setQueryParameter("protocol", "hls")
            builder.setQueryParameter("offset", (startMs / 1_000).toString())
            builder.setQueryParameter("waitForSegments", "1")
            if (cap == null && !burn) {
                builder.setQueryParameter("directStream", "1")
            } else {
                // Bitrate caps and burned subtitles both require encoding the video.
                builder.setQueryParameter("directPlay", "0")
                builder.setQueryParameter("directStream", "0")
                builder.setQueryParameter("directStreamAudio", "1")
            }
            if (cap != null) {
                builder.setQueryParameter("maxVideoBitrate", cap.maxVideoBitrateKbps.toString())
                builder.setQueryParameter("videoBitrate", cap.maxVideoBitrateKbps.toString())
                builder.setQueryParameter("videoResolution", cap.resolution)
            }
        } ?: return unsupported(item, "the server address is invalid")
        return PlexResult.ok(PlaybackIntent.Hls(track, url, live = false, startMs = startMs, subtitles = subtitles, transcodeSession = transcodeSession))
    }

    /** Image-based subtitle codecs as PMS reports them; these never survive an HLS transcode as text. */
    private val IMAGE_SUBTITLE_CODECS = setOf("pgs", "pgssub", "hdmv_pgs_subtitle", "vobsub", "dvd_subtitle", "dvdsub", "dvb_subtitle", "dvbsub")

    /** Whether a transcode of [item] must burn in its selected subtitle (PGS, VobSub, DVB). */
    fun burnSubtitles(item: MediaItem): Boolean =
        item.firstPart?.streams(StreamKind.Subtitle).orEmpty().any { it.selected && (it.codec?.lowercase() in IMAGE_SUBTITLE_CODECS || it.format?.lowercase() in IMAGE_SUBTITLE_CODECS) }

    /**
     * Sidecar subtitle streams of [item] that the player can side-load, with authenticated URLs.
     * Streams with an unsafe key or a format the player cannot parse (image subtitles) are skipped.
     */
    fun sidecars(server: VerifiedServer, item: MediaItem): List<SubtitleSidecar> =
        item.firstPart?.streams(StreamKind.Subtitle).orEmpty().mapNotNull { stream ->
            val key = stream.key ?: return@mapNotNull null
            val mime = SubtitleMime.of(stream.format ?: stream.codec) ?: return@mapNotNull null
            val url = resolveUrl("Load subtitles", server.uri, key).valueOrNull()?.newBuilder()
                ?.setQueryParameter("X-Plex-Token", server.accessToken)?.build()?.toString()
                ?: return@mapNotNull null
            SubtitleSidecar(
                streamId = stream.id,
                url = url,
                mimeType = mime,
                language = stream.languageCode ?: stream.language,
                label = stream.label,
                forced = stream.forced,
                selected = stream.selected,
            )
        }

    private fun session(identity: ClientIdentity, server: VerifiedServer, path: String, configure: (HttpUrl.Builder) -> Unit): String? {
        val builder = resolveUrl("Plan playback", server.uri, path).valueOrNull()?.newBuilder() ?: return null
        configure(builder)
        identity.headers.forEach { (name, value) -> builder.setQueryParameter(name, value) }
        builder.setQueryParameter("X-Plex-Token", server.accessToken)
        return builder.build().toString()
    }

    private fun unsupported(item: MediaItem, why: String): PlexResult<Nothing> = PlexResult.err(
        PlexError.PlaybackUnsupported(
            item.ratingKey,
            "Cannot play \"${item.title}\": $why. Try again, or ask the server owner to enable transcoding.",
        ),
    )
}
