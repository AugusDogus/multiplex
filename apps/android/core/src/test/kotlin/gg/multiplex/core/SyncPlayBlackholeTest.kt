package gg.multiplex.core

import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.ClaimRecovery
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.LivenessConfig
import gg.multiplex.core.syncplay.LivenessWatchdog
import gg.multiplex.core.syncplay.OkHttpSyncPlayTransport
import gg.multiplex.core.syncplay.SyncPlayEvent
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.testing.TinySyncPlayServer
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.flow.filterIsInstance
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.concurrent.TimeUnit

/**
 * Real OkHttp sockets against a raw-socket server that completes the WebSocket handshake, then
 * hangs without FIN, RST or close frame: the watchdog alone must find the dead link.
 */
class SyncPlayBlackholeTest {
    private val hello = """{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}"""

    private fun roomState(commandId: Long, position: Double, clientAck: Long = 0) =
        """{"State":{"commandId":$commandId,"playstate":{"paused":false,"position":$position,"setBy":"sam"},"ignoringOnTheFly":{"client":$clientAck,"server":0}}}"""

    /** Connection 0 answers Hello, then swallows everything. Later connections are a healthy room at commandId 4. */
    private fun server() = TinySyncPlayServer { index, connection ->
        var commandId = 4L
        connection.onText = { text ->
            when {
                text.startsWith("{\"Hello\"") -> {
                    connection.send(hello)
                    connection.send(roomState(commandId, 30.0))
                }
                index == 0 -> Unit // Blackhole: the TCP socket stays open and nothing comes back.
                text.startsWith("{\"Ping\"") -> connection.send(text.replace("Ping", "Pong"))
                text.startsWith("{\"State\"") -> {
                    val claim = Regex("\"commandId\":(\\d+)").find(text)?.groupValues?.get(1)?.toLong()
                    if (claim != null && claim > commandId) {
                        commandId = claim
                        connection.send(roomState(commandId, 90.0, clientAck = claim).replace("\"setBy\":\"sam\"", "\"setBy\":\"augie\""))
                    }
                }
            }
        }
    }

    private fun session(url: String, recovery: ClaimRecovery = ClaimRecovery.RollBack): SyncPlaySession {
        val client = OkHttpClient.Builder().readTimeout(0, TimeUnit.MILLISECONDS).build()
        return SyncPlaySession(
            SyncPlayOptions(
                url = url, token = null, room = "room-1", username = "augie",
                liveness = LivenessConfig(idlePingMs = 150, pongTimeoutMs = 150),
            ),
            OkHttpSyncPlayTransport(client),
        ).also { it.claimRecovery = recovery }
    }

    @Test
    fun `blackhole detection rolls the claim back and the reconnect converges`() = runBlocking {
        server().use { server ->
            val session = session(server.url)
            assertEquals(PlexResult.ok(Unit), session.connect(timeoutMs = 5_000))
            assertEquals(4L, session.state.value.machine.commandId)

            val waiting = async(Dispatchers.Default, start = CoroutineStart.UNDISPATCHED) {
                session.events.filterIsInstance<SyncPlayEvent.Closed>().first()
            }
            assertTrue(session.seek(90_000) is PlexResult.Ok)
            assertEquals(Authority.Claimed, session.state.value.machine.authority)
            val closed = withTimeout(5_000) { waiting.await() }
            assertEquals(LivenessWatchdog.HEARTBEAT_TIMEOUT_CODE, closed.code)
            val blackhole = server.connection(0)
            assertTrue("the client probed the silent link", blackhole.received.any { it.startsWith("{\"Ping\"") })
            assertTrue("cancelling the dead socket ends its TCP stream", blackhole.ended.await(5, TimeUnit.SECONDS))
            assertEquals(LinkState.Closed, session.state.value.link)
            assertEquals(4L, session.state.value.machine.commandId)
            assertEquals(Authority.Confirmed, session.state.value.machine.authority)

            // The room never saw claim 5; its replayed State at 4 must be accepted.
            assertEquals(PlexResult.ok(Unit), session.connect(timeoutMs = 5_000))
            assertEquals(LinkState.Open, session.state.value.link)
            assertEquals(4L, session.state.value.machine.commandId)
            assertEquals(30_000L, session.state.value.machine.positionMs)

            // The retried claim is acknowledged by the healthy room.
            assertTrue(session.seek(90_000) is PlexResult.Ok)
            withTimeout(5_000) { session.state.first { it.machine.authority == Authority.Confirmed } }
            assertEquals(5L, session.state.value.machine.commandId)
            assertNotNull(server.connection(1).received.firstOrNull { it.contains("\"commandId\":5") })
            session.close()
        }
    }

    @Test
    fun `a server that closes the socket politely is noticed at once`() = runBlocking {
        server().use { server ->
            val session = session(server.url)
            assertEquals(PlexResult.ok(Unit), session.connect(timeoutMs = 5_000))
            val waiting = async(Dispatchers.Default, start = CoroutineStart.UNDISPATCHED) {
                session.events.filterIsInstance<SyncPlayEvent.Closed>().first()
            }
            server.connection(0).sendClose(1001)
            // Not 4000: the watchdog must not be what finds out.
            assertEquals(1001, withTimeout(5_000) { waiting.await() }.code)
            assertEquals(LinkState.Closed, session.state.value.link)
            assertTrue("the client answers with its own close", server.connection(0).ended.await(5, TimeUnit.SECONDS))
            session.close()
        }
    }

    @Test
    fun `a stale claim kept across the blackhole makes the replayed room state look stale`() = runBlocking {
        server().use { server ->
            val session = session(server.url, ClaimRecovery.KeepStale)
            assertEquals(PlexResult.ok(Unit), session.connect(timeoutMs = 5_000))
            session.seek(90_000)
            withTimeout(5_000) { session.state.first { it.link == LinkState.Closed } }
            assertEquals(PlexResult.ok(Unit), session.connect(timeoutMs = 5_000))
            // The regression the watchdog's rollback prevents: the room is at 4, this peer insists on 5.
            assertEquals(5L, session.state.value.machine.commandId)
            assertEquals(90_000L, session.state.value.machine.positionMs)
            session.close()
        }
    }
}
