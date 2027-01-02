package gg.multiplex.android

import gg.multiplex.android.ui.screens.serverLine
import gg.multiplex.android.ui.tv.reachWays
import gg.multiplex.core.account.PlexSidebarPinsClient
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.reach.Attempt
import gg.multiplex.core.reach.ReachWhy
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.ServerChoice
import gg.multiplex.core.reach.Unreached
import kotlinx.coroutines.runBlocking
import okhttp3.Interceptor
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap

/** From a saved sign-in to Home, with servers and plex.tv that are off, fail or refuse. */
class AccountOpenerTest {
    /** What a host answers instead of what it should: an HTTP status, or [OFF]. A path narrows it. */
    private val failing = ConcurrentHashMap<String, Int>()

    /** The access token of each server that plex.tv hands out, given how often it was asked before. */
    private var accessToken: (asked: Int) -> String = { "t" }
    private var asked = 0

    /** The only access token Haus lets in, and what happens as it refuses another. */
    private var known: String? = null
    private var onRefused = {}

    /** What plex.tv lists before the two servers. */
    private var before = ""

    private val network = Interceptor { chain ->
        val url = chain.request().url
        val refused = known != null && url.host == "haus" && url.encodedPath != "/identity" && chain.request().header("X-Plex-Token") != known
        val status = failing[url.host + url.encodedPath] ?: failing[url.host] ?: if (refused) 401.also { onRefused() } else null
        if (status == OFF) throw IOException("connection refused")
        val body = when (url.encodedPath) {
            "/api/v2/user" -> """{"id":1,"uuid":"u","username":"augie","title":"Augie"}"""
            "/api/v2/resources" -> accessToken(asked++).let { "[$before${resource("Haus", owned = true, it)},${resource("Cabin", owned = false, it)}]" }
            "/identity" -> """{"MediaContainer":{"machineIdentifier":"${url.host}"}}"""
            "/library/sections" -> """{"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"Movies"}]}}"""
            else -> """{"MediaContainer":{}}"""
        }
        Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(status ?: 200).message("M")
            .body(body.toResponseBody("application/json".toMediaType())).build()
    }

    private fun resource(name: String, owned: Boolean, accessToken: String): String {
        val host = name.lowercase()
        return """{"name":"$name","product":"Plex Media Server","provides":"server","clientIdentifier":"$host","owned":$owned,"accessToken":"$accessToken",
            "connections":[{"protocol":"http","address":"$host","port":80,"uri":"http://$host","local":true,"relay":false}]}"""
    }

    private val context = PlexContext(Endpoints.Emulator("http://plex"), ClientIdentity("c"))
    private val http = PlexHttp(OkHttpClient.Builder().addInterceptor(network).build(), context.identity)
    private val opener = AccountOpener(PlexAuth(context, http), Discovery(context, http), HomeLoader(LibraryClient(http), PlexSidebarPinsClient(context, http)))

    private fun open(preferred: String? = "haus") = runBlocking { opener.open("token", preferred) }

    private fun why(attempt: Attempt<OpenedAccount>) = (attempt as? Attempt.Failed)?.why ?: throw AssertionError("expected Failed, got $attempt")

    private fun serverOf(attempt: Attempt<OpenedAccount>) = (attempt as? Attempt.Opened)?.value?.server?.name ?: throw AssertionError("expected Opened, got $attempt")

    @Test
    fun `a server that is off is waited for, and another that answers is only offered`() {
        assertEquals("Haus", serverOf(open()))
        failing["haus"] = OFF
        val unreached = why(open())
        assertEquals(ReachWhy.Server to "Haus", unreached.why to unreached.server?.name)
        assertEquals("Cabin", unreached.other?.name)
        assertEquals("Cabin", serverOf(open("cabin")))
        assertEquals("a server that has left the account gives way", "Cabin", serverOf(open("gone")))
        failing.clear()
        assertEquals("back", "Haus", serverOf(open()))
    }

    @Test
    fun `the app opens with an odd server and a server with an odd address in the list`() {
        before = """{"odd":true},7,null,{"name":"Attic","provides":"server","clientIdentifier":"attic","product":null,"connections":[{"port":"x"}]},"""
        assertEquals("Haus", serverOf(open()))
    }

    @Test
    fun `an error from the server or from plex tv keeps the sign-in`() {
        for ((host, expected) in listOf("haus" to ReachWhy.ServerError, "haus/library/sections" to ReachWhy.ServerError, "plex" to ReachWhy.PlexError)) {
            for (status in listOf(403, 500, 503)) {
                failing.clear()
                failing[host] = status
                assertEquals("$host $status", expected, why(open()).why)
            }
        }
        failing.clear()
        failing["plex"] = OFF
        assertEquals(ReachWhy.Plex, why(open()).why)
    }

    @Test
    fun `only a 401 from plex tv refuses the sign-in, whatever the server says of it`() {
        for (path in listOf("plex/api/v2/user", "plex/api/v2/resources")) {
            failing.clear()
            failing[path] = 401
            assertEquals(path, Attempt.Refused, open())
            failing["haus/library/sections"] = 401
            assertEquals(path, Attempt.Refused, open())
        }
        failing.clear()
        failing["haus/identity"] = 401
        assertEquals("whatever sits at the server's address", ReachWhy.ServerError, why(open()).why)
    }

    @Test
    fun `a server that refuses its access token opens with the new one that plex tv has`() {
        accessToken = { asked -> if (asked == 0) "old" else "new" }
        known = "new"
        assertEquals("Haus", serverOf(open()))
    }

    @Test
    fun `a server that goes on refusing keeps the sign-in, and says so`() {
        known = "none of these"
        val unreached = why(open())
        assertEquals(ReachWhy.Refused to "Haus", unreached.why to unreached.server?.name)
        assertEquals("Cabin", unreached.other?.name)
    }

    @Test
    fun `a server that refuses while plex tv does not answer is plex tv's to explain`() {
        known = "none of these"
        onRefused = { failing["plex"] = OFF }
        assertEquals(ReachWhy.Plex, why(open()).why)
    }

    @Test
    fun `with every server off the first one is waited for and none is offered`() {
        failing["haus"] = OFF
        failing["cabin"] = OFF
        val unreached = why(open(preferred = null))
        assertEquals("Haus", unreached.server?.name)
        assertNull(unreached.other)
        assertEquals(listOf("Haus", "Cabin"), unreached.servers.map { it.name })
    }

    @Test
    fun `the ways on follow one order, with downloads and another server when there are any`() {
        failing["haus"] = OFF
        val state = Reaching("Haus", "Augie", why(open()))
        fun ways(state: Reaching, profiles: Int = 1, hasDownloads: Boolean = false, homeBlocked: Boolean = false) = reachWays(state, profiles, hasDownloads, homeBlocked).map { it.items }
        assertEquals(listOf(listOf("again", "other"), listOf("servers", "profiles", "offline", "sign-out")), ways(state, profiles = 2, hasDownloads = true))
        assertEquals(listOf(listOf("again"), listOf("servers", "sign-out")), ways(Reaching(slow = true), homeBlocked = true))
        assertEquals(listOf(listOf("again", "allow"), listOf("servers", "sign-out")), ways(Reaching(failure = Unreached(ReachWhy.Server)), homeBlocked = true))
        assertEquals(listOf(listOf("again"), listOf("profiles", "sign-out")), ways(Reaching(failure = Unreached(ReachWhy.NoServers)), profiles = 2))
        val cabin = ServerChoice("cabin", "Cabin", reachable = true)
        assertEquals("Reachable", serverLine(cabin, null))
        assertEquals("Connecting to Cabin", serverLine(cabin, ServerPick("cabin", failed = false)))
        assertEquals("That server is not reachable from here either.", serverLine(cabin, ServerPick("cabin", failed = true)))
        assertEquals("Not reachable", serverLine(cabin.copy(reachable = false), ServerPick("haus", failed = true)))
    }

    private companion object {
        const val OFF = -1
    }
}
