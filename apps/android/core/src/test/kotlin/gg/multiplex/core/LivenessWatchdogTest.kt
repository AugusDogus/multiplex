package gg.multiplex.core

import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.LivenessConfig
import gg.multiplex.core.syncplay.LivenessVerdict
import gg.multiplex.core.syncplay.LivenessWatchdog
import gg.multiplex.core.syncplay.SyncPlayEvent
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlaySocketListener
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.testing.VirtualTime
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.async
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.yield
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class LivenessWatchdogTest {
    private val config = LivenessConfig(idlePingMs = 1_000, pongTimeoutMs = 500)

    @Test
    fun `silence escalates from alive to probe to expiry`() {
        val start = LivenessWatchdog.start(config, nowMs = 0)
        assertEquals(1_000L, start.deadlineMs)
        assertEquals(LivenessVerdict.Alive, start.poll(999).verdict)
        val probed = start.poll(1_000)
        assertEquals(LivenessVerdict.Probe, probed.verdict)
        assertEquals(1_500L, probed.watchdog.deadlineMs)
        assertEquals(LivenessVerdict.Alive, probed.watchdog.poll(1_499).verdict)
        assertEquals(LivenessVerdict.Expired(silentMs = 1_500), probed.watchdog.poll(1_500).verdict)
    }

    @Test
    fun `any inbound frame clears an outstanding probe`() {
        val probed = LivenessWatchdog.start(config, nowMs = 0).poll(1_000).watchdog
        val answered = probed.onInbound(1_200)
        assertEquals(null, answered.probeSentAtMs)
        assertEquals(2_200L, answered.deadlineMs)
        assertEquals(LivenessVerdict.Alive, answered.poll(1_600).verdict)
    }

    /** One fake socket per connect; frames are fed by the test. */
    private class Harness(val time: VirtualTime = VirtualTime(start = 10_000)) {
        val sockets = mutableListOf<FakeSocket>()
        val listeners = mutableListOf<SyncPlaySocketListener>()
        val session = SyncPlaySession(
            SyncPlayOptions(
                url = "ws://emulator/ws", token = null, room = "room-1", username = "augie",
                liveness = LivenessConfig(idlePingMs = 1_000, pongTimeoutMs = 500),
            ),
            transport = { _, listener ->
                listeners += listener
                FakeSocket().also { sockets += it }
            },
            clock = time.clock,
            scheduler = time,
        )

        val listener get() = listeners.last()
        val socket get() = sockets.last()

        fun join(commandId: Long, positionSeconds: Double) {
            listener.onOpen()
            listener.onMessage("""{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}""")
            listener.onMessage("""{"State":{"commandId":$commandId,"playstate":{"paused":false,"position":$positionSeconds,"setBy":"sam"}}}""")
        }
    }

    private class FakeSocket : SyncPlaySocket {
        val sent = mutableListOf<String>()
        var cancelled = false
        var closed: Int? = null
        override fun send(text: String): Boolean = sent.add(text)
        override fun close(code: Int, reason: String) {
            closed = code
        }
        override fun cancel() {
            cancelled = true
        }
    }

    @Test
    fun `an idle link is probed with Ping and a Pong keeps it open`() = runTest {
        val h = Harness()
        val connecting = async(start = CoroutineStart.UNDISPATCHED) { h.session.connect() }
        h.join(commandId = 4, positionSeconds = 30.0)
        assertEquals(PlexResult.ok(Unit), connecting.await())

        h.time.advanceBy(999)
        assertTrue(h.socket.sent.none { it.startsWith("{\"Ping\"") })
        h.time.advanceBy(1)
        assertEquals("""{"Ping":11000}""", h.socket.sent.last())
        h.time.advanceBy(400)
        h.listener.onMessage("""{"Pong":11000}""")
        // The Pong restarted the idle budget: the next probe is due 1000ms after it, not an expiry.
        h.time.advanceBy(999)
        assertEquals(LinkState.Open, h.session.state.value.link)
        assertEquals(1, h.socket.sent.count { it.startsWith("{\"Ping\"") })
        h.time.advanceBy(1)
        assertEquals("""{"Ping":12400}""", h.socket.sent.last())
        assertTrue(!h.socket.cancelled)
    }

    @Test
    fun `a silent blackhole is cancelled, the claim rolls back and the replayed room state is accepted`() = runTest {
        val h = Harness()
        val events = mutableListOf<SyncPlayEvent>()
        val collecting = launch(start = CoroutineStart.UNDISPATCHED) { h.session.events.toList(events) }
        val connecting = async(start = CoroutineStart.UNDISPATCHED) { h.session.connect() }
        h.join(commandId = 4, positionSeconds = 30.0)
        assertEquals(PlexResult.ok(Unit), connecting.await())

        h.session.seek(90_000)
        assertEquals(Authority.Claimed, h.session.state.value.machine.authority)
        assertEquals(5L, h.session.state.value.machine.commandId)

        // The server swallows the claim and the probe; no close ever arrives.
        h.time.advanceBy(1_000)
        h.time.advanceBy(499)
        assertEquals(LinkState.Open, h.session.state.value.link)
        h.time.advanceBy(1)
        assertTrue(h.socket.cancelled)
        yield()
        assertEquals(LinkState.Closed, h.session.state.value.link)
        val machine = h.session.state.value.machine
        assertEquals(4L, machine.commandId)
        assertEquals(Authority.Confirmed, machine.authority)
        assertEquals(30_000L, machine.positionMs)
        val closed = events.filterIsInstance<SyncPlayEvent.Closed>().single()
        assertEquals(LivenessWatchdog.HEARTBEAT_TIMEOUT_CODE, closed.code)
        assertEquals(0, h.time.scheduled)

        // A late failure from the cancelled socket must not touch the next connection.
        val dead = h.listener
        val reconnecting = async(start = CoroutineStart.UNDISPATCHED) { h.session.connect() }
        dead.onFailure("Canceled")
        h.join(commandId = 4, positionSeconds = 31.5)
        assertEquals(PlexResult.ok(Unit), reconnecting.await())
        assertEquals(LinkState.Open, h.session.state.value.link)
        assertEquals(31_500L, h.session.state.value.machine.positionMs)
        yield()
        val replay = events.filterIsInstance<SyncPlayEvent.Playback>().last()
        assertTrue("replayed room state is accepted, not rejected as stale", replay.step.accepted)
        assertEquals(1, events.filterIsInstance<SyncPlayEvent.Closed>().size)
        collecting.cancel()
    }

    @Test
    fun `a normal close also rolls an unacknowledged claim back`() = runTest {
        val h = Harness()
        val connecting = async(start = CoroutineStart.UNDISPATCHED) { h.session.connect() }
        h.join(commandId = 7, positionSeconds = 12.0)
        assertEquals(PlexResult.ok(Unit), connecting.await())
        h.session.setPaused(true, 15_000)
        assertEquals(8L, h.session.state.value.machine.commandId)
        h.listener.onClosed(1001, "Going away")
        assertEquals(7L, h.session.state.value.machine.commandId)
        assertEquals(Authority.Confirmed, h.session.state.value.machine.authority)
        assertEquals(0, h.time.scheduled)
    }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test
    fun `leaving ends a connect that is still waiting`() = runTest {
        val h = Harness()
        val connecting = async(start = CoroutineStart.UNDISPATCHED) { h.session.connect() }
        h.session.close()
        assertTrue(connecting.await() is PlexResult.Err)
        assertEquals("answered at once, not by the 8 second timeout", 0L, testScheduler.currentTime)
        assertEquals(1000, h.socket.closed)
    }

    @Test
    fun `a room that was left while its video loaded is never joined`() = runTest {
        val h = Harness()
        h.session.close()
        assertTrue(h.session.connect(timeoutMs = 100) is PlexResult.Err)
        assertEquals("no socket keeps a seat nobody is in", 0, h.sockets.size)
        assertEquals(LinkState.Closed, h.session.state.value.link)
    }

    @Test
    fun `stall and rebuffer drift recovers with a soft nudge, then a hard seek`() = runTest {
        var measured = 30_000L
        val time = VirtualTime(start = 1_000)
        lateinit var listener: SyncPlaySocketListener
        val session = SyncPlaySession(
            SyncPlayOptions(url = "ws://emulator/ws", token = null, room = "room-1", username = "augie"),
            transport = { _, l ->
                listener = l
                FakeSocket()
            },
            clock = time.clock,
            localPositionMs = { measured },
            scheduler = time,
        )
        val actions = mutableListOf<SyncplayAction>()
        val collecting = launch(start = CoroutineStart.UNDISPATCHED) { session.events.collect { if (it is SyncPlayEvent.Playback) actions += it.step.action } }
        val connecting = async(start = CoroutineStart.UNDISPATCHED) { session.connect() }
        listener.onOpen()
        listener.onMessage("""{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}""")
        listener.onMessage("""{"State":{"commandId":4,"playstate":{"paused":false,"position":30.0,"setBy":"sam"}}}""")
        assertEquals(PlexResult.ok(Unit), connecting.await())

        // Media3 stalls for 200ms: the room moved on, the player did not.
        time.advanceBy(200)
        listener.onMessage("""{"State":{"commandId":4,"playstate":{"paused":false,"position":30.2,"setBy":"sam"}}}""")
        yield()
        val nudge = actions.last()
        assertTrue("small stall drift soft-nudges, got $nudge", nudge is SyncplayAction.SoftNudge && nudge.playbackRate > 1.0)

        // A 2s rebuffer: far beyond the soft range, so the player jumps.
        time.advanceBy(2_000)
        listener.onMessage("""{"State":{"commandId":4,"playstate":{"paused":false,"position":32.2,"setBy":"sam"}}}""")
        yield()
        assertEquals(SyncplayAction.HardSeek(32_200, paused = false), actions.last())

        // After the seek the player tracks the room again.
        measured = 32_400
        time.advanceBy(200)
        listener.onMessage("""{"State":{"commandId":4,"playstate":{"paused":false,"position":32.4,"setBy":"sam"}}}""")
        yield()
        assertEquals(SyncplayAction.None, actions.last())
        assertEquals(1.0, session.state.value.machine.playbackRate, 0.0)
        collecting.cancel()
    }
}
