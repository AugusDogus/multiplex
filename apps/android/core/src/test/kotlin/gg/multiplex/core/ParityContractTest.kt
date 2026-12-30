package gg.multiplex.core

import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.LivenessConfig
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlaySocketListener
import gg.multiplex.core.syncplay.SyncPlayWire
import gg.multiplex.core.testing.VirtualTime
import gg.multiplex.core.together.TogetherClient
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.int
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.long
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonObject
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * Loads `spec/conformance/parity.contract.json` and holds Android's real formatters, SyncPlay
 * frame builders and Watch Together client to every vector and rule in it.
 */
class ParityContractTest {
    private val contract: JsonObject = run {
        val path = System.getProperty("multiplex.parityContract") ?: error("multiplex.parityContract system property is not set by Gradle")
        Json.parseToJsonElement(File(path).readText()).jsonObject
    }

    private fun JsonObject.obj(key: String) = getValue(key).jsonObject
    private fun JsonObject.str(key: String) = getValue(key).jsonPrimitive.content
    private fun JsonObject.strings(key: String) = getValue(key).jsonArray.map { it.jsonPrimitive.content }
    private fun JsonObject.vectors(key: String) = obj("formatting").getValue(key).jsonArray.map { it.jsonObject }

    private val wire = contract.obj("syncplayWire")
    private val allowedKeys = wire.strings("liveAllowedTopLevelKeys").toSet()
    private val bannedKeys = wire.strings("liveBannedTopLevelKeys").toSet()
    private val bannedStateFields = wire.strings("liveBannedStateFields").toSet()

    // Formatting

    @Test
    fun `every episodeCode vector matches`() {
        val vectors = contract.vectors("episodeCode")
        assertTrue(vectors.isNotEmpty())
        vectors.forEach { v ->
            assertEquals(v.toString(), v.str("expected"), MediaFormat.episodeCode(v.getValue("season").jsonPrimitive.int, v.getValue("episode").jsonPrimitive.int))
        }
    }

    @Test
    fun `every duration vector matches`() {
        val vectors = contract.vectors("duration")
        assertTrue(vectors.isNotEmpty())
        vectors.forEach { v -> assertEquals(v.toString(), v.str("expected"), MediaFormat.duration(v.getValue("durationMs").jsonPrimitive.long)) }
    }

    @Test
    fun `every remainingTime vector matches`() {
        val vectors = contract.vectors("remainingTime")
        assertTrue(vectors.isNotEmpty())
        vectors.forEach { v ->
            val actual = MediaFormat.remainingTime(v.getValue("durationMs").jsonPrimitive.long, v.getValue("viewOffsetMs").jsonPrimitive.long)
            assertEquals(v.toString(), v.str("expected"), actual)
        }
    }

    @Test
    fun `every itemCount vector matches`() {
        val vectors = contract.vectors("itemCount")
        assertTrue(vectors.isNotEmpty())
        vectors.forEach { v -> assertEquals(v.toString(), v.str("expected"), MediaFormat.itemCount(v.getValue("count").jsonPrimitive.int)) }
    }

    // SyncPlay wire

    private class RecordingSocket : SyncPlaySocket {
        val sent = mutableListOf<String>()
        override fun send(text: String): Boolean = sent.add(text)
        override fun close(code: Int, reason: String) = Unit
        override fun cancel() = Unit
    }

    private class Peer(url: String, val sourceUri: String?) {
        val time = VirtualTime(start = 50_000)
        val socket = RecordingSocket()
        lateinit var listener: SyncPlaySocketListener
        val session = SyncPlaySession(
            SyncPlayOptions(url = url, token = null, room = "room-1", username = "augie", sourceUri = sourceUri, liveness = LivenessConfig()),
            transport = { _, l ->
                listener = l
                socket
            },
            clock = time.clock,
            scheduler = time,
        )

        /** Index of the first frame sent after the server's Hello arrived. */
        var afterHello = -1
    }

    /** Every client action a room session can take, plus every inbound frame that makes it reply. */
    private suspend fun exercise(peer: Peer) {
        val connecting = coroutineScope {
            async(start = CoroutineStart.UNDISPATCHED) { peer.session.connect() }.also {
                peer.listener.onOpen()
                peer.afterHello = peer.socket.sent.size
                peer.listener.onMessage("""{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}""")
                peer.listener.onMessage("""{"State":{"playstate":{"paused":true,"position":0.0},"ping":{"latencyCalculation":1}}}""")
            }
        }
        assertEquals(PlexResult.ok(Unit), connecting.await())
        assertEquals(LinkState.Open, peer.session.state.value.link)
        peer.session.setReady(true)
        peer.session.seek(30_000)
        peer.session.setPaused(false, 30_000)
        peer.session.setPaused(true, 45_000)
        peer.listener.onMessage("""{"State":{"playstate":{"paused":false,"position":60.0,"setBy":"sam"},"ignoringOnTheFly":{"server":7}}}""")
        peer.listener.onMessage("""{"List":{"room-1":{"augie":{"isReady":true},"sam":{"isReady":false}}}}""")
        peer.listener.onMessage("""{"Set":{"user":{"sam":{"event":{"joined":true}}}}}""")
        peer.listener.onMessage("""{"Ping":42}""")
        // 15s of silence: the idle liveness probe goes out.
        peer.time.advanceBy(LivenessConfig().idlePingMs)
    }

    private fun parse(frame: String): JsonObject = Json.parseToJsonElement(frame).jsonObject

    private fun JsonElement.containsKeyDeep(key: String): Boolean = when (this) {
        is JsonObject -> containsKey(key) || values.any { it.containsKeyDeep(key) }
        else -> false
    }

    @Test
    fun `live Plex hosts are told apart from emulator hosts`() {
        listOf("wss://syncplay.plex.tv/ws", "wss://pop-atl00.syncplay.plex.services:443/ws", "wss://SP2.SYNCPLAY.PLEX.SERVICES/ws", "::not a url")
            .forEach { assertEquals(it, SyncPlayWire.Live, SyncPlayWire.of(it)) }
        listOf("ws://127.0.0.1:32401/ws", "ws://emulator/ws", "ws://syncplay.plex.services.evil.example/ws", "ws://evilplex.tv/ws")
            .forEach { assertEquals(it, SyncPlayWire.Emulator, SyncPlayWire.of(it)) }
    }

    @Test
    fun `live SyncPlay frames only use allowed top-level keys, never banned keys or State commandId`() = runTest {
        val sourceUri = "server://machine-1/com.plexapp.plugins.library/library/metadata/42"
        listOf("wss://syncplay.plex.tv/ws", "wss://pop-atl00.syncplay.plex.services:443/ws").forEach { url ->
            val peer = Peer(url, sourceUri)
            exercise(peer)
            val frames = peer.socket.sent.map(::parse)
            assertTrue("$url sent nothing", frames.size > 4)
            frames.forEach { frame ->
                assertEquals("$url: one top-level key in $frame", 1, frame.size)
                val key = frame.keys.single()
                assertTrue("$url: $key is not an allowed live key", key in allowedKeys)
                assertTrue("$url: $key is banned on live", key !in bannedKeys)
                frame["State"]?.let { state -> bannedStateFields.forEach { assertTrue("$url: State carries $it: $frame", !state.containsKeyDeep(it)) } }
            }
            // The probe after 15s of silence is List, which live Plex answers.
            assertEquals(buildJsonObject { putJsonObject("List") {} }, frames.last())
        }
    }

    @Test
    fun `live SyncPlay sends every required frame after Hello, with Set file naming the room's source`() = runTest {
        val sourceUri = "server://machine-1/com.plexapp.plugins.library/library/metadata/42"
        val peer = Peer("wss://syncplay.plex.tv/ws", sourceUri)
        exercise(peer)
        val frames = peer.socket.sent.map(::parse)
        assertEquals("Hello", frames.first().keys.single())
        val afterHello = frames.drop(peer.afterHello)
        val labels = afterHello.map { frame ->
            val key = frame.keys.single()
            if (key == "Set" && frame.obj("Set").containsKey("file")) "Set.file" else key
        }
        wire.strings("liveRequiredPostHelloFrames").forEach { required -> assertTrue("missing $required after Hello: $labels", required in labels) }
        assertEquals(listOf("List", "Set.file"), labels.take(2))

        val file = afterHello.first { it["Set"]?.jsonObject?.containsKey("file") == true }
        val name = file.obj("Set").obj("file").str("name")
        val expected = buildJsonObject {
            putJsonObject("ads") { put("playing", false) }
            put("uri", sourceUri)
        }
        assertEquals(expected, Json.parseToJsonElement(name))
        assertEquals("""{"ads":{"playing":false},"uri":"$sourceUri"}""", name)
    }

    @Test
    fun `the emulator keeps its Ping, Pong and commandId extensions`() = runTest {
        val peer = Peer("ws://127.0.0.1:32401/ws", sourceUri = null)
        exercise(peer)
        val frames = peer.socket.sent.map(::parse)
        assertTrue(frames.any { it["State"]?.jsonObject?.containsKey("commandId") == true })
        assertTrue(frames.any { it.containsKey("Pong") })
        assertTrue("the idle probe is Ping on the emulator", frames.last().containsKey("Ping"))
        assertTrue("no Set.file without a source", frames.none { it["Set"]?.jsonObject?.containsKey("file") == true })
    }

    // Watch Together endpoints

    @Test
    fun `TogetherClient wires POST rooms invite and DELETE rooms`() = runTest {
        val endpoints = contract.obj("plexTogether").strings("liveEndpoints")
        assertTrue("POST /rooms/{id}/invite" in endpoints)
        assertTrue("DELETE /rooms/{id}" in endpoints)
        val identity = ClientIdentity("client-1")
        val session = Session(PlexUser(1, "uuid-1", "owner", "Owner"), "owner-token")
        MockWebServer().use { together ->
            together.start()
            together.enqueue(MockResponse.Builder().code(204).build())
            together.enqueue(MockResponse.Builder().code(204).build())
            val client = TogetherClient(PlexContext(Endpoints.Emulator(together.url("/").toString()), identity), PlexHttp(OkHttpClient(), identity))

            assertEquals(PlexResult.ok(Unit), client.invite(session, "room-1", listOf(7L, 9L)))
            val invite = together.takeRequest()
            assertEquals("POST", invite.method)
            assertEquals("/rooms/room-1/invite", invite.url.encodedPath)
            assertEquals("owner-token", invite.headers["X-Plex-Token"])
            assertEquals(Json.parseToJsonElement("""{"users":[7,9]}"""), Json.parseToJsonElement(invite.body?.utf8().orEmpty()))

            assertEquals(PlexResult.ok(Unit), client.leave(session, "room-1"))
            val leave = together.takeRequest()
            assertEquals("DELETE", leave.method)
            assertEquals("/rooms/room-1", leave.url.encodedPath)
            assertEquals("owner-token", leave.headers["X-Plex-Token"])
        }
    }

    @Test
    fun `whoever is out of a room already has left it, and any other refusal is told`() = runTest {
        val identity = ClientIdentity("client-1")
        val session = Session(PlexUser(2, "uuid-2", "guest", "Guest"), "guest-token")
        MockWebServer().use { together ->
            together.start()
            val client = TogetherClient(PlexContext(Endpoints.Emulator(together.url("/").toString()), identity), PlexHttp(OkHttpClient(), identity))
            for (status in listOf(403, 404)) {
                together.enqueue(MockResponse.Builder().code(status).build())
                assertEquals("$status", PlexResult.ok(Unit), client.leave(session, "room-1"))
            }
            together.enqueue(MockResponse.Builder().code(401).build())
            assertTrue(client.leave(session, "room-1") is PlexResult.Err)
        }
    }
}
