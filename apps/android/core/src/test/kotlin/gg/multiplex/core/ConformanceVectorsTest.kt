package gg.multiplex.core

import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.DriftConfig
import gg.multiplex.core.syncplay.LeaderCandidate
import gg.multiplex.core.syncplay.LeaderElection
import gg.multiplex.core.syncplay.ChatMessage
import gg.multiplex.core.syncplay.Reaction
import gg.multiplex.core.syncplay.RotationConfig
import gg.multiplex.core.syncplay.SocialLog
import gg.multiplex.core.syncplay.SyncplayEvent
import gg.multiplex.core.syncplay.SyncplayMachine
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.double
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.long
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** Loads `spec/conformance/syncplay.vectors.json` and requires every golden vector to pass. */
class ConformanceVectorsTest {
    private val spec: JsonObject = run {
        val path = System.getProperty("multiplex.vectors") ?: error("multiplex.vectors system property is not set by Gradle")
        Json.parseToJsonElement(File(path).readText()).jsonObject
    }

    private fun JsonObject.long(key: String) = getValue(key).jsonPrimitive.long
    private fun JsonObject.bool(key: String) = getValue(key).jsonPrimitive.boolean
    private fun JsonObject.str(key: String) = getValue(key).jsonPrimitive.content
    private fun JsonObject.obj(key: String) = getValue(key).jsonObject

    private val drift = spec.obj("drift").let {
        DriftConfig(
            it.long("softThresholdMs"),
            it.long("hardSeekThresholdMs"),
            it.getValue("minRate").jsonPrimitive.double,
            it.getValue("maxRate").jsonPrimitive.double,
            it.long("pausedSeekThresholdMs"),
        )
    }

    @Test
    fun `spec constants match core defaults`() {
        assertEquals("2.1.0", spec.str("version"))
        assertEquals("1.6.4", spec.str("protocolVersion"))
        assertEquals(DriftConfig(), drift)
        val rotation = spec.obj("rotation")
        assertEquals(
            RotationConfig(),
            RotationConfig(
                rotation.long("advanceLeadSeconds"),
                rotation.long("minPlaybackSeconds"),
                rotation.getValue("endThresholdSeconds").jsonPrimitive.double,
                rotation.long("createStaggerMs"),
                rotation.long("everyoneJoinedGraceMs"),
                rotation.long("maxRoomAgeMs"),
            ),
        )
    }

    @Test
    fun `every syncplay vector passes`() {
        val vectors = spec.getValue("syncplayVectors").jsonArray.map { it.jsonObject }
        assertEquals("expected all eleven syncplay vectors", 11, vectors.size)
        for (vector in vectors) {
            val id = vector.str("id")
            val initial = vector.obj("initial")
            val machine = SyncplayMachine(
                localDeviceId = initial.str("localDeviceId"),
                commandId = initial.long("commandId"),
                paused = initial.bool("paused"),
                positionMs = initial.long("positionMs"),
                lastUpdateMs = initial.long("lastUpdateMs"),
                playbackRate = initial["playbackRate"]?.jsonPrimitive?.double ?: 1.0,
                authority = when (val authority = initial.str("authority")) {
                    "confirmed" -> Authority.Confirmed
                    "claimed" -> Authority.Claimed
                    else -> error("$id: unknown authority $authority")
                },
                drift = drift,
            )
            val e = vector.obj("event")
            val event = when (val kind = e.str("kind")) {
                "remote_state" -> SyncplayEvent.RemoteState(
                    e.long("nowMs"),
                    e.str("fromDeviceId"),
                    e.long("commandId"),
                    e.bool("paused"),
                    e.long("positionMs"),
                    e["localPositionMs"]?.jsonPrimitive?.long,
                )
                "local_seek" -> SyncplayEvent.LocalSeek(e.long("nowMs"), e.long("positionMs"))
                "local_pause" -> SyncplayEvent.LocalPause(e.long("nowMs"), e.long("positionMs"))
                "local_play" -> SyncplayEvent.LocalPlay(e.long("nowMs"), e.long("positionMs"))
                else -> error("$id: unknown event kind $kind")
            }
            val step = machine.step(event)
            val expect = vector.obj("expect")
            assertEquals("$id accepted", expect.bool("accepted"), step.accepted)
            assertEquals("$id commandId", expect.long("commandId"), step.machine.commandId)
            assertEquals("$id paused", expect.bool("paused"), step.machine.paused)
            assertEquals("$id positionMs", expect.long("positionMs"), step.machine.positionMs)
            assertEquals("$id action", expect.str("action"), step.action.tag)
            assertEquals("$id playbackRate", expect.getValue("playbackRate").jsonPrimitive.double, step.machine.playbackRate, 1e-9)
        }
    }

    @Test
    fun `every leader election vector passes`() {
        val vectors = spec.getValue("leaderElectionVectors").jsonArray.map { it.jsonObject }
        assertTrue(vectors.isNotEmpty())
        for (vector in vectors) {
            val candidates = vector.getValue("participants").jsonArray.map { it.jsonObject }.map {
                LeaderCandidate(it.long("plexUserId"), it.str("deviceId"), it.bool("canCreateRoom"), it.bool("isPresent"))
            }
            val expected = vector.getValue("expectOrder").jsonArray.map { it.jsonPrimitive.content }
            assertEquals(vector.str("id"), expected, LeaderElection.order(candidates).map { it.deviceId })
        }
    }

    @Test
    fun `every social vector passes`() {
        val vectors = spec.getValue("socialVectors").jsonArray.map { it.jsonObject }
        assertTrue(vectors.isNotEmpty())
        for (vector in vectors) {
            var log = SocialLog(maxMessages = vector.long("maxMessages").toInt(), maxReactions = 16)
            for (event in vector.getValue("events").jsonArray.map { it.jsonObject }) {
                val userId = event["userId"]?.jsonPrimitive?.long
                val author = event["author"]?.jsonPrimitive?.contentOrNull ?: "Unknown viewer"
                log = when (val kind = event.str("kind")) {
                    "chat" -> log.pushChat(ChatMessage(event.str("id"), userId, author, event.str("body"), event.long("sentAtMs")))
                    "reaction" -> log.pushReaction(Reaction(event.str("id"), userId, author, event.str("emoji"), event.long("sentAtMs")))
                    else -> error("unknown social event kind $kind")
                }
            }
            val id = vector.str("id")
            assertEquals(id, vector.getValue("expectChatIds").jsonArray.map { it.jsonPrimitive.content }, log.messages.map { it.id })
            assertEquals(id, vector.str("expectLastReactionEmoji"), log.lastReaction?.emoji)
        }
    }
}
