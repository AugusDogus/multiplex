package gg.multiplex.core.media

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import gg.multiplex.core.net.valueOrNull
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.serialization.KSerializer
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import java.net.URLEncoder
import kotlin.math.roundToInt

@Serializable
private data class Container<T>(@SerialName("MediaContainer") val container: T)

@Serializable
private data class MetadataBody(@SerialName("Metadata") val metadata: List<MediaItem> = emptyList())

@Serializable
private data class SectionsBody(@SerialName("Directory") val directory: List<Section> = emptyList())

@Serializable
private data class DvrBody(@SerialName("Dvr") val dvrs: List<Dvr> = emptyList())

@Serializable
private data class RawChannel(
    val id: String? = null,
    val key: String? = null,
    val identifier: String? = null,
    val title: String,
    val callSign: String? = null,
    val vcn: String? = null,
    val channelVcn: String? = null,
    val thumb: String? = null,
) {
    fun toChannel(): Channel = Channel(
        id = id ?: key ?: identifier ?: title,
        title = title,
        callSign = callSign,
        vcn = vcn ?: channelVcn,
        thumb = thumb,
    )
}

@Serializable
private data class ChannelBody(@SerialName("Channel") val channels: List<RawChannel> = emptyList())

/** Direct Plex Media Server browsing for all five media kinds. */
class LibraryClient(private val http: PlexHttp) {
    private suspend fun <T> pms(server: VerifiedServer, operation: String, path: String, body: KSerializer<T>): PlexResult<T> =
        resolveUrl(operation, server.uri, path).flatMap { url ->
            http.json(operation, url, Container.serializer(body), token = server.accessToken)
        }.map { it.container }

    suspend fun sections(server: VerifiedServer): PlexResult<List<Section>> =
        pms(server, "List library sections", "/library/sections", SectionsBody.serializer()).map { it.directory }

    suspend fun items(server: VerifiedServer, sectionKey: String): PlexResult<List<MediaItem>> =
        pms(server, "List library section $sectionKey", "/library/sections/${encode(sectionKey)}/all", MetadataBody.serializer()).map { it.metadata }

    suspend fun children(server: VerifiedServer, ratingKey: String): PlexResult<List<MediaItem>> =
        pms(server, "List children of $ratingKey", "/library/metadata/${encode(ratingKey)}/children", MetadataBody.serializer()).map { it.metadata }

    /** One item by metadata key, for example the one a Watch Together room points at. */
    suspend fun item(server: VerifiedServer, key: String): PlexResult<MediaItem> =
        pms(server, "Load $key", key, MetadataBody.serializer()).flatMap { body ->
            val first = body.metadata.firstOrNull()
            if (first == null) {
                PlexResult.err(PlexError.ItemNotFound(key, "${server.name} has no item at $key. It may have been removed; pick something else to watch."))
            } else {
                PlexResult.ok(first)
            }
        }

    /** Every section Multiplex knows how to present, with its items, fetched concurrently. */
    suspend fun all(server: VerifiedServer): PlexResult<List<Library>> = sections(server).flatMap { sections ->
        val known = sections.mapNotNull { section -> MediaKind.fromSectionType(section.type)?.let { it to section } }
        val loaded = coroutineScope {
            known.map { (kind, section) -> async { items(server, section.key).map { Library(kind, section, it) } } }.awaitAll()
        }
        loaded.filterIsInstance<PlexResult.Err>().firstOrNull()
            ?: PlexResult.ok(loaded.mapNotNull { it.valueOrNull() })
    }

    suspend fun dvrs(server: VerifiedServer): PlexResult<List<Dvr>> =
        pms(server, "List DVRs", "/livetv/dvrs", DvrBody.serializer()).map { it.dvrs }

    /** Live TV channels through the DVR lineup, using Plex's `/livetv/epg/channels` endpoint. */
    suspend fun channels(server: VerifiedServer, dvr: Dvr): PlexResult<List<Channel>> =
        pms(server, "List channels for DVR ${dvr.key}", "/livetv/epg/channels?lineup=${encode(dvr.lineup)}", ChannelBody.serializer())
            .map { body -> body.channels.map { it.toChannel() } }

    /** EPG airings between [beginsAtMs] and [endsAtMs]. */
    suspend fun guide(server: VerifiedServer, dvr: Dvr, beginsAtMs: Long, endsAtMs: Long): PlexResult<List<EpgAiring>> =
        pms(
            server,
            "Load guide for DVR ${dvr.key}",
            "/${dvr.epgIdentifier}/grid?type=1&beginsAt=${beginsAtMs / 1_000}&endsAt=${endsAtMs / 1_000}",
            MetadataBody.serializer(),
        ).map { EpgAiring.fromGrid(it.metadata) }

    companion object {
        private fun encode(value: String): String = URLEncoder.encode(value, Charsets.UTF_8).replace("+", "%20")

        /** Server-side image transcode for posters, stills, album art and photos. */
        fun imageUrl(server: VerifiedServer, path: String, width: Float, height: Float): String? =
            server.uri.toHttpUrlOrNull()?.newBuilder()
                ?.encodedPath("/photo/:/transcode")
                ?.addQueryParameter("width", width.roundToInt().toString())
                ?.addQueryParameter("height", height.roundToInt().toString())
                ?.addQueryParameter("minSize", "1")
                ?.addQueryParameter("upscale", "1")
                ?.addQueryParameter("url", path)
                ?.addQueryParameter("X-Plex-Token", server.accessToken)
                ?.build()
                ?.toString()
    }
}
