package gg.multiplex.core.media

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.Listing
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.Reshaping
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import gg.multiplex.core.net.valueOrNull
import gg.multiplex.core.reach.ServerLoss
import gg.multiplex.core.reach.ServerWatch
import gg.multiplex.core.reach.Servers
import gg.multiplex.core.together.SourceUri
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.serialization.KSerializer
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.builtins.ListSerializer
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import java.net.URLEncoder
import kotlin.math.roundToInt

@Serializable
private data class Container<T>(@SerialName("MediaContainer") val container: T)

@Serializable
private data class MetadataBody(@Listing @SerialName("Metadata") val metadata: List<MediaItem> = emptyList())

/** The answer about one title. */
@Serializable
private data class OneItemBody(@Listing(needsOne = true) @SerialName("Metadata") val metadata: List<MediaItem> = emptyList())

/** A part of a long list, with a null for each row that cannot be read. */
@Serializable
private data class PagedMetadataBody(
    val totalSize: Int? = null,
    @Listing @SerialName("Metadata") val metadata: List<MediaItem?> = emptyList(),
)

/** Some PMS versions wrap hub items in `Hub`, others (`/hubs/.../items`) return `Metadata` directly. */
@Serializable
private data class HubsBody(
    @Listing @SerialName("Hub") val hubs: List<Hub> = emptyList(),
    @Listing @SerialName("Metadata") val metadata: List<MediaItem> = emptyList(),
)

@Serializable
private data class CollectionsBody(@Listing @SerialName("Metadata") val metadata: List<MediaCollection> = emptyList())

@Serializable
private data class PlaylistsBody(@Listing @SerialName("Metadata") val metadata: List<RawPlaylist> = emptyList())

@Serializable
private data class SectionsBody(@Listing @SerialName("Directory") val directory: List<Section> = emptyList())

@Serializable
private data class DvrBody(@Listing @SerialName("Dvr") val dvrs: List<Dvr> = emptyList())

@Serializable
private data class RawChannel(
    val id: String? = null,
    val key: String? = null,
    val identifier: String? = null,
    val title: String? = null,
    val callSign: String? = null,
    val vcn: String? = null,
    val channelVcn: String? = null,
    val thumb: String? = null,
) {
    /** Untitled channels (real PMS lineups have them) are named by call sign, then number; a channel with no identity at all is dropped. */
    fun toChannel(): Channel? {
        val number = vcn ?: channelVcn
        val name = title ?: callSign ?: number
        val channelId = id ?: key ?: identifier ?: name ?: return null
        return Channel(
            id = channelId,
            title = name ?: "Channel $channelId",
            callSign = callSign,
            vcn = number,
            thumb = thumb,
        )
    }
}

/** One program, which Plex sends bare here though it lists programs everywhere else. */
private object TunedProgram : Reshaping<List<MediaItem>>(ListSerializer(MediaItem.serializer())) {
    override fun shape(element: JsonElement): JsonElement = element as? JsonArray ?: JsonArray(listOf(element))
}

@Serializable
private data class TuneGrab(@SerialName("Metadata") @Serializable(TunedProgram::class) val metadata: List<MediaItem> = emptyList())

@Serializable
private data class TuneSubscription(@SerialName("MediaGrabOperation") val grabs: List<TuneGrab> = emptyList())

/**
 * `POST /livetv/dvrs/{dvr}/channels/{channel}/tune`: the live session, inside the subscription
 * Plex opened for it. A refusal is also a 200, with only a [message].
 */
@Serializable
private data class TuneBody(
    @SerialName("MediaSubscription") val subscriptions: List<TuneSubscription> = emptyList(),
    val message: String? = null,
) {
    val session: MediaItem? get() = subscriptions.flatMap { it.grabs }.flatMap { it.metadata }.firstOrNull { it.firstPart != null }
}

@Serializable
private data class ChannelBody(@Listing @SerialName("Channel") val channels: List<RawChannel> = emptyList())

/** `/:/timeline` playback states, as on Web: a stall is still `playing`, so buffering is never its own report. */
enum class TimelineState(val wire: String) {
    Playing("playing"),
    Paused("paused"),
    Stopped("stopped"),
}

/** Direct Plex Media Server browsing for all five media kinds. */
class LibraryClient private constructor(private val http: PlexHttp, private val servers: Servers?, private val answers: KeptAnswers?, private val source: Source) {
    constructor(http: PlexHttp, servers: Servers? = null, answers: KeptAnswers? = null) : this(http, servers, answers, Source.Watched)

    private sealed interface Source {
        /** The servers as they are reached now, each of them watched. */
        data object Watched : Source

        /** The very server that is named, whatever is known of it. */
        data class Direct(val profile: String) : Source

        data class Of(val profile: String) : Source

        /** What they answered before, from this device. */
        data class Kept(val profile: String?) : Source
    }

    /** Asks the servers it is given, for finding out whether they are there. What they answer is kept for [profile]. */
    fun direct(profile: String) = LibraryClient(http, servers, answers, Source.Direct(profile))

    /** Asks for [profile], also once somebody else is signed in, and then with the server as it is given: never with their sign-in. */
    fun of(profile: String) = LibraryClient(http, servers, answers, Source.Of(profile))

    /** Answers from what was kept, of [profile] or of whoever is signed in, and asks no server. */
    fun kept(profile: String? = null) = LibraryClient(http, servers, answers, Source.Kept(profile))

    private suspend fun <T> pms(
        server: VerifiedServer,
        operation: String,
        path: String,
        body: KSerializer<T>,
        method: HttpMethod = HttpMethod.GET,
        timeoutMs: Long? = null,
        headers: Map<String, String> = emptyMap(),
        /** Whether the answer still says something later. */
        keeps: Boolean = method == HttpMethod.GET,
    ): PlexResult<T> {
        val id = server.machineIdentifier
        val container = Container.serializer(body)
        if (source is Source.Kept) return kept(operation, server, path, container).map { it.container }
        return asked(operation, server) { target, profile ->
            val season = answers?.season ?: 0
            resolveUrl(operation, target.uri, path).flatMap { url ->
                http.json(operation, url, container, target.accessToken, method, timeoutMs = timeoutMs, headers = headers, server = server.name) { text ->
                    if (keeps && profile != null) answers?.keep(profile, id, path, text, target.accessToken, season)
                }
            }
        }.map { it.container }
    }

    private suspend fun <T> kept(operation: String, server: VerifiedServer, path: String, body: KSerializer<T>): PlexResult<T> {
        val id = server.machineIdentifier
        val profile = (source as? Source.Kept)?.profile ?: servers?.known?.value?.profile
        val text = profile?.let { answers?.read(it, id, path) } ?: return PlexResult.err(PlexError.ItemNotFound(path, "This was not kept on this device."))
        return resolveUrl(operation, server.uri, path).flatMap { http.decoded(operation, it, body, text) }.also { if (it is PlexResult.Err) answers?.drop(profile, id, path) }
    }

    /** Sends a request to [server] as it is reached now, for the profile that is known to have it there, and lets the watch hear how it went. */
    private suspend fun <T> asked(operation: String, server: VerifiedServer, send: suspend (VerifiedServer, profile: String?) -> PlexResult<T>): PlexResult<T> {
        val id = server.machineIdentifier
        val servers = servers ?: return send(server, null)
        when (source) {
            is Source.Of -> if (servers.known.value.profile != source.profile) {
                return if (server.accessToken.isEmpty()) PlexResult.err(Servers.notAsked(operation, server, ServerLoss.Silent)) else send(server, source.profile)
            }
            is Source.Direct -> return send(server, source.profile)
            is Source.Kept -> return PlexResult.err(Servers.notAsked(operation, server, ServerLoss.Silent))
            Source.Watched -> Unit
        }
        val route = servers.route(server)
        if (route == null) {
            servers.listener?.onWanted(id)
            return PlexResult.err(Servers.notAsked(operation, server, servers.known.value.gone[id] ?: ServerLoss.Silent))
        }
        val result = coroutineScope {
            val slow = launch {
                delay(ServerWatch.SLOW_MS)
                servers.listener?.onSlow(id)
            }
            send(route.of(server), route.profile.takeIf { id in route.servers }).also { slow.cancel() }
        }
        servers.listener?.onAnswer(id, result.errorOrNull()?.let(ServerLoss::of))
        return result
    }

    suspend fun sections(server: VerifiedServer): PlexResult<List<Section>> =
        pms(server, "List library sections", "/library/sections", SectionsBody.serializer()).map { it.directory }

    private suspend fun pmsAction(server: VerifiedServer, operation: String, path: String, method: HttpMethod = HttpMethod.GET): PlexResult<Unit> =
        asked(operation, server) { target, _ -> resolveUrl(operation, target.uri, path).flatMap { url -> http.empty(operation, url, token = target.accessToken, method = method, server = server.name) } }

    /** Full metadata for one item, including `Media.Part.Stream` tracks and intro / credits markers. */
    suspend fun metadata(server: VerifiedServer, ratingKey: String): PlexResult<MediaItem> =
        item(server, "/library/metadata/${encode(ratingKey)}?includeMarkers=1&includeChapters=1")

    /** In-progress items across every library, newest first, from `/hubs/continueWatching`. */
    suspend fun continueWatching(server: VerifiedServer): PlexResult<List<MediaItem>> =
        pms(server, "Load Continue Watching", "/hubs/continueWatching", HubsBody.serializer())
            .map { body -> (body.hubs.flatMap { it.items } + body.metadata).distinctBy { it.ratingKey } }

    /**
     * Drops [ratingKey] from Continue Watching (`PUT /actions/removeFromContinueWatching`). Its
     * watched state and play count are kept; only the resume point is cleared.
     */
    suspend fun removeFromContinueWatching(server: VerifiedServer, ratingKey: String): PlexResult<Unit> =
        pmsAction(
            server,
            "Remove $ratingKey from Continue Watching",
            "/actions/removeFromContinueWatching?ratingKey=${encode(ratingKey)}",
            HttpMethod.PUT,
        )

    /** One library's own hubs (`/hubs/sections/{key}`), such as Recently Added in it; empty hubs are dropped. */
    suspend fun sectionHubs(server: VerifiedServer, sectionKey: String, count: Int = SECTION_HUB_COUNT): PlexResult<List<Hub>> =
        pms(server, "Load hubs for library section $sectionKey", "/hubs/sections/${encode(sectionKey)}?count=${count.coerceAtLeast(1)}", HubsBody.serializer())
            .map { body -> body.hubs.filter { it.title.isNotBlank() && it.items.isNotEmpty() } }

    /** The server's Home rows (`GET /hubs`) under their Plex titles. Continue Watching has its own row, playlists are in their libraries, and empty hubs are dropped. */
    suspend fun homeHubs(server: VerifiedServer, count: Int = SECTION_HUB_COUNT): PlexResult<List<Hub>> =
        pms(server, "Load Home on ${server.name}", "/hubs?count=${count.coerceAtLeast(1)}", HubsBody.serializer())
            .map { body -> body.hubs.filter { it.title.isNotBlank() && it.items.isNotEmpty() && !it.isContinueWatching && it.type != "playlist" } }

    /** One [page] of everything behind a hub's `key`. */
    suspend fun hubItems(server: VerifiedServer, key: String, page: Page): PlexResult<ItemsPage> {
        val separator = if ('?' in key) '&' else '?'
        return pms(server, "Load $key", "$key$separator${page.query}", PagedMetadataBody.serializer())
            .map { ItemsPage.of(it.metadata, page, it.totalSize) }
    }

    /** What the Library tab can show for a section: its types, each with the filters and sorts the server offers. */
    suspend fun browseTypes(server: VerifiedServer, sectionKey: String): PlexResult<List<BrowseType>> =
        pms(
            server,
            "Load filters for library section $sectionKey",
            "/library/sections/${encode(sectionKey)}/all?includeMeta=1&${Page(0, 1).query}",
            BrowseMetaBody.serializer(),
        ).map { it.types }

    /** One [page] of a section under [query]. */
    suspend fun browse(server: VerifiedServer, sectionKey: String, query: LibraryQuery, page: Page): PlexResult<ItemsPage> {
        val parameters = query.parameters.joinToString("&") { (name, value) -> "${encode(name)}=${encode(value)}" }
        return pms(server, "List library section $sectionKey", "/library/sections/${encode(sectionKey)}/all?$parameters&${page.query}", PagedMetadataBody.serializer())
            .map { ItemsPage.of(it.metadata, page, it.totalSize) }
    }

    /** The values [filter] offers, such as every genre in the section. */
    suspend fun filterValues(server: VerifiedServer, filter: BrowseFilter): PlexResult<List<FilterValue>> =
        pms(server, "Load ${filter.title} values", filter.key, FilterValuesBody.serializer()).map { it.values }

    /** Where each letter starts in the listing [query] gives, in title order. */
    suspend fun letters(server: VerifiedServer, sectionKey: String, query: LibraryQuery): PlexResult<LetterIndex> {
        val parameters = query.parameters.joinToString("&") { (name, value) -> "${encode(name)}=${encode(value)}" }
        return pms(server, "List letters in library section $sectionKey", "/library/sections/${encode(sectionKey)}/firstCharacter?$parameters", LettersBody.serializer())
            .map { LetterIndex.of(it.letters) }
    }

    /** The rows of titles like [ratingKey]: similar ones, and more with its cast. */
    suspend fun related(server: VerifiedServer, ratingKey: String, count: Int = SECTION_HUB_COUNT): PlexResult<List<Hub>> =
        pms(server, "Load titles related to $ratingKey", "/library/metadata/${encode(ratingKey)}/related?count=${count.coerceAtLeast(1)}", HubsBody.serializer())
            .map { body -> body.hubs.filter { it.title.isNotBlank() && it.items.isNotEmpty() } }

    /** The section's genres as art tiles; each opens the Library tab filtered to it. */
    suspend fun categories(server: VerifiedServer, sectionKey: String): PlexResult<List<LibraryCategory>> =
        pms(server, "List categories in library section $sectionKey", "/library/sections/${encode(sectionKey)}/categories", CategoriesBody.serializer())
            .map { it.categories }

    /** The collections of one library section. */
    suspend fun collections(server: VerifiedServer, sectionKey: String): PlexResult<List<MediaCollection>> =
        pms(server, "List collections in library section $sectionKey", "/library/sections/${encode(sectionKey)}/collections", CollectionsBody.serializer())
            .map { it.metadata }

    /** The items of one collection, in the collection's order. */
    suspend fun collectionItems(server: VerifiedServer, collectionRatingKey: String): PlexResult<List<MediaItem>> =
        pms(server, "List collection $collectionRatingKey", "/library/collections/${encode(collectionRatingKey)}/children", MetadataBody.serializer())
            .map { it.metadata }

    /** Every playlist on the server. */
    suspend fun playlists(server: VerifiedServer): PlexResult<List<Playlist>> =
        pms(server, "List playlists on ${server.name}", "/playlists", PlaylistsBody.serializer())
            .map { body -> body.metadata.mapNotNull { it.toPlaylist() } }

    /** The items of one playlist, in playlist order. */
    suspend fun playlistItems(server: VerifiedServer, playlistRatingKey: String): PlexResult<List<MediaItem>> =
        pms(server, "List playlist $playlistRatingKey", "/playlists/${encode(playlistRatingKey)}/items", MetadataBody.serializer())
            .map { it.metadata }

    /** Creates a regular playlist named [title] holding [item]. Items a playlist cannot hold are refused before anything is sent. */
    suspend fun createPlaylist(server: VerifiedServer, title: PlaylistTitle, item: MediaItem): PlexResult<Playlist> {
        val operation = "Create playlist ${title.value}"
        val type = playlistTypeOf(item) ?: return notPlaylistable(item)
        val query = "type=${type.wire}&title=${encode(title.value)}&smart=0&uri=${encode(itemUri(server, item))}"
        return playlistMutation(server, operation, "/playlists?$query", HttpMethod.POST)
    }

    /** Appends [item] to [playlist]; a playlist of another type is refused before anything is sent. */
    suspend fun addToPlaylist(server: VerifiedServer, playlist: Playlist, item: MediaItem): PlexResult<Playlist> {
        val operation = "Add ${item.title} to ${playlist.title}"
        if (playlistTypeOf(item) != playlist.type) return notPlaylistable(item, playlist)
        val path = "/playlists/${encode(playlist.ratingKey)}/items?uri=${encode(itemUri(server, item))}"
        return playlistMutation(server, operation, path, HttpMethod.PUT)
    }

    /** Puts the entry [id] of a playlist behind the one numbered [after], or first without one. */
    suspend fun movePlaylistItem(server: VerifiedServer, playlistRatingKey: String, id: Long, after: Long?): PlexResult<Unit> =
        pmsAction(server, "Move an item in playlist $playlistRatingKey", "/playlists/${encode(playlistRatingKey)}/items/$id/move" + after?.let { "?after=$it" }.orEmpty(), HttpMethod.PUT)

    /** Takes the entry [id] out of a playlist. The title stays in its library. */
    suspend fun removePlaylistItem(server: VerifiedServer, playlistRatingKey: String, id: Long): PlexResult<Unit> =
        pmsAction(server, "Remove an item from playlist $playlistRatingKey", "/playlists/${encode(playlistRatingKey)}/items/$id", HttpMethod.DELETE)

    /** Deletes [playlist] from the server. Its items stay in their libraries. */
    suspend fun deletePlaylist(server: VerifiedServer, playlist: Playlist): PlexResult<Unit> =
        pmsAction(server, "Delete playlist ${playlist.title}", "/playlists/${encode(playlist.ratingKey)}", HttpMethod.DELETE)

    private suspend fun playlistMutation(server: VerifiedServer, operation: String, path: String, method: HttpMethod): PlexResult<Playlist> =
        pms(server, operation, path, PlaylistsBody.serializer(), method).flatMap { body ->
            body.metadata.firstNotNullOfOrNull { it.toPlaylist() }?.let { PlexResult.ok(it) } ?: PlexResult.err(
                PlexError.Decode(
                    operation,
                    server.uri,
                    "no playlist in the answer",
                    "${server.name} saved the playlist but did not send it back. Reopen the playlist to see the change.",
                ),
            )
        }

    /** Global search; each non-empty hub is one result type (movies, shows, episodes, artists, photos...). Plex leaves collections out unless asked for them. */
    suspend fun search(server: VerifiedServer, query: String): PlexResult<List<Hub>> =
        pms(server, "Search ${server.name}", "/hubs/search?query=${encode(query)}&limit=$SEARCH_LIMIT&includeCollections=1", HubsBody.serializer(), keeps = false)
            .map { body -> body.hubs.filter { it.items.isNotEmpty() || it.people.isNotEmpty() } }

    /**
     * Reports the playhead to PMS so resume points, Continue Watching and "Now Playing" stay current.
     * PMS answers HTTP 400 to a zero duration, so only a positive [durationMs] is sent.
     */
    suspend fun timeline(server: VerifiedServer, ratingKey: String, state: TimelineState, timeMs: Long, durationMs: Long?): PlexResult<Unit> {
        val key = encode("/library/metadata/$ratingKey")
        val duration = durationMs?.takeIf { it > 0 }?.let { "&duration=$it" } ?: ""
        return pmsAction(
            server,
            "Report playback progress for $ratingKey",
            "/:/timeline?ratingKey=${encode(ratingKey)}&key=$key&state=${state.wire}&time=${maxOf(0, timeMs)}$duration",
        )
    }

    /**
     * Tells Plex how a tuned channel is doing. [TimelineState.Stopped] frees its tuner, which Plex
     * otherwise holds for minutes after the last viewer is gone.
     */
    suspend fun timeline(server: VerifiedServer, session: TunedSession, state: TimelineState, timeMs: Long, durationMs: Long): PlexResult<Unit> {
        val operation = "Report Live TV playback"
        val path = "/:/timeline?ratingKey=${encode(session.ratingKey)}&key=${encode(session.key)}&state=${state.wire}&time=${maxOf(0, timeMs)}&duration=${maxOf(1, durationMs)}"
        return asked(operation, server) { target, _ ->
            resolveUrl(operation, target.uri, path).flatMap { url ->
                http.empty(operation, url, token = target.accessToken, method = HttpMethod.GET, headers = mapOf(SESSION_HEADER to session.id), server = server.name)
            }
        }
    }

    /** Marks an item (or every leaf of a show/season) as watched. */
    suspend fun scrobble(server: VerifiedServer, ratingKey: String): PlexResult<Unit> =
        pmsAction(server, "Mark $ratingKey as watched", "/:/scrobble?identifier=$LIBRARY_IDENTIFIER&key=${encode(ratingKey)}")

    /** Marks an item (or every leaf of a show/season) as unwatched. */
    suspend fun unscrobble(server: VerifiedServer, ratingKey: String): PlexResult<Unit> =
        pmsAction(server, "Mark $ratingKey as unwatched", "/:/unscrobble?identifier=$LIBRARY_IDENTIFIER&key=${encode(ratingKey)}")

    suspend fun children(server: VerifiedServer, ratingKey: String): PlexResult<List<MediaItem>> =
        pms(server, "List children of $ratingKey", "/library/metadata/${encode(ratingKey)}/children", MetadataBody.serializer()).map { it.metadata }

    /** Every song of an artist, album after album, or every episode of a show. */
    suspend fun leaves(server: VerifiedServer, ratingKey: String): PlexResult<List<MediaItem>> =
        pms(server, "List everything in $ratingKey", "/library/metadata/${encode(ratingKey)}/allLeaves", MetadataBody.serializer()).map { it.metadata }

    /** Everything of [type] in a library with [person] in it, newest first. */
    suspend fun withPerson(server: VerifiedServer, sectionKey: String, type: Int, person: String): PlexResult<List<MediaItem>> =
        pms(
            server,
            "List what person $person is in",
            "/library/sections/${encode(sectionKey)}/all?type=$type&actor=${encode(person)}&sort=originallyAvailableAt:desc",
            MetadataBody.serializer(),
        ).map { it.metadata }

    /** One item by metadata key, for example the one a Watch Together room points at. */
    suspend fun item(server: VerifiedServer, key: String): PlexResult<MediaItem> =
        pms(server, "Load $key", key, OneItemBody.serializer()).flatMap { body ->
            val first = body.metadata.firstOrNull()
            if (first == null) {
                PlexResult.err(PlexError.ItemNotFound(key, "${server.name} no longer has this. It may have been moved or removed. Pick something else to watch."))
            } else {
                PlexResult.ok(first)
            }
        }

    /** Every section Multiplex knows how to present. Their items stay on the server until something asks for them. */
    suspend fun libraries(server: VerifiedServer): PlexResult<List<Library>> = sections(server).map { sections ->
        sections.mapNotNull { section -> MediaKind.fromSectionType(section.type)?.let { Library(it, section, emptyList()) } }
    }

    /**
     * [libraries] holding the movies and shows that carry one of [guids], looked up by guid rather
     * than by listing whole libraries.
     */
    suspend fun withTitles(server: VerifiedServer, libraries: List<Library>, guids: Set<String>): PlexResult<List<Library>> {
        val loaded = coroutineScope {
            libraries.map { library ->
                async {
                    if (library.kind != MediaKind.Movies && library.kind != MediaKind.Tv) return@async PlexResult.ok(library)
                    titles(server, library.section, guids).map { library.copy(items = it) }
                }
            }.awaitAll()
        }
        return loaded.filterIsInstance<PlexResult.Err>().firstOrNull() ?: PlexResult.ok(loaded.mapNotNull { it.valueOrNull() })
    }

    private suspend fun titles(server: VerifiedServer, section: Section, guids: Set<String>): PlexResult<List<MediaItem>> {
        val found = mutableListOf<MediaItem>()
        for (batch in guids.chunked(GUIDS_PER_REQUEST)) {
            // Plex reads a comma as "or".
            val path = "/library/sections/${encode(section.key)}/all?guid=${encode(batch.joinToString(","))}"
            when (val answer = pms(server, "Find Watchlist titles in ${section.title}", path, MetadataBody.serializer())) {
                is PlexResult.Err -> return answer
                // Matched again here: a server that ignores the filter answers with the whole section.
                is PlexResult.Ok -> found += answer.value.metadata.filter { it.guid in batch }
            }
        }
        return PlexResult.ok(found)
    }

    suspend fun dvrs(server: VerifiedServer): PlexResult<List<Dvr>> =
        pms(server, "List DVRs", "/livetv/dvrs", DvrBody.serializer()).map { it.dvrs }

    /** Live TV channels through the DVR lineup, using Plex's `/livetv/epg/channels` endpoint. */
    suspend fun channels(server: VerifiedServer, dvr: Dvr): PlexResult<List<Channel>> =
        pms(server, "List channels for DVR ${dvr.key}", "/livetv/epg/channels?lineup=${encode(dvr.lineup)}", ChannelBody.serializer())
            .map { body -> body.channels.mapNotNull { it.toChannel() } }

    /**
     * Tunes [channelIdentifier] on [dvr] (`POST /livetv/dvrs/{dvr}/channels/{channel}/tune`) and
     * returns the live session PMS started, to be planned like any HLS part under the name [id].
     */
    suspend fun tune(server: VerifiedServer, dvr: Dvr, channelIdentifier: String, id: String): PlexResult<MediaItem> {
        val operation = "Tune channel $channelIdentifier on DVR ${dvr.key}"
        if (channelIdentifier.isBlank() || channelIdentifier in setOf(".", "..")) {
            return PlexResult.err(PlexError.ItemNotFound(channelIdentifier, "The guide does not say which channel this is on. Pick another program."))
        }
        val path = "/livetv/dvrs/${encode(dvr.key)}/channels/${encode(channelIdentifier)}/tune"
        suspend fun ask() = pms(server, operation, path, TuneBody.serializer(), HttpMethod.POST, TUNE_TIMEOUT_MS, mapOf(SESSION_HEADER to id))
        val first = ask()
        // A disk waking up can outlast one request. Plex hands the same device the same session, so
        // asking again takes no second tuner.
        return (if (first is PlexResult.Err && isTransient(first.error)) ask() else first)
            .flatMap { body ->
                body.session?.let { PlexResult.ok(it) } ?: PlexResult.err(
                    PlexError.ItemNotFound(
                        channelIdentifier,
                        "This channel could not be tuned. ${server.name} said: ${body.message ?: "nothing about why."} Check the DVR in Plex settings, then try again.",
                    ),
                )
            }
    }

    /**
     * EPG airings overlapping [beginsAtMs, endsAtMs], using Plex range operators
     * (`beginsAt<=end` and `endsAt>=start`) so programs already on air are included.
     * Asks for movies and episodes (`type=1,4`): `type=1` alone leaves every TV channel blank. When the
     * grid is empty or missing (HTTP 404), falls back to the provider's `/hubs/onnow/all` hub.
     */
    suspend fun guide(server: VerifiedServer, dvr: Dvr, beginsAtMs: Long, endsAtMs: Long): PlexResult<List<EpgAiring>> {
        val provider = epgPath(dvr.epgIdentifier ?: return PlexResult.ok(emptyList()))
        val operation = "Load guide for DVR ${dvr.key}"
        val grid = pms(
            server,
            operation,
            "$provider/grid?type=1,4&beginsAt<=${endsAtMs / 1_000}&endsAt>=${beginsAtMs / 1_000}",
            MetadataBody.serializer(),
            keeps = false,
        ).map { EpgAiring.fromGrid(it.metadata) }
        val missing = grid is PlexResult.Err && (grid.error as? PlexError.Http)?.status == HTTP_NOT_FOUND
        if (!missing && grid.valueOrNull()?.isEmpty() != true) return grid
        return pms(server, "Load on-now hub for DVR ${dvr.key}", "$provider/hubs/onnow/all", HubsBody.serializer(), keeps = false)
            .map { body -> EpgAiring.fromOnNow(body.hubs.flatMap { it.items } + body.metadata, beginsAtMs, endsAtMs).distinct() }
    }

    /**
     * Ends a universal-transcoder session so PMS frees the transcoder right away instead of
     * waiting for its idle timeout. Called when playback stops or a new session replaces it.
     */
    suspend fun stopTranscode(server: VerifiedServer, sessionId: String): PlexResult<Unit> =
        pmsAction(server, "Stop transcode session $sessionId", "/video/:/transcode/universal/stop?session=${encode(sessionId)}")

    /**
     * Stores the part's audio and subtitle choice on the server, where the universal transcoder
     * reads it. Subtitles off is sent as `subtitleStreamID=0`; a null audio stream is left as is.
     */
    suspend fun selectStreams(server: VerifiedServer, partId: Long, selection: StreamSelection): PlexResult<Unit> {
        val operation = "Select streams for part $partId on ${server.name}"
        val query = buildList {
            selection.audioStreamId?.let { add("audioStreamID=$it") }
            add("subtitleStreamID=${selection.subtitleStreamId ?: 0}")
            add("allParts=1")
        }.joinToString("&")
        return pmsAction(server, operation, "/library/parts/$partId?$query", HttpMethod.PUT)
    }

    companion object {
        private const val LIBRARY_IDENTIFIER = "com.plexapp.plugins.library"
        private const val SEARCH_LIMIT = 20
        private const val SECTION_HUB_COUNT = 12
        private const val HTTP_NOT_FOUND = 404

        /** Keeps a lookup's URL near 3 KB, well under what servers accept. */
        private const val GUIDS_PER_REQUEST = 50

        /** PMS answers a tune once the tuner delivers, which can take well over ten seconds. */
        private const val TUNE_TIMEOUT_MS = 30_000L
        private const val SESSION_HEADER = "X-Plex-Session-Identifier"
        private const val HTTP_SERVER_ERROR = 500

        /** The same request may succeed a moment later. */
        private fun isTransient(error: PlexError): Boolean = error is PlexError.Network || error is PlexError.Http && error.status >= HTTP_SERVER_ERROR

        /** A playable leaf only; Plex playlists hold movies, episodes, tracks and photos, never their containers. */
        private fun playlistTypeOf(item: MediaItem): PlaylistType? = PlaylistType.forItem(item)

        /** `server://<machine>/com.plexapp.plugins.library/library/metadata/<ratingKey>`, as PMS names playlist entries. */
        private fun itemUri(server: VerifiedServer, item: MediaItem): String =
            SourceUri(server.machineIdentifier, "/library/metadata/${item.ratingKey}").toString()

        private fun notPlaylistable(item: MediaItem, playlist: Playlist? = null): PlexResult<Nothing> = PlexResult.err(
            PlexError.NotPlaylistable(
                item.ratingKey,
                if (playlist == null) {
                    "\"${item.title}\" cannot go in a playlist. Nothing was created; pick a movie, episode, track or photo."
                } else {
                    "\"${item.title}\" cannot go in the ${playlist.type.wire} playlist ${playlist.title}. It is unchanged; pick a ${playlist.type.wire} playlist."
                },
            ),
        )

        private fun encode(value: String): String = URLEncoder.encode(value, "UTF-8").replace("+", "%20")

        /**
         * `/{epgIdentifier}` with every segment percent-encoded except `:`. PMS provider ids such as
         * `tv.plex.providers.epg.xmltv:73` only route with a literal colon, never `%3A`; dot
         * segments are dropped so an identifier can never climb out of the provider path.
         */
        private fun epgPath(identifier: String): String =
            identifier.split('/').filter { it.isNotEmpty() && it != "." && it != ".." }
                .joinToString("/", prefix = "/") { encode(it).replace("%3A", ":") }

        /** Authenticated `?download=1` URL of the item's first media part, on the verified origin. */
        fun downloadUrl(server: VerifiedServer, item: MediaItem): PlexResult<String> {
            val part = item.firstPart ?: return PlexResult.err(
                PlexError.PlaybackUnsupported(item.ratingKey, "\"${item.title}\" has no media file to download. Nothing was saved; pick a movie, episode or track."),
            )
            return resolveUrl("Download ${item.title}", server.uri, part.key).map { url ->
                url.newBuilder().setQueryParameter("download", "1").setQueryParameter("X-Plex-Token", server.accessToken).build().toString()
            }
        }

        /** Title art scaled to fit, as PNG: the default JPEG would fill its clear background. */
        fun titleArtUrl(server: VerifiedServer, path: String, width: Float, height: Float): String? =
            server.uri.toHttpUrlOrNull()?.newBuilder()
                ?.encodedPath("/photo/:/transcode")
                ?.addQueryParameter("width", width.roundToInt().toString())
                ?.addQueryParameter("height", height.roundToInt().toString())
                ?.addQueryParameter("format", "png")
                ?.addQueryParameter("url", path)
                ?.addQueryParameter("X-Plex-Token", server.accessToken)
                ?.fragment(server.machineIdentifier)
                ?.build()
                ?.toString()

        /** Server-side image transcode for posters, stills, album art and photos. See [PictureAddress] for how one is found again. */
        fun imageUrl(server: VerifiedServer, path: String, width: Float, height: Float): String? = pictureUrl(server, path, width, height, isBlurred = false)

        /**
         * The picture behind a page. The mosaic Plex makes of the posters in a playlist, or in a library or a
         * collection without a picture, comes blurred: sharp, its details fight with the words over it.
         */
        fun backdropUrl(server: VerifiedServer, path: String, width: Float, height: Float): String? = pictureUrl(server, path, width, height, isBlurred = "/composite/" in path)

        private fun pictureUrl(server: VerifiedServer, path: String, width: Float, height: Float, isBlurred: Boolean): String? =
            server.uri.toHttpUrlOrNull()?.newBuilder()
                ?.encodedPath("/photo/:/transcode")
                ?.addQueryParameter("width", width.roundToInt().toString())
                ?.addQueryParameter("height", height.roundToInt().toString())
                ?.addQueryParameter("minSize", "1")
                ?.addQueryParameter("upscale", "1")
                ?.apply { if (isBlurred) addQueryParameter("blur", "100") }
                ?.addQueryParameter("url", path)
                ?.addQueryParameter("X-Plex-Token", server.accessToken)
                ?.fragment(server.machineIdentifier)
                ?.build()
                ?.toString()
    }
}
