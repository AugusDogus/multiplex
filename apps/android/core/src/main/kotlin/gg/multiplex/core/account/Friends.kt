package gg.multiplex.core.account

import gg.multiplex.core.auth.Session
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.LenientLong
import gg.multiplex.core.net.Listing
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.serialization.Serializable
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import org.w3c.dom.Element
import org.xml.sax.InputSource
import org.xml.sax.SAXException
import java.io.IOException
import java.io.StringReader
import javax.xml.parsers.DocumentBuilderFactory
import javax.xml.parsers.ParserConfigurationException

/**
 * A Plex friend from `GET /api/users` or community `allFriendsV2`, invitable to Watch Together
 * rooms by [id]. [guest] marks the Plex Home Guest profile, which is never invitable.
 */
data class Friend(val id: Long, val title: String, val username: String?, val thumb: String?, val guest: Boolean = false) {
    /** What the UI shows; a raw numeric id is never the label. */
    val displayName: String get() = title.ifBlank { username?.takeIf(String::isNotBlank) ?: "Plex friend" }
}

/** Parses the plex.tv `<MediaContainer><User id=".." title=".." username=".." thumb=".."/>` friends list. */
object FriendsXml {
    private const val OPERATION = "Read Plex friends"
    private val TRUE = setOf("1", "true")

    /**
     * DOCTYPEs and external entities are refused where the parser supports the switches (the JVM);
     * Android's DOM parser rejects those feature names but never resolves external entities.
     */
    private val HARDENING = mapOf(
        "http://apache.org/xml/features/disallow-doctype-decl" to true,
        "http://xml.org/sax/features/external-general-entities" to false,
        "http://xml.org/sax/features/external-parameter-entities" to false,
    )

    private fun factory(): DocumentBuilderFactory = DocumentBuilderFactory.newInstance().apply {
        isNamespaceAware = false
        isExpandEntityReferences = false
        HARDENING.forEach { (feature, enabled) ->
            try {
                setFeature(feature, enabled)
            } catch (_: ParserConfigurationException) {
                // Unsupported switch on this platform's parser; see the HARDENING note above.
            }
        }
    }

    fun parse(xml: String, source: String): PlexResult<List<Friend>> {
        val document = try {
            factory().newDocumentBuilder().parse(InputSource(StringReader(xml)))
        } catch (e: SAXException) {
            return malformed(source, e.message)
        } catch (e: IOException) {
            return malformed(source, e.message)
        } catch (e: ParserConfigurationException) {
            return malformed(source, e.message)
        }
        val root = document.documentElement ?: return malformed(source, "empty document")
        if (root.tagName != "MediaContainer") return malformed(source, "a <${root.tagName}> instead of a list")
        val users = root.childNodes.let { nodes -> (0 until nodes.length).map(nodes::item) }
            .filterIsInstance<Element>()
            .filter { it.tagName == "User" }
            .mapNotNull { user ->
                val id = user.getAttribute("id").toLongOrNull() ?: return@mapNotNull null
                Friend(
                    id = id,
                    title = user.getAttribute("title"),
                    username = user.getAttribute("username").ifBlank { null },
                    thumb = user.getAttribute("thumb").ifBlank { null },
                    guest = user.getAttribute("guest") in TRUE,
                )
            }
        return PlexResult.ok(users)
    }

    private fun malformed(source: String, why: String?): PlexResult<Nothing> = PlexResult.err(
        PlexError.Decode(
            OPERATION,
            source,
            why ?: "malformed XML",
            "Plex sent a friends list Multiplex could not read. Rooms still work without invites. Try again later.",
        ),
    )
}

@Serializable
private data class GraphqlRequest(val query: String, val operationName: String)

@Serializable
private data class CommunityUser(
    @Serializable(with = LenientLong::class) val idRaw: Long? = null,
    val username: String? = null,
    val displayName: String? = null,
    val avatar: String? = null,
)

@Serializable
private data class CommunityFriend(val user: CommunityUser)

@Serializable
private data class CommunityData(@Listing val allFriendsV2: List<CommunityFriend> = emptyList())

@Serializable
private data class GraphqlError(val message: String)

@Serializable
private data class CommunityResponse(val data: CommunityData? = null, val errors: List<GraphqlError> = emptyList())

/** Merges the two friends sources Plex keeps: shared users (`/api/users`) and community friends (`allFriendsV2`). */
object FriendsMerge {
    /**
     * One entry per numeric user id, community fields winning where they are set. Anyone either
     * source marks as the Plex Home Guest is dropped, from both sources.
     */
    fun merge(shared: List<Friend>, community: List<Friend>): List<Friend> {
        val guests = (shared + community).filter { it.guest }.map { it.id }.toSet()
        val byId = LinkedHashMap<Long, Friend>()
        shared.forEach { byId[it.id] = it }
        community.forEach { friend ->
            val known = byId[friend.id]
            byId[friend.id] = if (known == null) {
                friend
            } else {
                Friend(
                    id = friend.id,
                    title = friend.title.ifBlank { known.title },
                    username = friend.username ?: known.username,
                    thumb = friend.thumb ?: known.thumb,
                    guest = friend.guest || known.guest,
                )
            }
        }
        return byId.values.filter { it.id !in guests }.sortedBy { it.displayName.lowercase() }
    }

    /** Either source alone is enough; only when both fail is the shared-users failure returned. */
    fun combine(shared: PlexResult<List<Friend>>, community: PlexResult<List<Friend>>): PlexResult<List<Friend>> = when {
        shared is PlexResult.Ok && community is PlexResult.Ok -> PlexResult.ok(merge(shared.value, community.value))
        shared is PlexResult.Ok -> PlexResult.ok(merge(shared.value, emptyList()))
        community is PlexResult.Ok -> PlexResult.ok(merge(emptyList(), community.value))
        else -> shared
    }
}

/** Client-direct friends list for Watch Together invites. */
class FriendsClient(private val context: PlexContext, private val http: PlexHttp) {
    /** Shared users and community friends, fetched together and merged; one failing source falls back to the other. */
    suspend fun friends(session: Session): PlexResult<List<Friend>> = coroutineScope {
        val shared = async { sharedUsers(session) }
        val community = async { communityFriends(session) }
        FriendsMerge.combine(shared.await(), community.await())
    }

    suspend fun sharedUsers(session: Session): PlexResult<List<Friend>> =
        resolveUrl("List Plex friends", context.endpoints.plexTv, "/api/users").flatMap { url ->
            http.xml("List Plex friends", url, token = session.token).flatMap { body -> FriendsXml.parse(body, PlexHttp.redact(url)) }
        }

    suspend fun communityFriends(session: Session): PlexResult<List<Friend>> {
        val operation = "List Plex community friends"
        val endpoint = context.endpoints.communityApi
        val url = endpoint.toHttpUrlOrNull() ?: return PlexResult.err(
            PlexError.Network(operation, endpoint, "not a valid address", "Your friends list could not be loaded. Rooms still work without invites."),
        )
        val body = PlexJson.encodeToString(GraphqlRequest.serializer(), GraphqlRequest(ALL_FRIENDS_QUERY, ALL_FRIENDS_OPERATION))
        return http.json(operation, url, CommunityResponse.serializer(), token = session.token, method = HttpMethod.POST, body = body, headers = PRODUCT)
            .flatMap { response ->
                val data = response.data
                if (response.errors.isNotEmpty() || data == null) {
                    val why = response.errors.joinToString("; ") { it.message }.ifBlank { "no data" }
                    PlexResult.err(
                        PlexError.Decode(operation, PlexHttp.redact(url), why, "Plex would not send your friends list. Rooms still work without invites. Try again later."),
                    )
                } else {
                    PlexResult.ok(data)
                }
            }
            .map { data ->
                data.allFriendsV2.mapNotNull { (user) ->
                    val id = user.idRaw ?: return@mapNotNull null
                    Friend(
                        id = id,
                        title = user.displayName?.takeIf(String::isNotBlank) ?: user.username.orEmpty(),
                        username = user.username?.takeIf(String::isNotBlank),
                        thumb = user.avatar?.takeIf(String::isNotBlank),
                    )
                }
            }
    }

    private companion object {
        const val ALL_FRIENDS_OPERATION = "GetAllFriends"
        const val ALL_FRIENDS_QUERY =
            "query GetAllFriends { allFriendsV2 { user { avatar displayName id username idRaw } createdAt } }"

        /** community.plex.tv answers the friends query for Plex Web, as Plex's own apps send it. */
        val PRODUCT = mapOf("X-Plex-Product" to "Plex Web")
    }
}
