package gg.multiplex.android

import gg.multiplex.core.account.PlexSidebarPinsClient
import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.KeptAnswers
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.valueOrNull
import gg.multiplex.core.reach.LastVisit
import gg.multiplex.core.reach.Servers
import java.nio.file.Files
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.cancel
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

    private fun liveTv() = runBlocking { withTimeout(10_000) { loader.liveTv(server) } }

    private fun parts(result: PlexResult<HomeParts>): HomeParts = result.valueOrNull() ?: throw AssertionError("expected Ok, got $result")

    @Test
    fun `every part is asked for before any has answered, and Live TV is not`() {
        val first = setOf(PINS, SECTIONS, HUBS, RESUME)
        first.forEach { waiting[it] = first }
        val parts = parts(load())
        assertEquals(listOf("1"), parts.libraries.map { it.section.key })
        assertEquals(listOf("New"), parts.hubs?.valueOrNull()?.map { it.title })
        assertEquals(listOf("7"), parts.continueWatching?.valueOrNull()?.map { it.ratingKey })
        assertEquals("nothing is asked for twice", first.sorted(), requests.sorted())
        assertNull(parts.rest)
    }

    @Test
    fun `a part that is much slower than the others is left out, and comes along later`() {
        waiting[HUBS] = setOf("the rest")
        val parts = parts(load())
        assertEquals(listOf("7"), parts.continueWatching?.valueOrNull()?.map { it.ratingKey })
        assertNull(parts.hubs)
        requests += "the rest"
        val rest = runBlocking { withTimeout(5_000) { parts.rest?.await() } }
        assertEquals(listOf("New"), rest?.hubs?.valueOrNull()?.map { it.title })
    }

    @Test
    fun `a watch change during a slow load is not undone by the older answer`() {
        waiting[PINS] = setOf("the rest")
        var changes = 0
        val parts = parts(load { changes++ })
        assertNull("it is from before the change", parts.continueWatching)
        requests += "the rest"
        val rest = runBlocking { withTimeout(5_000) { parts.rest?.await() } }
        assertEquals(listOf("7"), rest?.continueWatching?.valueOrNull()?.map { it.ratingKey })
        assertEquals("asked again", 2, requests.count { it == RESUME })
    }

    @Test
    fun `Home waits for its first row, however long that takes`() {
        bodies[RESUME] = """{"MediaContainer":{}}"""
        waiting[HUBS] = setOf("the rest")
        val parts = runBlocking {
            val load = async(Dispatchers.Default) { loader.load(session, server) { 0 } }
            delay(2_000)
            assertTrue("there is nothing to show yet", load.isActive)
            requests += "the rest"
            withTimeout(5_000) { parts(load.await()) }
        }
        assertEquals(listOf("New"), parts.hubs?.valueOrNull()?.map { it.title })
    }

    @Test
    fun `the last Home opens with its first rows, and the others follow without a server`() {
        val folder = Files.createTempDirectory("answers").toFile()
        bodies[HUBS] = """{"MediaContainer":{"Hub":[${(1..9).joinToString(",") { """{"hubIdentifier":"h$it","type":"movie","title":"Row $it","Metadata":[${item("$it")}]}""" }}]}}"""
        runBlocking {
            val disk = CoroutineScope(Dispatchers.IO)
            val loader = HomeLoader(LibraryClient(http, Servers(), KeptAnswers(folder, disk)), PlexSidebarPinsClient(context, http))
            val hubs = parts(loader.load(session, server) { 0 }).hubs?.valueOrNull().orEmpty()
            withTimeout(5_000) { while (folder.walk().count { it.isFile && it.extension != "tmp" } < 3) delay(5) }
            requests.clear()
            val visit = LastVisit(session.user, server.copy(accessToken = ""), listOf(server), SidebarPins.Empty, rows = hubs.take(2))
            val kept = loader.kept(visit)
            assertEquals(listOf("Row 1", "Row 2"), kept?.hubs?.valueOrNull()?.map { it.title })
            assertEquals(listOf("7"), kept?.continueWatching?.valueOrNull()?.map { it.ratingKey })
            assertEquals(hubs, withTimeout(5_000) { kept?.rest?.await() }?.hubs?.valueOrNull())
            assertEquals("what an older version saved has no rows of its own", hubs, loader.kept(visit.copy(rows = emptyList()))?.hubs?.valueOrNull())
            assertEquals(emptyList<String>(), requests)
            disk.cancel()
        }
        folder.deleteRecursively()
    }

    @Test
    fun `the guide is asked for along with the channels`() {
        setOf(CHANNELS, GUIDE).forEach { waiting[it] = setOf(CHANNELS, GUIDE) }
        val tv = liveTv().liveTv
        assertEquals(1, tv?.channels?.size)
        assertEquals(1, tv?.guide?.size)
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
        assertEquals(listOf("5"), parts.hubs?.valueOrNull()?.flatMap { it.items }?.map { it.ratingKey })
        assertEquals(listOf("7"), parts.continueWatching?.valueOrNull()?.map { it.ratingKey })
        assertEquals(listOf("c1"), liveTv().liveTv?.channels?.map { it.id })
    }

    @Test
    fun `without a DVR there is no Live TV and no error`() {
        failing[DVRS] = 403
        assertEquals(LiveTvLoad(null), liveTv())
        assertTrue(CHANNELS !in requests && GUIDE !in requests)
    }

    @Test
    fun `only a server that answers has no Live TV, and one that fails once says nothing`() {
        for (status in listOf(401, 500, 503)) {
            failing[DVRS] = status
            assertEquals("$status", LiveTvLoad(null, isAnswered = false), liveTv())
        }
        failing.clear()
        failing[CHANNELS] = 500
        assertEquals("channels that fail", false, liveTv().isAnswered)
        failing.clear()
        assertEquals(true, liveTv().isAnswered)
        bodies[DVRS] = """{"MediaContainer":{}}"""
        assertEquals("no tuner", LiveTvLoad(null), liveTv())
    }

    @Test
    fun `failed channels stay silent, and a failed guide says so beside its channels`() {
        failing[CHANNELS] = 500
        val quiet = liveTv()
        assertEquals(emptyList<Any>(), quiet.liveTv?.channels)
        assertEquals(1, quiet.liveTv?.guide?.size)
        assertNull(quiet.guideError)
        failing.clear()
        failing[GUIDE] = 500
        val loud = liveTv()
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
        val all = setOf(PINS, SECTIONS, HUBS, RESUME)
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
