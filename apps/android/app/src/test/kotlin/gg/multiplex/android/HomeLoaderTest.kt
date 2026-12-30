package gg.multiplex.android

import gg.multiplex.core.account.PlexSidebarPinsClient
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.valueOrNull
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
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
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CopyOnWriteArrayList

/** Home's parts load side by side, and fail as they did one after another: only the libraries can keep it from opening. */
class HomeLoaderTest {
    private val requests = CopyOnWriteArrayList<String>()
    private val cancelled = CopyOnWriteArrayList<String>()

    /** Paths answered with this status instead of 200. */
    private val failing = ConcurrentHashMap<String, Int>()

    /** Paths that do not answer until every path they wait for has been asked for. */
    private val waiting = ConcurrentHashMap<String, Set<String>>()

    private val bodies = mutableMapOf(
        PINS to """{"settings":[]}""",
        SECTIONS to """{"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"Movies"}]}}""",
        HUBS to """{"MediaContainer":{"Hub":[{"hubIdentifier":"h","type":"movie","title":"New","Metadata":[${item("5")}]}]}}""",
        RESUME to """{"MediaContainer":{"Metadata":[${item("7")}]}}""",
        DVRS to """{"MediaContainer":{"Dvr":[{"key":"1","lineup":"l","epgIdentifier":"epg"}]}}""",
        CHANNELS to """{"MediaContainer":{"Channel":[{"key":"c1","title":"One"}]}}""",
        GUIDE to """{"MediaContainer":{"Metadata":[{"ratingKey":"a","key":"/a","type":"episode","title":"News","Media":[{"channelIdentifier":"c1","beginsAt":1,"endsAt":9999999999}]}]}}""",
    )

    private fun item(key: String) = """{"ratingKey":"$key","key":"/library/metadata/$key","type":"movie","title":"T$key"}"""

    private val network = Interceptor { chain ->
        val path = chain.request().url.encodedPath
        requests += path
        val deadline = System.nanoTime() + 5_000_000_000
        while (!requests.containsAll(waiting[path].orEmpty())) {
            if (chain.call().isCanceled()) {
                cancelled += path
                throw IOException("Canceled")
            }
            if (System.nanoTime() > deadline) throw IOException("$path waited for ${waiting[path]}, saw $requests")
            Thread.sleep(2)
        }
        Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(failing[path] ?: 200).message("M")
            .body(bodies.getValue(path).toResponseBody("application/json".toMediaType())).build()
    }

    private val context = PlexContext(Endpoints.Emulator("http://plex.test"), ClientIdentity("c"))
    private val http = PlexHttp(OkHttpClient.Builder().addInterceptor(network).build(), context.identity)
    private val loader = HomeLoader(LibraryClient(http), PlexSidebarPinsClient(context, http))
    private val session = Session(PlexUser(1, "u", "owner", "Owner"), "token")
    private val server = VerifiedServer("Den", "m", "http://pms.test", "secret", local = true, relay = false)

    private fun load(watchChanges: () -> Int = { 0 }) = runBlocking { withTimeout(10_000) { loader.load(session, server, watchChanges) } }

    private fun parts(result: PlexResult<HomeParts>): HomeParts = result.valueOrNull() ?: throw AssertionError("expected Ok, got $result")

    @Test
    fun `every part is asked for before any has answered, and the guide with the channels`() {
        val first = setOf(PINS, SECTIONS, HUBS, RESUME, DVRS)
        first.forEach { waiting[it] = first }
        setOf(CHANNELS, GUIDE).forEach { waiting[it] = setOf(CHANNELS, GUIDE) }
        val parts = parts(load())
        assertEquals(listOf("1"), parts.libraries.map { it.section.key })
        assertEquals(listOf("New"), parts.hubs.valueOrNull()?.map { it.title })
        assertEquals(listOf("7"), parts.continueWatching.valueOrNull()?.map { it.ratingKey })
        assertEquals(1, parts.liveTv.liveTv?.channels?.size)
        assertEquals(1, parts.liveTv.liveTv?.guide?.size)
        assertEquals(bodies.keys, requests.toSet())
        assertEquals("nothing is asked for twice", bodies.size, requests.size)
    }

    @Test
    fun `libraries that fail end the load at once and cancel the rest`() {
        failing[SECTIONS] = 500
        waiting[SECTIONS] = setOf(HUBS)
        waiting[HUBS] = setOf("never")
        assertEquals(500, (load().errorOrNull() as? PlexError.Http)?.status)
        runBlocking { withTimeout(5_000) { while (HUBS !in cancelled) delay(5) } }
    }

    @Test
    fun `an optional part that fails costs only itself`() {
        for (path in listOf(PINS, HUBS, RESUME)) {
            failing.clear()
            failing[path] = 500
            val parts = parts(load())
            val failed = mapOf(PINS to parts.pins, HUBS to parts.hubs, RESUME to parts.continueWatching).filterValues { it is PlexResult.Err }
            assertEquals(setOf(path), failed.keys)
            assertNull(parts.liveTv.guideError)
        }
    }

    @Test
    fun `the app opens with an odd library, film, row, recorder and channel among the others`() {
        val odd = """{"odd":true},7,null"""
        bodies[SECTIONS] = """{"MediaContainer":{"Directory":[$odd,{"key":"1","type":"movie","title":"Movies","agent":7},{"key":2,"type":"show","title":"No key"}]}}"""
        bodies[HUBS] = """{"MediaContainer":{"Hub":[$odd,{"hubIdentifier":7,"title":"New","Metadata":[$odd,${item("5").dropLast(1)},"year":"soon"}]}]}}"""
        bodies[RESUME] = """{"MediaContainer":{"Metadata":[$odd,${item("7")}]}}"""
        bodies[DVRS] = """{"MediaContainer":{"Dvr":[$odd,{"key":"1","lineup":"l","epgIdentifier":"epg"}]}}"""
        bodies[CHANNELS] = """{"MediaContainer":{"Channel":[$odd,{"key":"c1","title":"One","vcn":{}}]}}"""
        val parts = parts(load())
        assertEquals(listOf("1"), parts.libraries.map { it.section.key })
        assertEquals(listOf("5"), parts.hubs.valueOrNull()?.flatMap { it.items }?.map { it.ratingKey })
        assertEquals(listOf("7"), parts.continueWatching.valueOrNull()?.map { it.ratingKey })
        assertEquals(listOf("c1"), parts.liveTv.liveTv?.channels?.map { it.id })
    }

    @Test
    fun `without a DVR there is no Live TV and no error`() {
        failing[DVRS] = 403
        assertEquals(LiveTvLoad(null), parts(load()).liveTv)
        assertTrue(CHANNELS !in requests && GUIDE !in requests)
    }

    @Test
    fun `failed channels stay silent, and a failed guide says so beside its channels`() {
        failing[CHANNELS] = 500
        val quiet = parts(load()).liveTv
        assertEquals(emptyList<Any>(), quiet.liveTv?.channels)
        assertEquals(1, quiet.liveTv?.guide?.size)
        assertNull(quiet.guideError)
        failing.clear()
        failing[GUIDE] = 500
        val loud = parts(load()).liveTv
        assertEquals(1, loud.liveTv?.channels?.size)
        assertEquals(500, (loud.guideError as? PlexError.Http)?.status)
    }

    @Test
    fun `a watch change confirmed during the load asks for Continue Watching again`() {
        assertEquals(1, requests.also { load() }.count { it == RESUME })
        requests.clear()
        var changes = 0
        load { changes++ }
        assertEquals(2, requests.count { it == RESUME })
        assertEquals("only after everything else", RESUME, requests.last())
    }

    @Test
    fun `cancelling the load cancels what it asked for`() = runBlocking {
        val all = setOf(PINS, SECTIONS, HUBS, RESUME, DVRS)
        all.forEach { waiting[it] = setOf("never") }
        val started = CompletableDeferred<Unit>()
        val load = async(Dispatchers.Default) { started.complete(Unit); loader.load(session, server) { 0 } }
        started.await()
        withTimeout(5_000) { while (!requests.containsAll(all)) delay(5) }
        load.cancelAndJoin()
        withTimeout(5_000) { while (cancelled.toSet() != all) delay(5) }
    }

    private companion object {
        const val PINS = "/api/v2/user"
        const val SECTIONS = "/library/sections"
        const val HUBS = "/hubs"
        const val RESUME = "/hubs/continueWatching"
        const val DVRS = "/livetv/dvrs"
        const val CHANNELS = "/livetv/epg/channels"
        const val GUIDE = "/epg/grid"
    }
}
