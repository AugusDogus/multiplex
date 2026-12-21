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
import kotlinx.serialization.Serializable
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

        /** The pin Plex Web writes for a library [section] on [server]. */
        fun of(server: VerifiedServer, section: Section): PinnedSource {
            val identity = Identity(server.machineIdentifier, LIBRARY_PROVIDER, section.key)
            val key = "/library/sections/${section.key}/all"
            val raw = buildJsonObject {
                put("key", key)
                put("sourceType", section.type)
                put("machineIdentifier", identity.machineIdentifier)
                put("providerIdentifier", identity.providerIdentifier)
                put("directoryID", identity.directoryID)
                put("title", section.title)
                put("serverFriendlyName", server.name)
                put("isFullOwnedServer", server.owned)
            }
            return PinnedSource(identity, key, section.type, section.title, server.name, server.owned, raw)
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
data class SidebarPins(val experience: JsonObject) {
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
    }
}

@Serializable
private data class UserSetting(val id: String, val type: String? = null, val value: JsonElement? = null)

@Serializable
private data class UserSettingsBody(val settings: List<UserSetting> = emptyList())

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
            http.json(operation, url, UserSettingsBody.serializer(), token = session.token, headers = PRODUCT).map { url to it }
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

    private fun experience(operation: String, url: String, body: UserSettingsBody): PlexResult<SidebarPins> {
        val setting = body.settings.firstOrNull { it.id == EXPERIENCE && it.type == JSON_TYPE }
            ?: return PlexResult.ok(SidebarPins.Empty)
        val text = (setting.value as? JsonPrimitive)?.takeIf { it.isString }?.content
        val parsed = try {
            text?.let { PlexJson.parseToJsonElement(it) }
        } catch (_: SerializationException) {
            null
        }
        return when (parsed) {
            is JsonObject -> PlexResult.ok(SidebarPins(parsed))
            else -> PlexResult.err(
                PlexError.Decode(
                    operation,
                    url,
                    "$operation failed: the account's Plex experience setting is not a JSON object, so pins were not read and nothing was " +
                        "changed. Pin or unpin a library in Plex Web to repair it, then retry.",
                ),
            )
        }
    }

    private companion object {
        const val USER_PATH = "/api/v2/user?includeSubscriptions=1&includeProviders=1&includeSettings=1&includeSharedSettings=1"
        const val SETTINGS_PATH = "/api/v2/user/settings?sharedSettings=1"
        const val EXPERIENCE = "experience"
        const val JSON_TYPE = "json"

        /** Plex only returns and accepts the shared `experience` setting for Plex Web. */
        val PRODUCT = mapOf("X-Plex-Product" to "Plex Web")
    }
}
