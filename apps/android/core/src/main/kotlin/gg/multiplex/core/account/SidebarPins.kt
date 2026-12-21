package gg.multiplex.core.account

import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.serialization.SerializationException
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import java.util.UUID

/**
 * One entry of Plex's synced sidebar, `experience.sidebarSettings.pinnedSources`. [raw] is the
 * entry exactly as Plex stored it, so keys Multiplex does not model survive a write.
 */
data class PinnedSource(
    val identity: Identity,
    val key: String?,
    val sourceType: String?,
    val title: String?,
    val serverFriendlyName: String?,
    val isFullOwnedServer: Boolean?,
    val raw: JsonObject,
) {
    /** How Plex tells pins apart: the server, the provider on it, and the directory in that provider. */
    data class Identity(val machineIdentifier: String, val providerIdentifier: String, val directoryID: String)

    companion object {
        /** The provider of a Plex Media Server's own library sections. */
        const val LIBRARY_PROVIDER = "com.plexapp.plugins.library"

        /** The pin Plex Web writes for a library [section] on [server], in the shape verified on `clients.plex.tv`. */
        fun of(server: VerifiedServer, section: Section): PinnedSource {
            val identity = Identity(server.machineIdentifier, LIBRARY_PROVIDER, section.key)
            val sourceType = sourceType(section.type)
            val key = "source--$sourceType--${identity.machineIdentifier}--${identity.providerIdentifier}--${identity.directoryID}"
            val raw = buildJsonObject {
                put("key", key)
                put("sourceType", sourceType)
                put("machineIdentifier", identity.machineIdentifier)
                put("providerIdentifier", identity.providerIdentifier)
                put("directoryID", identity.directoryID)
                put("title", section.title)
                put("serverFriendlyName", server.name)
                put("isFullOwnedServer", server.owned)
            }
            return PinnedSource(identity, key, sourceType, section.title, server.name, server.owned, raw)
        }

        /** Plex Web's `sourceType` for a library section `type`; types it does not rename pass through. */
        private fun sourceType(sectionType: String): String = when (sectionType) {
            "movie" -> "movies"
            "show" -> "tv"
            "artist" -> "music"
            else -> sectionType
        }

        /** Reads one stored entry; null when it lacks the identity tuple (it is still kept on write). */
        fun parse(element: JsonElement): PinnedSource? {
            val raw = element as? JsonObject ?: return null
            val identity = Identity(
                raw.text("machineIdentifier") ?: return null,
                raw.text("providerIdentifier") ?: return null,
                raw.text("directoryID") ?: return null,
            )
            return PinnedSource(
                identity,
                key = raw.text("key"),
                sourceType = raw.text("sourceType"),
                title = raw.text("title"),
                serverFriendlyName = raw.text("serverFriendlyName"),
                isFullOwnedServer = (raw["isFullOwnedServer"] as? JsonPrimitive)?.booleanOrNull,
                raw = raw,
            )
        }

        /** A string or number primitive's text; Plex has sent `directoryID` as both. */
        private fun JsonObject.text(name: String): String? =
            (get(name) as? JsonPrimitive)?.takeUnless { it is JsonNull }?.content?.takeIf { it.isNotEmpty() }
    }
}

/**
 * The account's `experience` setting and the sidebar pins in it, in Plex's pin order. Edits
 * return a new value that keeps every other key of `experience` and `sidebarSettings`
 * (`homeSettings`, `recentSearches`, ...) and every stored entry Multiplex cannot read.
 */
@ConsistentCopyVisibility
data class SidebarPins private constructor(val experience: JsonObject) {
    private val sidebar: JsonObject = experience[SIDEBAR] as? JsonObject ?: JsonObject(emptyMap())
    private val entries: List<JsonElement> = sidebar[PINNED] as? JsonArray ?: emptyList()

    /** Readable pins, in the order Plex shows them. */
    val pinned: List<PinnedSource> = entries.mapNotNull(PinnedSource::parse)

    fun isPinned(identity: PinnedSource.Identity): Boolean = pinned.any { it.identity == identity }

    /** Position of [identity] among [pinned], or null when it is not pinned. */
    fun indexOf(identity: PinnedSource.Identity): Int? = pinned.indexOfFirst { it.identity == identity }.takeIf { it >= 0 }

    /** Appends [source] when it is not pinned yet; otherwise unchanged. */
    fun pin(source: PinnedSource): SidebarPins = if (isPinned(source.identity)) this else withEntries(entries + source.raw)

    /** Removes every entry with [identity]; unreadable entries are kept. */
    fun unpin(identity: PinnedSource.Identity): SidebarPins =
        withEntries(entries.filterNot { PinnedSource.parse(it)?.identity == identity })

    fun setPinned(source: PinnedSource, pinned: Boolean): SidebarPins = if (pinned) pin(source) else unpin(source.identity)

    private fun withEntries(next: List<JsonElement>): SidebarPins {
        val hasCompletedSetup = sidebar[SETUP] ?: JsonPrimitive(true)
        val nextSidebar = JsonObject(sidebar + mapOf(SETUP to hasCompletedSetup, PINNED to JsonArray(next)))
        return SidebarPins(JsonObject(experience + (SIDEBAR to nextSidebar)))
    }

    companion object {
        private const val SIDEBAR = "sidebarSettings"
        private const val PINNED = "pinnedSources"
        private const val SETUP = "hasCompletedSetup"

        val Empty = SidebarPins(JsonObject(emptyMap()))

        /**
         * [experience] as pins, or null when `sidebarSettings` is not an object or its
         * `pinnedSources` is not an array: writing pins over such a value would erase it.
         */
        fun parse(experience: JsonObject): SidebarPins? {
            val sidebar = experience[SIDEBAR] ?: return SidebarPins(experience)
            if (sidebar !is JsonObject) return null
            val pinned = sidebar[PINNED]
            return if (pinned == null || pinned is JsonArray) SidebarPins(experience) else null
        }
    }
}

/**
 * Plex's synced sidebar pins on `clients.plex.tv` (the emulator origin locally): read them from
 * `GET /api/v2/user` and write them back through `POST /api/v2/user/settings?sharedSettings=1`,
 * exactly as Plex Web does, so pins made here show up in every Plex app and vice versa.
 */
class PlexSidebarPinsClient(private val context: PlexContext, private val http: PlexHttp) {
    private val sessionIdentifier = UUID.randomUUID().toString()

    suspend fun read(session: Session): PlexResult<SidebarPins> {
        val operation = "Load pinned libraries"
        return resolveUrl(operation, context.endpoints.clients, USER_PATH).flatMap { url ->
            http.json(operation, url, JsonObject.serializer(), token = session.token, headers = PRODUCT).map { url to it }
        }.flatMap { (url, body) -> experience(operation, PlexHttp.redact(url), body) }
    }

    /**
     * Pins or unpins [source] on top of the latest stored settings, so pins made elsewhere since
     * the last read are kept. Returns the pins as saved.
     */
    suspend fun setPinned(session: Session, source: PinnedSource, pinned: Boolean): PlexResult<SidebarPins> =
        read(session).flatMap { latest -> save(session, latest.setPinned(source, pinned), source, pinned) }

    private suspend fun save(session: Session, pins: SidebarPins, source: PinnedSource, pinned: Boolean): PlexResult<SidebarPins> {
        val name = source.title ?: source.identity.directoryID
        val operation = if (pinned) "Pin $name" else "Unpin $name"
        val settings = buildJsonArray {
            add(
                buildJsonObject {
                    put("id", EXPERIENCE)
                    put("type", JSON_TYPE)
                    put("value", pins.experience.toString())
                    put("hidden", true)
                },
            )
        }
        val body = buildJsonObject { put("value", settings.toString()) }.toString()
        return resolveUrl(operation, context.endpoints.clients, SETTINGS_PATH).flatMap { url ->
            http.empty(
                operation,
                url,
                token = session.token,
                method = HttpMethod.POST,
                body = body,
                headers = PRODUCT + ("X-Plex-Session-Identifier" to sessionIdentifier),
            )
        }.map { pins }
    }

    /**
     * The pins in a `/api/v2/user` body. Only an account with no `experience` setting at all has no
     * pins; any `experience` Multiplex cannot read exactly is an error, because the next pin would
     * write over it.
     */
    private fun experience(operation: String, url: String, body: JsonObject): PlexResult<SidebarPins> {
        val settings = body[SETTINGS] as? JsonArray ?: return unreadable(operation, url, "plex.tv returned the account without its settings list")
        if (settings.any { it !is JsonObject }) return unreadable(operation, url, "plex.tv returned a settings list with an entry that is not an object")
        val matches = settings.filterIsInstance<JsonObject>().filter { it.string("id") == EXPERIENCE }
        if (matches.size > 1) return unreadable(operation, url, "plex.tv returned duplicate experience settings")
        val setting = matches.firstOrNull()
            ?: return PlexResult.ok(SidebarPins.Empty)
        if (setting.string("type") != JSON_TYPE) return unreadable(operation, url, "the account's Plex experience setting is not stored as JSON")
        val text = setting.string("value") ?: return unreadable(operation, url, "the account's Plex experience setting has no text value")
        val parsed = try {
            PlexJson.parseToJsonElement(text)
        } catch (_: SerializationException) {
            null
        }
        if (parsed !is JsonObject) return unreadable(operation, url, "the account's Plex experience setting is not a JSON object")
        return SidebarPins.parse(parsed)?.let { PlexResult.ok(it) }
            ?: unreadable(operation, url, "the account's Plex sidebar settings or pinned libraries have an unexpected shape")
    }

    private fun unreadable(operation: String, url: String, why: String): PlexResult<Nothing> = PlexResult.err(
        PlexError.Decode(
            operation,
            url,
            "$operation failed: $why, so pins were not read and nothing was changed. Pin or unpin a library in Plex Web to repair it, then retry.",
        ),
    )

    /** A string primitive member; numbers, booleans and null are not strings here. */
    private fun JsonObject.string(name: String): String? = (get(name) as? JsonPrimitive)?.takeIf { it.isString }?.content

    private companion object {
        const val USER_PATH = "/api/v2/user?includeSubscriptions=1&includeProviders=1&includeSettings=1&includeSharedSettings=1"
        const val SETTINGS_PATH = "/api/v2/user/settings?sharedSettings=1"
        const val SETTINGS = "settings"
        const val EXPERIENCE = "experience"
        const val JSON_TYPE = "json"

        /** Plex only returns and accepts the shared `experience` setting for Plex Web. */
        val PRODUCT = mapOf("X-Plex-Product" to "Plex Web")
    }
}
