package gg.multiplex.core.playback

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.resolveUrl
import gg.multiplex.core.net.valueOrNull
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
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
        /** The subtitle stream the transcoder draws into the video (`subtitles=burn`); null when none is. */
        val burnedSubtitleStreamId: Long? = null,
        /** Whether the server was told to send the video as it is, which this device then has to decode. */
        val copiesVideo: Boolean = false,
        /** Whether this device would have got the video as it is, if no subtitle had to be drawn into it. */
        val encodedForSubtitle: Boolean = false,
    ) : PlaybackIntent

    data class Image(val url: String) : PlaybackIntent
}

/** What the device decoders can handle. The Android app answers from `MediaCodecList`; tests inject fakes. */
fun interface DecoderSupport {
    fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo): Boolean

    /** Whether a decoder takes this video's codec, size and bit depth, in any container. */
    fun supportsVideo(media: MediaInfo): Boolean = true

    /** Simple test doubles accept all mapped codecs. Devices also check for an installed decoder. */
    fun supportsAudio(codec: String): Boolean = AudioMime.of(codec) != null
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
    P1080("1080p · 12 Mbps", TranscodeCap(maxVideoBitrateKbps = 12_000, width = 1920, height = 1080)),
    P720("720p · 4 Mbps", TranscodeCap(maxVideoBitrateKbps = 4_000, width = 1280, height = 720)),
    P480("480p · 1.5 Mbps", TranscodeCap(maxVideoBitrateKbps = 1_500, width = 720, height = 480)),
    ;

    /** The next step down, which the playback error recovery offers; null at the lowest step. */
    fun lower(): PlaybackQuality? = entries.getOrNull(ordinal + 1)
}

/** Audio formats the bundled Media3 player can pass to a device decoder. */
object AudioMime {
    fun of(codec: String?): String? = when (codec?.lowercase()) {
        "aac" -> "audio/mp4a-latm"
        "mp3" -> "audio/mpeg"
        "flac" -> "audio/flac"
        "opus" -> "audio/opus"
        "vorbis" -> "audio/vorbis"
        "ac3" -> "audio/ac3"
        "eac3" -> "audio/eac3"
        "pcm" -> "audio/raw"
        else -> null
    }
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
    private const val BAD_ADDRESS = "your Plex server gave an address for it that does not work"

    /** Live sessions a real PMS opens when it tunes a channel. Only its transcoder can stream them. */
    private const val TUNED_SESSIONS = "/livetv/sessions/"

    /** What converted music has to be. PMS knows no such format by itself, and without one it refuses to convert at all. */
    private const val MUSIC_PROFILE = "add-transcode-target(type=musicProfile&context=streaming&protocol=hls&container=mpegts&audioCodec=aac)"

    fun plan(
        identity: ClientIdentity,
        server: VerifiedServer,
        item: MediaItem,
        decoders: DecoderSupport,
        offsetMs: Long,
        viewport: Viewport,
        quality: PlaybackQuality = PlaybackQuality.Original,
        /**
         * Transcode even when direct play is possible, so the selected subtitle is drawn into the
         * video. Used when the player cannot render that track itself; ignored when the selected
         * subtitle is off or a side-loadable file. A selected subtitle that
         * [requiresBurnOnDirectPlay] is burned regardless.
         */
        burnSubtitles: Boolean = false,
        /** What the player failed on or rejected despite nominal support, so the server converts it. */
        convert: Set<Conversion> = emptySet(),
        /** The name a channel was tuned under. */
        tunedId: String? = null,
        newSession: () -> String = { UUID.randomUUID().toString() },
    ): PlexResult<PlaybackIntent> {
        val media = item.media.firstOrNull()
        val part = media?.parts?.firstOrNull()
        if (media == null || part == null) return unsupported(item, "your Plex server lists no file for it")
        val container = (part.container ?: media.container ?: "").lowercase()

        if (item.type == "photo") {
            val url = LibraryClient.imageUrl(server, part.key, viewport.width, viewport.height)
                ?: return unsupported(item, BAD_ADDRESS)
            return PlexResult.ok(PlaybackIntent.Image(url))
        }

        val track = if (item.type == "track") MediaTrack.Audio else MediaTrack.Video
        val live = item.type == "channel" || (container == "m3u8" && item.duration == null)
        val startMs = if (live) 0 else maxOf(0, offsetMs)
        val subtitles = if (track == MediaTrack.Video && !live) sidecars(server, item) else emptyList()

        if (live && item.key.startsWith(TUNED_SESSIONS)) {
            val transcodeSession = newSession()
            // The tuner's audio codec is not known yet (often AC-3), so it is always converted.
            val url = session(identity, server, "/video/:/transcode/universal/start.m3u8") { builder ->
                builder.setQueryParameter("session", transcodeSession)
                // PMS serves no media to a name the channel was not tuned with.
                tunedId?.let { builder.setQueryParameter("X-Plex-Session-Identifier", it) }
                builder.setQueryParameter("path", item.key)
                builder.setQueryParameter("protocol", "hls")
                builder.setQueryParameter("waitForSegments", "1")
                builder.setQueryParameter("directPlay", "0")
                builder.setQueryParameter("directStream", if (quality.cap == null) "1" else "0")
                builder.setQueryParameter("directStreamAudio", "0")
                builder.setQueryParameter("subtitles", "none")
                quality.cap?.let { cap ->
                    builder.setQueryParameter("maxVideoBitrate", cap.maxVideoBitrateKbps.toString())
                    builder.setQueryParameter("videoResolution", cap.resolution)
                }
            } ?: return unsupported(item, BAD_ADDRESS)
            return PlexResult.ok(PlaybackIntent.Hls(track, url, live = true, startMs = 0, transcodeSession = transcodeSession))
        }

        if (container == "m3u8") {
            val url = session(identity, server, part.key) { builder ->
                if (!live) {
                    builder.setQueryParameter("offset", (startMs / 1_000).toString())
                    builder.setQueryParameter("waitForSegments", "1")
                }
            } ?: return unsupported(item, BAD_ADDRESS)
            return PlexResult.ok(PlaybackIntent.Hls(track, url, live, startMs, subtitles))
        }

        // Quality only caps video; music always plays at the source bitrate.
        val cap = quality.cap.takeIf { track == MediaTrack.Video }
        // A transcode carries no subtitle rendition the player can show, so the selected embedded
        // (or image) subtitle is drawn into the video; side-loaded files stay client-side.
        val burned = if (track == MediaTrack.Video) burnedSubtitle(item) else null
        val burnAtOriginal = burned != null && (burnSubtitles || requiresBurnOnDirectPlay(burned))
        // The media summary can describe a different track. Only use it when PMS lists no audio.
        val audioId = StreamSelection.of(part).audioStreamId
        val audioCodec = if (audioId == null) media.audioCodec else part.streams(StreamKind.Audio).firstOrNull { it.id == audioId }?.codec
        // A listed stream with no codec is unsafe to copy. An item with no audio needs no conversion.
        val audioSupported = audioCodec?.let(decoders::supportsAudio) ?: (audioId == null)
        val needsAudio = Conversion.Audio in convert || !audioSupported
        val needsVideo = track == MediaTrack.Video && (Conversion.Video in convert || !decoders.supportsVideo(media))
        val playsDirectly = cap == null && convert.isEmpty() && !needsAudio && !needsVideo && decoders.canDirectPlay(track, container, media.copy(audioCodec = audioCodec))
        if (playsDirectly && !burnAtOriginal) {
            val direct = resolveUrl("Direct play", server.uri, part.key).valueOrNull()?.newBuilder()
                ?.setQueryParameter("X-Plex-Token", server.accessToken)?.build()?.toString()
                ?: return unsupported(item, BAD_ADDRESS)
            return PlexResult.ok(PlaybackIntent.Direct(track, direct, container, subtitles))
        }

        val path = if (track == MediaTrack.Video) "/video/:/transcode/universal/start.m3u8" else "/music/:/transcode/universal/start.m3u8"
        // A fresh id per plan, so replacing a session (quality change, next item) can stop the old one.
        val transcodeSession = newSession()
        val copyable = if (track == MediaTrack.Video && cap == null && !needsVideo) copyProfile(media, audioCodec.takeUnless { needsAudio }) else null
        val copyProfile = copyable.takeIf { burned == null }
        val url = session(identity, server, path) { builder ->
            // No X-Plex-Session-Identifier: progress reports carry none, and PMS would not see that both are one viewing.
            builder.setQueryParameter("session", transcodeSession)
            builder.setQueryParameter("path", item.key)
            if (track == MediaTrack.Audio) builder.setQueryParameter("X-Plex-Client-Profile-Extra", MUSIC_PROFILE)
            // Always explicit: PMS would otherwise apply its own subtitle default to the stream.
            if (track == MediaTrack.Video) builder.setQueryParameter("subtitles", if (burned != null) "burn" else "none")
            if (burned != null) builder.setQueryParameter("subtitleSize", "100")
            builder.setQueryParameter("protocol", "hls")
            builder.setQueryParameter("offset", (startMs / 1_000).toString())
            builder.setQueryParameter("waitForSegments", "1")
            builder.setQueryParameter("directPlay", "0")
            if (needsAudio) builder.setQueryParameter("directStreamAudio", "0")
            if (cap == null && burned == null && !needsVideo) {
                builder.setQueryParameter("directStream", "1")
                if (copyProfile != null) {
                    // PMS's own Android profile copies only H.264 up to 1080p: HEVC, 4K and HDR would be
                    // encoded down, and surround mixed to stereo.
                    builder.setQueryParameter("X-Plex-Client-Profile-Name", "Generic")
                    builder.setQueryParameter("X-Plex-Client-Profile-Extra", copyProfile)
                }
            } else {
                // Bitrate caps, burned subtitles and video the device cannot decode all require encoding the video.
                builder.setQueryParameter("directStream", "0")
                if (!needsAudio) builder.setQueryParameter("directStreamAudio", "1")
            }
            if (cap != null) {
                builder.setQueryParameter("maxVideoBitrate", cap.maxVideoBitrateKbps.toString())
                builder.setQueryParameter("videoBitrate", cap.maxVideoBitrateKbps.toString())
                builder.setQueryParameter("videoResolution", cap.resolution)
            }
        } ?: return unsupported(item, BAD_ADDRESS)
        return PlexResult.ok(
            PlaybackIntent.Hls(
                track,
                url,
                live = false,
                startMs = startMs,
                subtitles = subtitles,
                transcodeSession = transcodeSession,
                burnedSubtitleStreamId = burned?.id,
                copiesVideo = copyProfile != null,
                encodedForSubtitle = burned != null && (playsDirectly || copyable != null),
            ),
        )
    }

    /**
     * Codecs a stream may keep. PMS converts any other audio to AAC, up to 5.1. Null for video HLS
     * cannot carry, which PMS encodes: its own profile then holds the size to 1080p. Dolby Vision
     * profile 5 is encoded too, as an HEVC decoder shows it in the wrong colors.
     */
    private fun copyProfile(media: MediaInfo, playableAudio: String?): String? {
        if (media.dolbyVisionProfile == 5) return null
        val video = when (media.videoCodec?.lowercase()) {
            "h264" -> "h264"
            "hevc" -> "h264,hevc"
            else -> return null
        }
        // Never in MPEG-TS: PMS damages HEVC when it packs it that way, and phones show plain green.
        val audio = listOfNotNull("aac", playableAudio?.lowercase()?.takeIf { it == "ac3" || it == "eac3" })
        return "add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mp4" +
            "&videoCodec=$video&audioCodec=${audio.joinToString(",")}&replace=true)"
    }

    /**
     * The decision to request right before opening [streamUrl], or null when it opens no transcode. PMS
     * answers the stream with HTTP 400 without one, and counts it only for the session it names.
     */
    fun decisionUrl(streamUrl: String): String? {
        val url = streamUrl.toHttpUrlOrNull() ?: return null
        val last = url.pathSize - 1
        if (!url.encodedPath.endsWith("/:/transcode/universal/start.m3u8") || url.queryParameter("session") == null) return null
        return url.newBuilder().setPathSegment(last, "decision").build().toString()
    }

    /** [streamUrl], prepared by the server from [positionMs] on. What it does not make while it plays, and a live channel, stays as it is. */
    fun preparedFrom(streamUrl: String, positionMs: Long): String {
        val url = streamUrl.toHttpUrlOrNull()?.takeIf(::isPrepared) ?: return streamUrl
        // The playlist lists the whole title on the same clock all the same, so positions stay what they are.
        return url.newBuilder().setQueryParameter("offset", (maxOf(0, positionMs) / 1_000).toString()).build().toString()
    }

    /** Whether the pieces of the stream at [streamUrl] tell their place in the film, which the playlist does not describe well for video that is sent as it is. */
    fun tellsFilmTime(streamUrl: String): Boolean {
        val url = streamUrl.toHttpUrlOrNull() ?: return false
        return isPrepared(url) && url.encodedPath.endsWith("/video/:/transcode/universal/start.m3u8") && url.queryParameter("session") != null
    }

    private fun isPrepared(url: HttpUrl): Boolean =
        url.encodedPath.endsWith("/:/transcode/universal/start.m3u8") && url.queryParameter("path")?.startsWith(TUNED_SESSIONS) == false

    /**
     * The selected subtitle a transcode of [item] must burn in: any embedded track (PGS, VobSub,
     * or text the transcoded HLS cannot carry) or an external file the player cannot side-load.
     * Null when subtitles are off or the selection is a side-loadable file.
     */
    fun burnedSubtitle(item: MediaItem): Stream? =
        item.firstPart?.streams(StreamKind.Subtitle).orEmpty().firstOrNull { it.selected }?.takeUnless(::sideLoadable)

    /** A subtitle file next to the media in a format the player parses itself (SRT, ASS, VTT, TTML). */
    fun sideLoadable(stream: Stream): Boolean = stream.key != null && SubtitleMime.of(stream.format ?: stream.codec) != null

    /**
     * A subtitle file next to the media that direct play cannot show (PGS `.sup`, VobSub
     * `.idx`/`.sub`): the player neither side-loads nor demuxes it, so only a burn shows it.
     */
    fun requiresBurnOnDirectPlay(stream: Stream): Boolean = stream.isExternal && !sideLoadable(stream)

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
            "\"${item.title}\" cannot be played: $why. Pick something else, or ask the server's owner to check it.",
        ),
    )
}
