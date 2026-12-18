package gg.multiplex.core.playback

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.resolveUrl
import gg.multiplex.core.net.valueOrNull
import okhttp3.HttpUrl

enum class MediaTrack { Video, Audio }

/** How this device plays an item. Exactly one transport per plan. */
sealed interface PlaybackIntent {
    data class Direct(val media: MediaTrack, val url: String, val container: String) : PlaybackIntent

    /** HLS; on-demand playlists always carry `waitForSegments=1` so PMS never serves an empty manifest. */
    data class Hls(val media: MediaTrack, val url: String, val live: Boolean, val startMs: Long) : PlaybackIntent

    data class Image(val url: String) : PlaybackIntent
}

/** What the device decoders can handle. The Android app answers from `MediaCodecList`; tests inject fakes. */
fun interface DecoderSupport {
    fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo): Boolean
}

data class Viewport(val width: Float, val height: Float)

object PlaybackPlanner {
    fun plan(
        identity: ClientIdentity,
        server: VerifiedServer,
        item: MediaItem,
        decoders: DecoderSupport,
        offsetMs: Long,
        viewport: Viewport,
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

        if (container == "m3u8") {
            val url = session(identity, server, part.key) { builder ->
                if (!live) {
                    builder.setQueryParameter("offset", (startMs / 1_000).toString())
                    builder.setQueryParameter("waitForSegments", "1")
                }
            } ?: return unsupported(item, "its media part key is not a path on ${server.name}")
            return PlexResult.ok(PlaybackIntent.Hls(track, url, live, startMs))
        }

        if (decoders.canDirectPlay(track, container, media)) {
            val direct = resolveUrl("Direct play", server.uri, part.key).valueOrNull()?.newBuilder()
                ?.setQueryParameter("X-Plex-Token", server.accessToken)?.build()?.toString()
                ?: return unsupported(item, "its media part key is not a path on ${server.name}")
            return PlexResult.ok(PlaybackIntent.Direct(track, direct, container))
        }

        val path = if (track == MediaTrack.Video) "/video/:/transcode/universal/start.m3u8" else "/music/:/transcode/universal/start.m3u8"
        val url = session(identity, server, path) { builder ->
            builder.setQueryParameter("path", item.key)
            builder.setQueryParameter("protocol", "hls")
            builder.setQueryParameter("directStream", "1")
            builder.setQueryParameter("offset", (startMs / 1_000).toString())
            builder.setQueryParameter("waitForSegments", "1")
        } ?: return unsupported(item, "the server address is invalid")
        return PlexResult.ok(PlaybackIntent.Hls(track, url, live = false, startMs = startMs))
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
