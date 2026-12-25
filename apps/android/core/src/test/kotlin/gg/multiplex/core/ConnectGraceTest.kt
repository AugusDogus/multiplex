package gg.multiplex.core

import gg.multiplex.core.discovery.Connection
import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.discovery.Resource
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import okhttp3.Interceptor
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException
import java.util.concurrent.CopyOnWriteArrayList
import kotlin.time.measureTimedValue

/** Which advertised connection wins, and how soon, when others are slow, dead or impostors. */
class ConnectGraceTest {
    /** One advertised connection: when it answers, and with which machine ID (null is unreachable). */
    private data class Probe(val afterMs: Long, val machine: String? = "machine-1")

    private val cancelled = CopyOnWriteArrayList<String>()
    private val tokens = CopyOnWriteArrayList<String>()

    private fun discovery(endpoints: Endpoints, probes: Map<String, Probe>): Discovery {
        val network = Interceptor { chain ->
            val host = chain.request().url.host
            chain.request().header("X-Plex-Token")?.let(tokens::add)
            val probe = probes.getValue(host)
            val until = System.nanoTime() + probe.afterMs * 1_000_000
            while (System.nanoTime() < until) {
                if (chain.call().isCanceled()) {
                    cancelled += host
                    throw IOException("Canceled")
                }
                Thread.sleep(2)
            }
            val machine = probe.machine ?: throw IOException("timeout")
            Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(200).message("OK")
                .body("""{"MediaContainer":{"machineIdentifier":"$machine"}}""".toResponseBody("application/json".toMediaType()))
                .build()
        }
        val context = PlexContext(endpoints, ClientIdentity("c"))
        return Discovery(context, PlexHttp(OkHttpClient.Builder().addInterceptor(network).build(), context.identity))
    }

    private fun connection(host: String, scheme: String = "https") =
        Connection(scheme, host, 32400, "$scheme://$host:32400", local = "lan" in host, relay = "relay" in host)

    private fun resource(connections: List<Connection>) = Resource("Den", "Plex Media Server", "server", "machine-1", connections = connections)

    private fun connect(vararg probes: Pair<String, Probe>): Pair<PlexResult<VerifiedServer>, Long> = runBlocking {
        val (result, took) = measureTimedValue { discovery(Endpoints.Live, probes.toMap()).connect(resource(probes.map { connection(it.first) }), "secret") }
        result to took.inWholeMilliseconds
    }

    private fun host(result: PlexResult<VerifiedServer>) = (result as PlexResult.Ok).value.uri.removePrefix("https://").removePrefix("http://").removeSuffix(":32400")

    @Test
    fun `a dead better-ranked address costs the grace, not its timeout`() {
        val (result, took) = connect("lan" to Probe(DEAD_MS, null), "remote" to Probe(20))
        assertEquals("remote", host(result))
        assertTrue("took $took ms", took in 300..1_500)
        assertTrue("probes carry no token", tokens.isEmpty())
    }

    @Test
    fun `the losing probe is cancelled`() {
        connect("lan" to Probe(DEAD_MS, null), "remote" to Probe(20))
        val deadline = System.nanoTime() + 2_000_000_000
        while (cancelled.isEmpty() && System.nanoTime() < deadline) Thread.sleep(5)
        assertEquals(listOf("lan"), cancelled.toList())
    }

    @Test
    fun `the best-ranked address wins without waiting for worse ones`() {
        val (result, took) = connect("lan" to Probe(20), "remote" to Probe(DEAD_MS, null), "relay" to Probe(DEAD_MS, null))
        assertEquals("lan", host(result))
        assertTrue("took $took ms", took < 1_500)
    }

    @Test
    fun `a better-ranked address that answers within the grace still wins`() {
        assertEquals("lan", host(connect("lan" to Probe(150), "remote" to Probe(5)).first))
    }

    @Test
    fun `an impostor never wins, however fast`() {
        assertEquals("remote", host(connect("lan" to Probe(5, "impostor"), "remote" to Probe(100)).first))
    }

    @Test
    fun `a relay waits for a pending direct address, past the grace`() {
        val (result, took) = connect("remote" to Probe(700), "relay" to Probe(5))
        assertEquals("remote", host(result))
        assertTrue("took $took ms", took >= 700)
    }

    @Test
    fun `a relay wins as soon as every direct address has failed`() {
        val (result, took) = connect("lan" to Probe(400, null), "remote" to Probe(450, null), "relay" to Probe(5))
        assertEquals("relay", host(result))
        assertTrue("took $took ms", took in 450..1_500)
    }

    @Test
    fun `plain http never displaces a pending https address`() = runBlocking {
        val discovery = discovery(Endpoints.Emulator("http://127.0.0.1:1"), mapOf("relay" to Probe(700), "lan" to Probe(5)))
        assertEquals("relay", host(discovery.connect(resource(listOf(connection("relay"), connection("lan", "http"))), "secret")))
    }

    @Test
    fun `when nothing verifies every attempt is reported in rank order`() {
        val (result, _) = connect("relay" to Probe(5, null), "remote" to Probe(30, "impostor"), "lan" to Probe(60, null))
        val error = (result as PlexResult.Err).error as PlexError.ServerUnreachable
        assertEquals(listOf("https://lan:32400", "https://remote:32400", "https://relay:32400"), error.attempts.map { it.uri })
        assertTrue(error.attempts[1].outcome.startsWith("machine ID mismatch"))
    }

    @Test
    fun `cancelling the caller cancels every probe`() = runBlocking {
        val probes = mapOf("lan" to Probe(DEAD_MS), "remote" to Probe(DEAD_MS))
        var answer: PlexResult<VerifiedServer>? = null
        val call = async(Dispatchers.Default) { answer = discovery(Endpoints.Live, probes).connect(resource(probes.keys.map { connection(it) }), "secret") }
        delay(100)
        call.cancelAndJoin()
        assertNull(answer)
        val deadline = System.nanoTime() + 2_000_000_000
        while (cancelled.size < 2 && System.nanoTime() < deadline) delay(5)
        assertEquals(setOf("lan", "remote"), cancelled.toSet())
    }

    private companion object {
        /** `/identity` gives up on a dead address after this long. */
        const val DEAD_MS = 4_000L
    }
}
