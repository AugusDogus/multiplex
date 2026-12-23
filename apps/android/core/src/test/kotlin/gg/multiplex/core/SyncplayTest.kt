package gg.multiplex.core

import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.DriftConfig
import gg.multiplex.core.syncplay.Frames
import gg.multiplex.core.syncplay.InboundFrame
import gg.multiplex.core.syncplay.Latency
import gg.multiplex.core.syncplay.LeaderCandidate
import gg.multiplex.core.syncplay.LeaderElection
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RotationConfig
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlaySocketListener
import gg.multiplex.core.syncplay.SyncPlayWire
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.syncplay.SyncplayEvent
import gg.multiplex.core.syncplay.SyncplayMachine
import kotlinx.coroutines.async
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.yield
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.put
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SyncplayTest {
    @Test
    fun `soft nudge rate stays within configured bounds and follows drift sign`() {
        val machine = SyncplayMachine("dev-a", 1, paused = false, positionMs = 10_000, lastUpdateMs = 0)
        val ahead = machine.step(SyncplayEvent.RemoteState(0, "dev-b", 2, false, 10_200)).action
        val behind = machine.step(SyncplayEvent.RemoteState(0, "dev-b", 2, false, 9_800)).action
        assertTrue(ahead is SyncplayAction.SoftNudge && ahead.playbackRate in 1.0..1.03)
        assertTrue(behind is SyncplayAction.SoftNudge && behind.playbackRate in 0.97..1.0)
    }

    @Test
    fun `soft nudge holds its rate for a bounded time that closes the drift`() {
        val machine = SyncplayMachine("dev-a", 1, paused = false, positionMs = 10_000, lastUpdateMs = 0)
        val nudge = machine.step(SyncplayEvent.RemoteState(0, "dev-b", 2, false, 10_200)).action as SyncplayAction.SoftNudge
        assertEquals(1.015, nudge.playbackRate, 1e-9)
        assertEquals(200.0, nudge.holdMs * (nudge.playbackRate - 1.0), 1.0)
        assertTrue(nudge.holdMs <= DriftConfig().maxNudgeMs)
    }

    @Test
    fun `drift beyond 400ms hard seeks`() {
        val machine = SyncplayMachine("dev-a", 1, paused = false, positionMs = 10_000, lastUpdateMs = 0)
        assertEquals("hard_seek", machine.step(SyncplayEvent.RemoteState(0, "dev-b", 2, false, 10_401)).action.tag)
    }

    @Test
    fun `leader claim is rank staggered`() {
        val candidates = listOf(LeaderCandidate(1, "a", true, true), LeaderCandidate(2, "b", true, true), LeaderCandidate(3, "c", false, true))
        val config = RotationConfig()
        assertEquals(0L, LeaderElection.claim("a", candidates, 0, config)?.delayMs)
        assertNull(LeaderElection.claim("b", candidates, 7_999, config))
        assertEquals(1, LeaderElection.claim("b", candidates, 8_000, config)?.rank)
        assertNull("observer-only clients never create rooms", LeaderElection.claim("c", candidates, 60_000, config))
    }

    @Test
    fun `frames round trip positions in seconds`() {
        val state = Frames.decode(Frames.state(3, paused = false, positionMs = 12_345, doSeek = true, nowMs = 0, wire = SyncPlayWire.Emulator))
        val ping = buildJsonObject { put("clientLatencyCalculation", 0.0) }
        assertEquals(InboundFrame.State(3, false, 12_345, true, null, clientAck = 3, ping = ping), state)
        assertTrue(Frames.hello("augie", "room-1").contains("\"version\":\"1.6.4\""))
        assertTrue(Frames.decode("{not json") is InboundFrame.Malformed)
    }

    @Test
    fun `session connects after Hello and State, then broadcasts local seeks`() = runTest {
        val sent = mutableListOf<String>()
        lateinit var listener: SyncPlaySocketListener
        val session = SyncPlaySession(
            SyncPlayOptions(url = "ws://emulator/ws", token = "t", room = "room-1", username = "augie"),
            transport = { _, l ->
                listener = l
                object : SyncPlaySocket {
                    override fun send(text: String): Boolean = sent.add(text)
                    override fun close(code: Int, reason: String) = Unit
                }
            },
            clock = { 1_000 },
        )
        val connecting = async { session.connect(timeoutMs = 5_000) }
        yield()
        listener.onOpen()
        listener.onMessage("""{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}""")
        listener.onMessage("""{"State":{"commandId":4,"playstate":{"paused":false,"position":30.0,"setBy":"sam"}}}""")
        assertEquals(PlexResult.ok(Unit), connecting.await())
        assertEquals(LinkState.Open, session.state.value.link)
        assertEquals(4L, session.state.value.machine.commandId)

        val step = session.seek(60_000)
        assertTrue(step is PlexResult.Ok && step.value.action is SyncplayAction.Broadcast)
        assertEquals(5L, session.state.value.machine.commandId)
        assertTrue(sent.last().contains("\"commandId\":5"))

        listener.onMessage("""{"List":{"room-1":{"augie":{"isReady":null},"sam":{"isReady":false}}}}""")
        assertEquals(setOf("augie", "sam"), session.state.value.seats.keys)
        assertEquals(false, session.state.value.seats["sam"]?.isReady)
        assertEquals(PlexResult.ok(Unit), session.setReady(true))
        assertEquals("""{"Set":{"ready":{"isReady":true}}}""", sent.last())
        listener.onMessage("""{"Set":{"ready":{"username":"augie","isReady":true}}}""")
        assertEquals(true, session.state.value.seats["augie"]?.isReady)
    }

    @Test
    fun `live counter-only frames decode and are acknowledged, and a stray Ping gets no Pong`() = runTest {
        val sent = mutableListOf<String>()
        lateinit var listener: SyncPlaySocketListener
        var opened = ""
        val session = SyncPlaySession(
            SyncPlayOptions(url = "wss://syncplay.plex.tv/ws", token = null, room = "room-1", username = "augie"),
            transport = { url, l ->
                opened = url
                listener = l
                object : SyncPlaySocket {
                    override fun send(text: String): Boolean = sent.add(text)
                    override fun close(code: Int, reason: String) = Unit
                }
            },
            clock = { 1_000 },
        )
        val connecting = async { session.connect(timeoutMs = 5_000) }
        yield()
        listener.onOpen()
        listener.onMessage("""{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}""")
        listener.onMessage("""{"State":{"playstate":{"paused":false,"position":30.0,"setBy":"sam"},"ignoringOnTheFly":{"server":1}}}""")
        assertEquals(PlexResult.ok(Unit), connecting.await())
        assertEquals(1L, session.state.value.machine.commandId)
        assertEquals(30_000L, session.state.value.machine.positionMs)
        assertEquals("wss://syncplay.plex.tv/ws", opened)
        assertTrue(sent.last().contains("\"ignoringOnTheFly\":{\"client\":0,\"server\":1}"))
        assertTrue(!sent.last().contains("commandId"))

        // Live Plex rejects a top-level Pong with "Unknown command", so a stray Ping is never answered.
        val before = sent.size
        listener.onMessage("""{"Ping":42}""")
        assertEquals(before, sent.size)
    }

    private fun liveSession(sent: MutableList<String>, onListener: (SyncPlaySocketListener) -> Unit) = SyncPlaySession(
        SyncPlayOptions(url = "wss://syncplay.plex.tv/ws", token = null, room = "room-1", username = "augie"),
        transport = { _, l ->
            onListener(l)
            object : SyncPlaySocket {
                override fun send(text: String): Boolean = sent.add(text)
                override fun close(code: Int, reason: String) = Unit
            }
        },
        clock = { 1_000 },
    )

    @Test
    fun `counter-only heartbeats get a State reply with ping, and a playing room is authoritative`() = runTest {
        val sent = mutableListOf<String>()
        lateinit var listener: SyncPlaySocketListener
        val session = liveSession(sent) { listener = it }
        val connecting = async { session.connect(timeoutMs = 5_000) }
        yield()
        listener.onOpen()
        listener.onMessage("""{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}""")
        listener.onMessage("""{"State":{"playstate":{"paused":false,"position":75.0,"setBy":"sam"},"ping":{"latencyCalculation":1}}}""")
        assertEquals(PlexResult.ok(Unit), connecting.await())
        assertEquals(0L, session.state.value.machine.commandId)
        assertTrue(session.hasAuthoritativeState)
        val reply = sent.last()
        assertTrue(reply.contains("\"ignoringOnTheFly\":{\"client\":0,\"server\":0}"))
        assertTrue(reply.contains("\"latencyCalculation\":1"))
        assertTrue(reply.contains("\"clientLatencyCalculation\":1.0"))
    }

    @Test
    fun `a frame is as old as half the round trip plus what the server does not see`() {
        val ping = Json.parseToJsonElement("""{"clientLatencyCalculation":10.0,"serverRtt":0.1}""").jsonObject
        val even = Latency().measure(ping, 10_100)
        assertEquals(50.0, even.forwardMs, 0.001)
        assertEquals(200.0, Latency().measure(ping, 10_200).forwardMs, 0.001)
        assertEquals("0.1", even.answer(ping)?.get("clientRtt").toString())
        assertEquals(Latency(), Latency().measure(ping, 9_000))
        assertEquals(Latency(), Latency().measure(null, 10_100))
    }

    @Test
    fun `heartbeats are answered with where the player is unless it is far off`() {
        val machine = SyncplayMachine("mine", 1, paused = false, positionMs = 0, lastUpdateMs = 0)
        assertEquals(9_880L, machine.reportedPositionMs(10_000, paused = false, measuredMs = 9_880))
        assertEquals(10_000L, machine.reportedPositionMs(10_000, paused = false, measuredMs = 0))
        assertEquals(10_000L, machine.reportedPositionMs(10_000, paused = true, measuredMs = 9_880))
        assertEquals(10_000L, machine.reportedPositionMs(10_000, paused = false, measuredMs = null))
    }

    @Test
    fun `a counter-only client ack confirms only the claim it names`() = runTest {
        val sent = mutableListOf<String>()
        lateinit var listener: SyncPlaySocketListener
        val session = liveSession(sent) { listener = it }
        val connecting = async { session.connect(timeoutMs = 5_000) }
        yield()
        listener.onOpen()
        listener.onMessage("""{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}""")
        listener.onMessage("""{"State":{"playstate":{"paused":true,"position":0.0}}}""")
        assertEquals(PlexResult.ok(Unit), connecting.await())
        assertTrue(!session.hasAuthoritativeState)
        session.seek(20_000)
        session.seek(30_000)
        listener.onMessage("""{"State":{"playstate":{"paused":true,"position":20.0},"ignoringOnTheFly":{"client":1}}}""")
        assertEquals(Authority.Claimed, session.state.value.machine.authority)
        listener.onMessage("""{"State":{"playstate":{"paused":true,"position":30.0},"ignoringOnTheFly":{"client":2}}}""")
        assertEquals(Authority.Confirmed, session.state.value.machine.authority)
        assertEquals(2L, session.state.value.machine.commandId)
    }
}
