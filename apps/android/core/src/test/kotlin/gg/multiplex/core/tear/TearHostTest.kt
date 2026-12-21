package gg.multiplex.core.tear

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.long
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream

/** Drives the Kotlin Tear host in memory with the frames `tear test` sends. */
class TearHostTest {
    private val now = "1767225600000000000"

    private fun serve(vararg requests: String): List<JsonObject> {
        val output = ByteArrayOutputStream()
        TearServeLoop(listOf(AndroidSyncPlayModel, AndroidTrackSelectionModel), Channel(requests.joinToString("\n").reader().buffered(), output)).run()
        return output.toString(Charsets.UTF_8).lines().filter { it.isNotBlank() }.map { Json.parseToJsonElement(it).jsonObject }
    }

    private fun open(test: String, bug: String? = null, id: Int = 1) =
        """{"v":4,"id":$id,"op":"open","seed":"7","nowNs":"$now","nodes":["main"],"urls":{},"dataDir":"","test":"$test","bug":${bug?.let { "\"$it\"" } ?: "null"}}"""

    private fun act(id: Int, action: String, calls: Int = 1) =
        """{"v":4,"id":$id,"op":"act","node":"main","nowNs":"$now","action":$action,"schedules":{"runtime":{"strategy":"random","seed":"1","calls":$calls}}}"""

    private fun check(id: Int) = """{"v":4,"id":$id,"op":"check","nowNs":"$now","calls":[]}"""

    private val JsonObject.ok get() = getValue("ok").jsonPrimitive.boolean

    @Test
    fun `describe lists both models with their planted bugs and coverage`() {
        val tests = serve("""{"v":4,"id":1,"op":"describe"}""").single()
            .getValue("result").jsonObject.getValue("tests").jsonArray.map { it.jsonObject }
        assertEquals(listOf("android-syncplay", "android-track-selection"), tests.map { it.getValue("id").jsonPrimitive.content })
        assertEquals("stale-claim-survives-blackhole", tests[0].getValue("bug").jsonPrimitive.content)
        assertEquals(2L, tests[0].getValue("concurrency").jsonPrimitive.long)
        assertTrue(tests.all { it.getValue("cover").jsonArray.isNotEmpty() })
    }

    private val blackholeThenReconnect = arrayOf(
        act(2, """{"Blackhole":{"peer":0}}"""),
        act(3, """{"Command":{"peer":0,"op":"Play"}}"""),
        act(4, """{"Advance":{"ms":5000}}"""),
        check(5),
        act(6, """{"Reconnect":{"peer":0}}"""),
        check(7),
    )

    @Test
    fun `a blackholed claim rolls back and the reconnect converges`() {
        val replies = serve(open("android-syncplay"), *blackholeThenReconnect)
        assertTrue(replies.all { it.ok })
        val labels = replies.flatMap { reply -> reply["labels"]?.jsonArray.orEmpty().map { it.jsonObject.getValue("tag").jsonPrimitive.content } }
        assertTrue(labels.containsAll(listOf("blackhole-probed", "blackhole-detected", "claim-rolled-back", "reconnect-converged")))
    }

    @Test
    fun `the planted stale claim fails the close invariant`() {
        val replies = serve(open("android-syncplay", AndroidSyncPlayModel.BUG), *blackholeThenReconnect)
        val failed = replies.first { !it.ok }
        assertEquals(5L, failed.getValue("id").jsonPrimitive.long)
        assertEquals("no-claim-survives-close", failed.getValue("error").jsonObject.getValue("failure").jsonObject.getValue("name").jsonPrimitive.content)
    }

    @Test
    fun `a concurrent round answers every act once all of them arrived`() {
        val replies = serve(
            open("android-syncplay"),
            act(2, """{"Command":{"peer":0,"op":"Play"}}""", calls = 2),
            act(3, """{"Command":{"peer":1,"op":{"Seek":{"positionMs":5000}}}}""", calls = 2),
            check(4),
        )
        assertEquals(listOf(1L, 2L, 3L, 4L), replies.map { it.getValue("id").jsonPrimitive.long })
        assertTrue(replies.all { it.ok })
    }

    @Test
    fun `the planted replan after a refused save shows tracks Plex never saved`() {
        val fixed = serve(open("android-track-selection"), act(2, """{"Pick":{"audio":13}}"""), act(3, """{"Respond":{"outcome":"refused"}}"""), check(4))
        assertTrue(fixed.all { it.ok })
        val planted = serve(
            open("android-track-selection", AndroidTrackSelectionModel.BUG),
            act(2, """{"Pick":{"audio":13}}"""),
            act(3, """{"Respond":{"outcome":"refused"}}"""),
            check(4),
        )
        assertFalse(planted.last().ok)
        assertEquals("assert", planted.last().getValue("error").jsonObject.getValue("kind").jsonPrimitive.content)
    }
}
