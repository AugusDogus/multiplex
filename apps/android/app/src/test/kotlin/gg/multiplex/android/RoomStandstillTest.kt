package gg.multiplex.android

import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.reach.ServerLoss
import gg.multiplex.core.syncplay.LivenessWakeup
import gg.multiplex.core.syncplay.SyncPlayEvent
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlaySocketListener
import kotlin.math.abs
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.boolean
import kotlinx.serialization.json.double
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** A seat whose server goes away while it plays with others, on the test's own clock. */
@OptIn(ExperimentalCoroutinesApi::class)
class RoomStandstillTest {
    /** The room's server, with this seat ("me") and Bob in it. It ticks once a second. */
    private class Room(private val test: TestScope) {
        /** What this seat sent that others notice: `seek 60000`, `ready true`. */
        val said = mutableListOf<String>()

        /** Where this seat said it was, by the time it said so. */
        val told = mutableListOf<Long>()
        private lateinit var listener: SyncPlaySocketListener
        private val answers = ArrayDeque<String>()
        private var commandId = 1L
        private var paused = false
        private var positionMs = 0L
        private var atMs = 0L

        val engine = SlowEngine({ test.currentTime }, listOf(1_000)) { 100 }
        private val follower = RoomFollower(test.backgroundScope, engine, "101", { test.currentTime }, { test.currentTime })
        private val session = SyncPlaySession(
            SyncPlayOptions(url = "ws://emulator/ws", token = "t", room = "room-1", username = "me"),
            transport = { _, l ->
                listener = l
                object : SyncPlaySocket {
                    override fun send(text: String): Boolean = true.also { hear(Json.parseToJsonElement(text).jsonObject) }
                    override fun close(code: Int, reason: String) = Unit
                }
            },
            clock = { test.currentTime },
            localPositionMs = {
                if (follower.isStill) null else WatchTogether.measuredPositionMs(engine.status.value, "101", test.currentTime)?.also { told += test.currentTime }
            },
            scheduler = { _, _ -> LivenessWakeup { } },
        )

        val placeMs get() = if (paused) positionMs else positionMs + test.currentTime - atMs
        val player get() = engine.status.value as PlaybackStatus.Active

        private fun hear(frame: JsonObject) {
            frame["Set"]?.jsonObject?.get("ready")?.jsonObject?.let { ready ->
                val isReady = ready.getValue("isReady").jsonPrimitive.boolean
                said += "ready $isReady"
                answers += """{"Set":{"ready":{"username":"me","isReady":$isReady}}}"""
            }
            val state = frame["State"]?.jsonObject ?: return
            val play = state.getValue("playstate").jsonObject
            if (play["doSeek"]?.jsonPrimitive?.boolean != true) return
            commandId += 1
            move(play.getValue("paused").jsonPrimitive.boolean, (play.getValue("position").jsonPrimitive.double * 1_000).toLong())
            said += "seek $positionMs"
            answers += state("me")
        }

        private fun state(by: String) =
            """{"State":{"commandId":$commandId,"playstate":{"paused":$paused,"position":${placeMs / 1_000.0},"setBy":"$by"}}}"""

        private fun move(paused: Boolean, positionMs: Long) {
            this.paused = paused
            this.positionMs = positionMs
            atMs = test.currentTime
        }

        /** Bob plays, pauses or jumps. */
        fun bobSends(paused: Boolean, positionMs: Long) {
            commandId += 1
            move(paused, positionMs)
            listener.onMessage(state("bob"))
        }

        fun bobIs(ready: Boolean?) = listener.onMessage("""{"Set":{"ready":{"username":"bob","isReady":$ready}}}""")

        fun pass(ms: Long) = repeat((ms / STEP_MS).toInt()) {
            test.advanceTimeBy(STEP_MS)
            test.runCurrent()
            while (answers.isNotEmpty()) listener.onMessage(answers.removeFirst())
            engine.pass(STEP_MS)
            if (test.currentTime % 1_000 == 0L) listener.onMessage(state("bob"))
        }

        /** Plays for a minute, with both in the room. */
        suspend fun start() = apply {
            val now = UnconfinedTestDispatcher(test.testScheduler)
            test.backgroundScope.launch(now) { engine.status.collect { follower.settle() } }
            test.backgroundScope.launch(now) { session.events.collect { if (it is SyncPlayEvent.Playback) follower.follow(it.step) } }
            test.backgroundScope.launch(now) { WatchTogether.reportReadiness(session, engine.status, "101", follower) { follower.rejoin(session.state.value.machine) } }
            test.backgroundScope.launch(now) { session.connect() }
            listener.onOpen()
            listener.onMessage("""{"Hello":{"version":"1.6.4","username":"me","room":{"name":"room-1"}}}""")
            listener.onMessage("""{"Set":{"user":{"me":{"room":{"name":"room-1"},"event":{"joined":true}},"bob":{"room":{"name":"room-1"},"event":{"joined":true}}}}}""")
            bobIs(true)
            listener.onMessage(state("bob"))
            pass(60_000)
            assertEquals("ready true", said.last())
            near(placeMs, player.positionMs)
            said.clear()
            told.clear()
            engine.jumps.clear()
        }

        /** The server of the video stops, and this seat's picture with it. */
        fun loses() {
            engine.loss = ServerLoss.Silent
            pass(100)
        }

        /** The server is back, and the picture runs. */
        fun finds() {
            engine.loss = null
        }
    }

    @Test
    fun `whoever has the picture back first takes the room to where it stopped, and then says that it is ready`() = runTest {
        val room = Room(this).start()
        val stoppedMs = room.placeMs
        room.loses()
        room.pass(3_000)
        room.bobIs(false)
        val lastMs = room.placeMs
        room.pass(45_000)
        assertEquals(listOf("ready false"), room.said)
        assertEquals("nothing is corrected while the picture stands", emptyList<Long>(), room.engine.jumps)
        assertEquals("nor is a place told", emptyList<Long>(), room.told)
        near(stoppedMs, room.player.positionMs)

        room.finds()
        assertEquals(listOf("ready false", "seek $lastMs", "ready true"), room.said)
        room.pass(10_000)
        near(room.placeMs, room.player.positionMs)
        near(lastMs + 10_000, room.placeMs)
        assertEquals("once is enough", 1, room.said.count { it.startsWith("seek") })
    }

    @Test
    fun `playing the rest of what was loaded is no picture again`() = runTest {
        val room = Room(this).start()
        room.bobIs(false)
        room.loses()
        room.pass(45_000)
        // The first thing that a server says after its start is an error, with which the player gives up waiting.
        room.engine.fill = 0.0
        room.engine.leftMs = 1_800
        room.finds()
        room.pass(1_000)
        assertEquals(listOf("ready false"), room.said)
        room.loses()
        room.engine.leftMs = 3_000
        room.finds()
        assertEquals("ready true", room.said.last())
        assertEquals(3, room.said.size)
    }

    @Test
    fun `nobody is taken back who may have watched on`() = runTest {
        // Bob's picture ran on, or he is there with one of Plex's own apps and has said nothing.
        for (bob in listOf(true, null)) {
            val room = Room(this).start()
            room.bobIs(bob)
            room.loses()
            room.pass(45_000)
            assertEquals(emptyList<Long>(), room.engine.jumps)
            val runsOnMs = room.placeMs
            room.finds()
            room.pass(10_000)
            assertEquals(listOf("ready false", "ready true"), room.said.distinct().take(2))
            assertTrue("${room.said}", room.said.none { it.startsWith("seek") })
            near(runsOnMs + 10_000, room.placeMs)
            near(room.placeMs, room.player.positionMs, withinMs = 100)
        }
    }

    @Test
    fun `the second one back joins the first, who has a picture again`() = runTest {
        val room = Room(this).start()
        val stoppedMs = room.placeMs
        room.bobIs(false)
        room.loses()
        room.pass(45_000)
        room.bobSends(paused = false, positionMs = stoppedMs)
        room.bobIs(true)
        room.pass(3_000)
        assertEquals("the server is still away for this one", emptyList<Long>(), room.engine.jumps)
        room.finds()
        room.pass(10_000)
        assertTrue("${room.said}", room.said.none { it.startsWith("seek") })
        near(stoppedMs + 13_000, room.placeMs)
        near(room.placeMs, room.player.positionMs, withinMs = 100)
    }

    @Test
    fun `a room that is paused during an outage waits where it was paused`() = runTest {
        val room = Room(this).start()
        room.bobIs(false)
        room.loses()
        room.pass(20_000)
        val pausedMs = room.placeMs
        room.bobSends(paused = true, positionMs = pausedMs)
        room.pass(1_000)
        assertTrue("the player shows it at once", room.player.paused)
        assertEquals(emptyList<Long>(), room.engine.jumps)
        room.pass(20_000)
        room.finds()
        room.pass(5_000)
        assertEquals(pausedMs, room.player.positionMs)
        assertTrue(room.player.paused)
        assertTrue("${room.said}", room.said.none { it.startsWith("seek") })
    }

    @Test
    fun `an outage is not taken for the time that a jump needs`() = runTest {
        val room = Room(this).start()
        room.bobIs(true)
        room.bobSends(paused = false, positionMs = 600_000)
        room.pass(100)
        room.loses()
        room.pass(60_000)
        room.finds()
        room.pass(10_000)
        near(room.placeMs, room.player.positionMs, withinMs = 100)
        room.engine.jumps.clear()
        room.bobSends(paused = false, positionMs = 1_200_000)
        assertTrue("${room.engine.jumps}", room.engine.jumps.single() < 1_202_000)
    }

    private companion object {
        const val STEP_MS = 10L

        fun near(expected: Long, actual: Long, withinMs: Long = 50) = assertTrue("$actual is not $expected", abs(actual - expected) <= withinMs)
    }
}
