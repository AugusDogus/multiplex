package gg.multiplex.core

import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.LivenessConfig
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlaySocketListener
import gg.multiplex.core.syncplay.SyncplayMachine
import kotlinx.coroutines.Deferred
import kotlinx.coroutines.async
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.yield
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.double
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.long
import kotlinx.serialization.json.longOrNull
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** Plays every case of `spec/conformance/room.vectors.json` through a real [SyncPlaySession]. */
class RoomVectorsTest {
    private val spec = Json.parseToJsonElement(
        File(System.getProperty("multiplex.roomVectors") ?: error("multiplex.roomVectors system property is not set by Gradle")).readText(),
    ).jsonObject

    private fun JsonObject.obj(key: String) = getValue(key).jsonObject
    private fun JsonObject.long(key: String) = getValue(key).jsonPrimitive.long
    private fun JsonObject.bool(key: String) = getValue(key).jsonPrimitive.boolean
    private fun JsonObject.str(key: String) = getValue(key).jsonPrimitive.content
    private fun JsonObject.ms(key: String) = getValue(key).jsonPrimitive.double * 1_000

    @Test
    fun `the shared waiting times are this client's`() {
        assertEquals(spec.obj("unansweredClaim").long("giveUpAfterMs"), SyncplayMachine.CLAIM_WAIT_MS)
        val rule = spec.obj("silentLink")
        assertEquals(LivenessConfig(rule.long("probeAfterMs"), rule.long("giveUpAfterMs")), LivenessConfig())
    }

    @Test
    fun `every room vector passes`() = runTest {
        val vectors = spec.getValue("roomVectors").jsonArray.map { it.jsonObject }
        assertTrue(vectors.isNotEmpty())
        for (vector in vectors) {
            val sent = mutableListOf<String>()
            lateinit var listener: SyncPlaySocketListener
            var nowMs = 0L
            var playerMs: Long? = null
            val session = SyncPlaySession(
                SyncPlayOptions(url = "wss://syncplay.plex.tv/ws", token = null, room = "room-1", username = "alice"),
                transport = { _, l ->
                    listener = l
                    object : SyncPlaySocket {
                        override fun send(text: String): Boolean = sent.add(text)
                        override fun close(code: Int, reason: String) = Unit
                    }
                },
                clock = { nowMs },
                localPositionMs = { playerMs },
            )
            suspend fun join(name: String): Deferred<PlexResult<Unit>> {
                val connecting = async { session.connect(timeoutMs = 5_000) }
                yield()
                listener.onOpen()
                listener.onMessage("""{"Hello":{"version":"1.6.4","username":"$name","room":{"name":"room-1"}}}""")
                return connecting
            }
            var connecting = join(vector.str("joinedAs"))
            vector.getValue("steps").jsonArray.map { it.jsonObject }.forEachIndexed { index, step ->
                val at = "${vector.str("id")} step ${index + 1}"
                nowMs = step.long("nowMs")
                val kind = step.str("kind")
                if (kind == "rejoin") {
                    assertEquals(PlexResult.ok(Unit), connecting.await())
                    connecting = join(step.str("joinedAs"))
                }
                sent.clear()
                when (kind) {
                    "server_state", "rejoin" -> {
                        playerMs = step.getValue("playerMs").jsonPrimitive.longOrNull
                        listener.onMessage(step.obj("frame").toString())
                        // A numbered frame needs no answer here.
                        if (step["answer"] == JsonNull) {
                            assertEquals(at, emptyList<String>(), sent)
                        } else {
                            checkAnswer(at, step.obj("answer"), Json.parseToJsonElement(sent.single()).jsonObject.obj("State"))
                        }
                    }
                    "local_seek" -> assertTrue(at, session.seek(step.long("positionMs")) is PlexResult.Ok)
                    "local_pause", "local_play" ->
                        assertTrue(at, session.setPaused(kind == "local_pause", step.long("positionMs")) is PlexResult.Ok)
                    "socket_lost" -> listener.onFailure("lost")
                    else -> error("$at: unknown kind $kind")
                }
                val room = step.obj("room")
                val machine = session.state.value.machine
                assertEquals("$at commandId", room.long("commandId"), machine.commandId)
                assertEquals("$at authority", room.str("authority"), if (machine.authority == Authority.Claimed) "claimed" else "confirmed")
                assertEquals("$at paused", room.bool("paused"), machine.paused)
                assertEquals("$at positionMs", room.long("positionMs").toDouble(), machine.positionMs.toDouble(), 1.0)
            }
            assertEquals(PlexResult.ok(Unit), connecting.await())
            session.close()
        }
    }

    private fun checkAnswer(at: String, expected: JsonObject, sent: JsonObject) {
        assertEquals("$at answered position", expected.long("positionMs").toDouble(), sent.obj("playstate").ms("position"), 1.0)
        assertEquals("$at answered paused", expected.bool("paused"), sent.obj("playstate").bool("paused"))
        val claim = expected["claim"]?.jsonPrimitive?.long ?: 0
        assertEquals("$at carried claim", claim, sent.obj("ignoringOnTheFly").long("client"))
        assertEquals("$at doSeek", claim > 0, sent.obj("playstate").bool("doSeek"))
        assertEquals("$at answered server", expected.long("server"), sent.obj("ignoringOnTheFly").long("server"))
        val trip = expected["clientRttMs"]?.jsonPrimitive?.double
        if (trip == null) {
            assertNull("$at clientRtt", sent.obj("ping")["clientRtt"])
        } else {
            assertEquals("$at clientRtt", trip, sent.obj("ping").ms("clientRtt"), 1.0)
        }
    }
}
