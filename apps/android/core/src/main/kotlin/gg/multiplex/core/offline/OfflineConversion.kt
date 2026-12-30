package gg.multiplex.core.offline

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.MediaTrack
import kotlinx.coroutines.delay
import kotlinx.serialization.KSerializer
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

/** A copy the server is repackaging in its download queue. [item] describes the file it will hand over. */
data class OfflineConversion(val queue: Long, val id: Long, val item: MediaItem) {
    val place: ConversionPlace get() = ConversionPlace(queue, id)
}

@Serializable
private data class Reply<T>(@SerialName("MediaContainer") val container: T)

@Serializable
private data class Queue(val id: Long)

@Serializable
private data class QueuesBody(@SerialName("DownloadQueue") val queues: List<Queue> = emptyList())

@Serializable
private data class AddedBody(@SerialName("AddedQueueItems") val items: List<Queue> = emptyList())

@Serializable
private data class QueueTranscode(val progress: Double = 0.0)

@Serializable
private data class QueueItem(val status: String, val error: String? = null, @SerialName("TranscodeSession") val transcode: QueueTranscode? = null)

@Serializable
private data class ItemsBody(@SerialName("DownloadQueueItem") val items: List<QueueItem> = emptyList())

/**
 * Offline copies of files this device cannot play as they are, such as DTS audio without a DTS
 * decoder, which would otherwise download fine and play silently. The server copies the video (unless
 * no decoder here takes it) and every subtitle into Matroska and converts only the audio it must;
 * music becomes MP3.
 */
class OfflineConversions(private val http: PlexHttp) {
    private suspend fun <T> request(server: VerifiedServer, operation: String, path: String, body: KSerializer<T>, method: HttpMethod = HttpMethod.GET, query: List<Pair<String, String>> = emptyList()): PlexResult<T> =
        resolveUrl(operation, server.uri, path).flatMap { base ->
            val url = base.newBuilder().apply { query.forEach { (name, value) -> setQueryParameter(name, value) } }.build()
            http.json(operation, url, Reply.serializer(body), token = server.accessToken, method = method)
        }.map { it.container }

    suspend fun start(server: VerifiedServer, item: MediaItem, decoders: DecoderSupport): PlexResult<OfflineConversion> {
        val operation = "Prepare ${item.title} for offline playback"
        val audio = item.type == "track"
        val encodeVideo = !audio && item.media.firstOrNull()?.let(decoders::supportsVideo) == false
        val refused = PlexResult.err(PlexError.Download(item.ratingKey, "${server.name} did not accept \"${item.title}\" for conversion to a format this device plays. Nothing was saved. It still streams."))
        return request(server, operation, "/downloadQueue", QueuesBody.serializer(), HttpMethod.POST).flatMap { queues ->
            val queue = queues.queues.firstOrNull()?.id ?: return refused
            val query = listOf(
                "keys" to item.key, "protocol" to "http", "context" to "static",
                "directPlay" to "0", "directStream" to if (encodeVideo) "0" else "1", "directStreamAudio" to "1",
                "subtitles" to "embedded", "advancedSubtitles" to "text",
                "X-Plex-Client-Profile-Extra" to if (audio) MUSIC_PROFILE else videoProfile(if (encodeVideo) "h264" else "h264,hevc,av1,vp9"),
            )
            request(server, operation, "/downloadQueue/$queue/add", AddedBody.serializer(), HttpMethod.POST, query).flatMap { added ->
                val id = added.items.firstOrNull()?.id ?: return refused
                PlexResult.ok(OfflineConversion(queue, id, converted(item, if (audio) "mp3" else "mkv", encodeVideo)))
            }
        }
    }

    /** Waits until the file is ready, reporting progress from 0 to 1. False when the server does not know of it any more, as after a restart. */
    suspend fun await(server: VerifiedServer, copy: OfflineConversion, onProgress: (Float) -> Unit): PlexResult<Boolean> {
        while (true) {
            val body = when (val reply = request(server, "Check the offline copy", "/downloadQueue/${copy.queue}/items/${copy.id}", ItemsBody.serializer())) {
                is PlexResult.Err -> return if ((reply.error as? PlexError.Http)?.status in FORGOTTEN) PlexResult.ok(false) else reply
                is PlexResult.Ok -> reply.value
            }
            val entry = body.items.firstOrNull()
            when (entry?.status) {
                "available" -> return PlexResult.ok(true)
                null, "expired" -> return PlexResult.ok(false)
                "error" -> return PlexResult.err(
                    PlexError.Download(copy.item.ratingKey, "${server.name} could not convert \"${copy.item.title}\" to a format this device plays. Nothing was saved. It still streams, so try the download again later.", entry.error),
                )
                else -> onProgress(((entry.transcode?.progress ?: 0.0) / PERCENT).toFloat().coerceIn(0f, 1f))
            }
            delay(POLL_MS)
        }
    }

    /** The finished file. The queue belongs to this device, so its identity travels with the request. */
    fun fileUrl(server: VerifiedServer, copy: OfflineConversion): PlexResult<String> =
        resolveUrl("Download the offline copy", server.uri, "/downloadQueue/${copy.queue}/item/${copy.id}/media").map { url ->
            url.newBuilder().apply {
                http.identity.headers.forEach { (name, value) -> setQueryParameter(name, value) }
                setQueryParameter("X-Plex-Token", server.accessToken)
            }.build().toString()
        }

    /** Drops the copy from the server, ending the conversion if it is still running. */
    suspend fun discard(server: VerifiedServer, copy: OfflineConversion): PlexResult<Unit> {
        val operation = "Remove the prepared copy from the server"
        return resolveUrl(operation, server.uri, "/downloadQueue/${copy.queue}/items/${copy.id}")
            .flatMap { http.empty(operation, it, token = server.accessToken, method = HttpMethod.DELETE) }
    }

    companion object {
        private const val POLL_MS = 1_000L
        private val FORGOTTEN = setOf(404, 410)
        private const val PERCENT = 100
        private fun videoProfile(codecs: String) = "add-transcode-target(type=videoProfile&context=static&protocol=http&container=mkv&videoCodec=$codecs&audioCodec=aac&subtitleCodec=ass,srt,pgs,vobsub&replace=true)"
        private const val MUSIC_PROFILE = "add-transcode-target(type=musicProfile&context=static&protocol=http&container=mp3&audioCodec=mp3&replace=true)"

        /** Whether this device cannot play the original file. */
        fun isNeeded(item: MediaItem, decoders: DecoderSupport): Boolean {
            val media = item.media.firstOrNull() ?: return false
            val container = (item.firstPart?.container ?: media.container ?: return false).lowercase()
            return !decoders.canDirectPlay(if (item.type == "track") MediaTrack.Audio else MediaTrack.Video, container, media)
        }

        /** [item] as the converted file will be, so its record names the file that is really on disk. */
        private fun converted(item: MediaItem, container: String, encodeVideo: Boolean): MediaItem = item.copy(
            media = item.media.take(1).map { media ->
                media.copy(
                    container = container,
                    videoCodec = if (encodeVideo) "h264" else media.videoCodec,
                    audioCodec = if (container == "mp3") "mp3" else "aac",
                    parts = media.parts.take(1).map { part ->
                        val streams = if (encodeVideo) part.streams.map { if (it.kind == StreamKind.Video) it.copy(codec = "h264", bitDepth = 8) else it } else part.streams
                        part.copy(container = container, streams = streams)
                    },
                )
            },
        )
    }
}
