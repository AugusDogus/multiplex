package gg.multiplex.core.syncplay

import gg.multiplex.core.net.PlexJson
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.SerializationException
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonObject
import java.net.URI
import java.net.URISyntaxException
import kotlin.math.roundToLong

/** SyncPlay protocol version spoken by `together.plex.tv` / `syncplay.plex.tv`. Positions are seconds on the wire. */
const val SYNCPLAY_PROTOCOL_VERSION = "1.6.4"

/**
 * Which SyncPlay peer a session talks to. Live Plex SyncPlay speaks standard SyncPlay only
 * (`Hello`, `List`, `Set`, `State`) and answers anything else with "Unknown command"; JSON
 * `Ping`/`Pong` and `State.commandId` are `@multiplex/emulate` extensions.
 */
enum class SyncPlayWire {
    Live,
    Emulator,
    ;

    companion object {
        /** `plex.tv`, `*.plex.tv` and `*.syncplay.plex.services` are live Plex; an unparseable URL is treated as live too. */
        fun of(url: String): SyncPlayWire {
            val host = try {
                URI(url).host?.lowercase()
            } catch (_: URISyntaxException) {
                null
            } ?: return Live
            val live = host == "plex.tv" || host.endsWith(".plex.tv") || host.endsWith(".syncplay.plex.services")
            return if (live) Live else Emulator
        }
    }
}

/** Decoded inbound frame. Unknown or malformed frames become [Malformed] rather than throwing. */
sealed interface InboundFrame {
    data class Hello(val username: String, val room: String) : InboundFrame
    /**
     * [commandId] is a Multiplex/emulator extension; live `syncplay.plex.tv` sends counter-only
     * frames. [serverAck] > 0 means the server applied a peer change we must acknowledge;
     * [clientAck] > 0 acknowledges our own command.
     */
    data class State(
        val commandId: Long?,
        val paused: Boolean,
        val positionMs: Long,
        val doSeek: Boolean,
        val setBy: String?,
        val serverAck: Long = 0,
        val clientAck: Long = 0,
        /** The server's latency probe, echoed back in heartbeat replies. */
        val ping: JsonObject? = null,
    ) : InboundFrame
    data class Presence(val joined: List<String>, val left: List<String>, val ready: Pair<String, Boolean?>?) : InboundFrame
    data class Members(val room: String, val members: Map<String, Boolean?>) : InboundFrame
    data class Ping(val value: JsonElement) : InboundFrame
    data object Pong : InboundFrame
    data class ServerError(val detail: String) : InboundFrame
    data class Malformed(val detail: String) : InboundFrame
}

@Serializable
private data class Envelope(
    @SerialName("Hello") val hello: HelloBody? = null,
    @SerialName("State") val state: StateBody? = null,
    @SerialName("Set") val set: SetBody? = null,
    @SerialName("List") val list: Map<String, Map<String, ListMember>>? = null,
    @SerialName("Ping") val ping: JsonElement? = null,
    @SerialName("Pong") val pong: JsonElement? = null,
    @SerialName("Error") val error: JsonElement? = null,
)

@Serializable private data class RoomName(val name: String)

@Serializable private data class HelloBody(val version: String, val username: String, val room: RoomName)

@Serializable private data class PlayState(val paused: Boolean, val position: Double, val doSeek: Boolean = false, val setBy: String? = null)

@Serializable private data class OnTheFly(val client: Long? = null, val server: Long? = null)

@Serializable
private data class StateBody(val commandId: Long? = null, val playstate: PlayState, val ignoringOnTheFly: OnTheFly? = null, val ping: JsonObject? = null)

@Serializable private data class UserEvent(val joined: Boolean = false, val left: Boolean = false)

@Serializable private data class UserEntry(val event: UserEvent? = null)

@Serializable private data class ReadyBody(val username: String, val isReady: Boolean? = null)

@Serializable private data class SetBody(val user: Map<String, UserEntry>? = null, val ready: ReadyBody? = null)

@Serializable private data class ListMember(val isReady: Boolean? = null)

object Frames {
    fun decode(raw: String): InboundFrame {
        val envelope = try {
            PlexJson.decodeFromString(Envelope.serializer(), raw)
        } catch (e: SerializationException) {
            return InboundFrame.Malformed("Undecodable SyncPlay frame: ${e.message}")
        } catch (e: IllegalArgumentException) {
            return InboundFrame.Malformed("Undecodable SyncPlay frame: ${e.message}")
        }
        envelope.hello?.let { return InboundFrame.Hello(it.username, it.room.name) }
        envelope.state?.let {
            if ((it.commandId ?: 0) < 0 || !it.playstate.position.isFinite()) return InboundFrame.Malformed("State frame has an invalid commandId or position")
            return InboundFrame.State(
                it.commandId,
                it.playstate.paused,
                (it.playstate.position * 1_000).roundToLong(),
                it.playstate.doSeek,
                it.playstate.setBy,
                serverAck = it.ignoringOnTheFly?.server ?: 0,
                clientAck = it.ignoringOnTheFly?.client ?: 0,
                ping = it.ping,
            )
        }
        envelope.set?.let { set ->
            val users = set.user.orEmpty()
            return InboundFrame.Presence(
                joined = users.filterValues { it.event?.joined == true }.keys.sorted(),
                left = users.filterValues { it.event?.left == true }.keys.sorted(),
                ready = set.ready?.let { it.username to it.isReady },
            )
        }
        envelope.list?.let { rooms ->
            val (room, members) = rooms.entries.firstOrNull()?.toPair() ?: return InboundFrame.Members("", emptyMap())
            return InboundFrame.Members(room, members.mapValues { it.value.isReady })
        }
        envelope.ping?.let { return InboundFrame.Ping(it) }
        if (envelope.pong != null) return InboundFrame.Pong
        envelope.error?.let { return InboundFrame.ServerError(it.toString()) }
        return InboundFrame.Malformed("Unrecognised SyncPlay frame")
    }

    fun hello(username: String, room: String): String = buildJsonObject {
        putJsonObject("Hello") {
            put("version", SYNCPLAY_PROTOCOL_VERSION)
            put("username", username)
            putJsonObject("room") { put("name", room) }
        }
    }.toString()

    /**
     * A local claim. [commandId] rides in `ignoringOnTheFly.client`, which is all live Plex reads;
     * only the emulator also gets it as `commandId`. With [server] and [ping] it is the
     * acknowledgement of a server change too, see [serverAck].
     */
    fun state(
        commandId: Long,
        paused: Boolean,
        positionMs: Long,
        doSeek: Boolean,
        nowMs: Long,
        wire: SyncPlayWire,
        server: Long? = null,
        ping: JsonObject? = null,
    ): String = buildJsonObject {
        putJsonObject("State") {
            if (wire == SyncPlayWire.Emulator) put("commandId", commandId)
            putJsonObject("playstate") {
                put("paused", paused)
                put("position", positionMs / 1_000.0)
                put("doSeek", doSeek)
            }
            putJsonObject("ignoringOnTheFly") {
                put("client", commandId)
                server?.let { put("server", it) }
            }
            putJsonObject("ping") {
                ping?.forEach { (key, value) -> put(key, value) }
                put("clientLatencyCalculation", nowMs / 1_000.0)
            }
        }
    }.toString()

    fun ready(isReady: Boolean): String = buildJsonObject {
        putJsonObject("Set") { putJsonObject("ready") { put("isReady", isReady) } }
    }.toString()

    /** Asks for the room roster. Live Plex answers with `List`, so it doubles as the live liveness probe. */
    fun list(): String = buildJsonObject { putJsonObject("List") {} }.toString()

    /**
     * Names what this client plays, as Plex clients do right after `Hello`:
     * `{"Set":{"file":{"name":"{\"ads\":{\"playing\":false},\"uri\":\"server://...\"}"}}}`.
     */
    fun file(sourceUri: String): String {
        val name = buildJsonObject {
            putJsonObject("ads") { put("playing", false) }
            put("uri", sourceUri)
        }.toString()
        return buildJsonObject {
            putJsonObject("Set") { putJsonObject("file") { put("name", name) } }
        }.toString()
    }

    /** Emulator only: live Plex rejects a top-level `Pong`. */
    fun pong(value: JsonElement): String = buildJsonObject { put("Pong", value) }.toString()

    /** Emulator-only liveness probe; the emulator answers with `{"Pong": value}`. Live Plex rejects it. */
    fun ping(value: Long): String = buildJsonObject { put("Ping", value) }.toString()

    /** The idle liveness probe for [wire]: `List` on live Plex, `Ping` on the emulator. Any reply proves the link is alive. */
    fun probe(wire: SyncPlayWire, nowMs: Long): String = when (wire) {
        SyncPlayWire.Live -> list()
        SyncPlayWire.Emulator -> ping(nowMs)
    }

    /**
     * Reply to a counter-only heartbeat or server change: echoes the server counter (0 for a plain
     * tick) and the server's ping plus our latency stamp, as Plex clients do.
     */
    fun serverAck(server: Long, paused: Boolean, positionMs: Long, ping: JsonObject?, nowMs: Long): String = buildJsonObject {
        putJsonObject("State") {
            putJsonObject("playstate") {
                put("paused", paused)
                put("position", positionMs / 1_000.0)
                put("doSeek", false)
            }
            putJsonObject("ignoringOnTheFly") {
                put("client", 0)
                put("server", server)
            }
            putJsonObject("ping") {
                ping?.forEach { (key, value) -> put(key, value) }
                put("clientLatencyCalculation", nowMs / 1_000.0)
            }
        }
    }.toString()
}
