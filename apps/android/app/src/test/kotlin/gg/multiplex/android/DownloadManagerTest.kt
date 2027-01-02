package gg.multiplex.android

import gg.multiplex.android.downloads.DownloadAccount
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadNotices
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.DownloadState.Waiting.Why
import gg.multiplex.android.downloads.Outlook
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.DownloadFailure
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.DownloadRecord
import gg.multiplex.core.offline.DownloadTicket
import gg.multiplex.core.offline.OfflineConversions
import gg.multiplex.core.offline.OfflineScope
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.MediaTrack
import java.io.File
import java.nio.file.Files
import java.util.concurrent.CopyOnWriteArrayList
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import mockwebserver3.SocketEffect
import okhttp3.OkHttpClient
import okio.Buffer
import org.junit.After
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

/** Downloads against a server that breaks files off, as Plex does whenever something the account played stops. */
class DownloadManagerTest {
    private val root: File = Files.createTempDirectory("downloads").toFile()
    private val pms = MockWebServer()
    private val asked = CopyOnWriteArrayList<RecordedRequest>()
    private val scopes = mutableListOf<CoroutineScope>()
    private val online = MutableStateFlow(true)
    private var profile: String? = "owner"
    private var plays = true

    /** What the server has, and how it sends it. */
    private var bytes = ByteArray(1_200_000) { (it * 31 % 251).toByte() }
    private var etag: String? = "\"v1\""
    private var date: String? = "Mon, 28 Dec 2026 10:00:00 GMT"
    private var breaks = 0
    private var ranges = true
    private var refusal: Int? = null

    /** What the server says of the conversion the next time it is asked, if not that it is ready. */
    private var queueItem: Pair<String, Int>? = null

    private val owner = OfflineScope("owner", "server-a")
    private val key = owner.key("42")
    private fun item(id: String, container: String = "mkv") = MediaItem(
        ratingKey = id, key = "/library/metadata/$id", type = "movie", title = "Film $id",
        media = listOf(MediaInfo(container = container, parts = listOf(Part(key = "/library/parts/$id/file.$container", container = container)))),
    )

    private val decoders = object : DecoderSupport {
        override fun supportsAudio(codec: String) = plays
        override fun supportsVideo(media: MediaInfo) = plays
        override fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo) = plays
    }

    @Before
    fun serve() {
        pms.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                asked += request
                val path = request.url.encodedPath
                val answer = MockResponse.Builder()
                return when {
                    path == "/downloadQueue" -> answer.body("""{"MediaContainer":{"DownloadQueue":[{"id":2}]}}""").build()
                    path == "/downloadQueue/2/add" -> answer.body("""{"MediaContainer":{"AddedQueueItems":[{"id":20}]}}""").build()
                    path == "/downloadQueue/2/items/20" && queueItem != null && request.method == "GET" -> queueItem?.also { queueItem = null }.let { answer.code(it?.second ?: 200).body(it?.first.orEmpty()).build() }
                    path == "/downloadQueue/2/items/20" -> answer.body("""{"MediaContainer":{"DownloadQueueItem":[{"status":"available"}]}}""").build()
                    else -> refusal?.let { answer.code(it).build() } ?: file(request)
                }
            }
        }
        pms.start()
    }

    private fun file(request: RecordedRequest): MockResponse {
        val answer = MockResponse.Builder()
        etag?.let { answer.addHeader("ETag", it) }
        date?.let { answer.addHeader("Last-Modified", it) }
        // A real server ignores `If-Range`: it sends the rest of whatever file is there now.
        val from = request.headers["Range"]?.removePrefix("bytes=")?.removeSuffix("-")?.toInt()?.takeIf { ranges }
        if (from != null) answer.code(206).addHeader("Content-Range", "bytes $from-${bytes.size - 1}/${bytes.size}")
        answer.body(Buffer().write(bytes, from ?: 0, bytes.size - (from ?: 0)))
        if (breaks > 0) {
            breaks--
            answer.onResponseBody(SocketEffect.ShutdownConnection)
        }
        return answer.build()
    }

    @After
    fun clean() {
        scopes.forEach { it.cancel() }
        pms.close()
        root.deleteRecursively()
    }

    /** The app, started once. */
    private fun app(pauses: List<Long> = listOf(0, 1, 1, 1, 20), room: Long = Long.MAX_VALUE): DownloadManager {
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default).also { scopes += it }
        val account = object : DownloadAccount {
            override val profileUuid get() = profile
            override suspend fun server(machineIdentifier: String) =
                PlexResult.ok(VerifiedServer("Den", machineIdentifier, pms.url("/").toString().removeSuffix("/"), "secret", local = true, relay = false))
            override fun forgetServers() = Unit
        }
        val conversions = OfflineConversions(PlexHttp(OkHttpClient(), ClientIdentity("device")))
        return DownloadManager(root, OkHttpClient(), scope, account, online, conversions, decoders, pausesMs = pauses, room = { room })
    }

    private fun check(block: suspend () -> Unit) = runBlocking { withTimeout(20_000) { block() } }

    private suspend inline fun <reified T : DownloadState> DownloadManager.until(key: DownloadKey, crossinline that: (T) -> Boolean = { true }): T =
        states.first { all -> all[key].let { it is T && that(it) } }[key] as T

    private fun files() = root.walk().filter { it.isFile }.map { it.relativeTo(root).path }.toSortedSet().toList()
    private fun ranges() = asked.filter { it.url.encodedPath.startsWith("/library/parts") }.map { it.headers["Range"] }

    /** An app that ends with half of the film here. */
    private suspend fun halfway(): Long {
        refusal = null
        breaks = Int.MAX_VALUE
        val app = app(pauses = listOf(60_000))
        app.start(key, "Den", item("42"))
        val part = File(root, "owner/server-a/42.mkv.part")
        while (part.length() == 0L || app.outlook.value != Outlook.Stuck) delay(10)
        scopes.forEach { it.cancel() }
        breaks = 0
        asked.clear()
        return part.length().also { assertTrue("$it", it in 1 until bytes.size) }
    }

    @Test
    fun `a file broken off again and again arrives whole, each time from the byte it was at`() = check {
        breaks = 3
        val app = app()
        app.start(key, "Den", item("42"))
        val done = app.until<DownloadState.Done>(key)
        assertArrayEquals(bytes, done.file.readBytes())
        val starts = ranges()
        assertNull(starts.first())
        assertEquals("one for each break and the last", 4, starts.size)
        assertEquals("never back to the start", starts.drop(1).sortedBy { it?.filter(Char::isDigit)?.toLong() }, starts.drop(1))
        assertTrue(asked.drop(1).all { it.headers["If-Range"] == "\"v1\"" })
        assertEquals(listOf("owner/server-a/42.json", "owner/server-a/42.mkv"), files())
    }

    @Test
    fun `after a restart of the app it goes on from the same byte, and nothing on disk holds the token`() = check {
        val kept = halfway()
        val ticket = File(root, "owner/server-a/42.ticket").readText()
        assertFalse(ticket, "secret" in ticket || "http" in ticket)
        val app = app()
        app.restore().join()
        assertEquals(DownloadState.Waiting(Why.Turn, kept, bytes.size.toLong()), app.states.value[key])
        app.work()
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
        assertEquals(listOf<String?>("bytes=$kept-"), ranges())
    }

    /** What is on disk of the film. */
    private val part = File(root, "owner/server-a/42.mkv.part")
    private val media = File(root, "owner/server-a/42.mkv")
    private val record = File(root, "owner/server-a/42.json")
    private val waiting = File(root, "owner/server-a/42.ticket")

    /** The power went while the film was being finished: all of it is here, and the ticket is not gone yet. */
    private suspend fun cutWhileFinishing() {
        halfway()
        part.writeBytes(bytes)
        val ticket = PlexJson.decodeFromString(DownloadTicket.serializer(), waiting.readText())
        waiting.writeText(PlexJson.encodeToString(DownloadTicket.serializer(), ticket.copy(safeBytes = bytes.size.toLong())))
        online.value = false
    }

    private suspend fun isThere() {
        val app = app()
        app.restore().join()
        assertArrayEquals(bytes, app.local(key)?.file?.readBytes())
        assertTrue("without asking the server", asked.isEmpty())
        assertEquals(listOf("owner/server-a/42.json", "owner/server-a/42.mkv"), files())
        val later = app()
        later.restore().join()
        assertEquals("Film 42", later.local(key)?.item?.title)
    }

    @Test
    fun `after a power cut a film whose record is empty, torn or missing is there and plays`() = check {
        for (left in listOf("", "{\"key\":{\"profileUuid\":\"ow", null)) {
            online.value = true
            cutWhileFinishing()
            part.renameTo(media)
            if (left == null) record.delete() else record.writeText(left)
            isThere()
            app().delete(key)
        }
    }

    @Test
    fun `after a power cut a film whose record came first is there and plays`() = check {
        cutWhileFinishing()
        record.writeText(PlexJson.encodeToString(DownloadRecord.serializer(), DownloadRecord(key, "Den", item("42"))))
        isThere()
    }

    @Test
    fun `after a power cut nothing is taken for the film that never reached the disk`() = check {
        val safe = halfway()
        part.appendBytes(ByteArray(bytes.size - safe.toInt()))
        val app = app()
        app.restore().join()
        assertEquals(DownloadState.Waiting(Why.Turn, safe, bytes.size.toLong()), app.states.value[key])
        app.work()
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
        assertEquals(listOf<String?>("bytes=$safe-"), ranges())
    }

    @Test
    fun `a ticket torn while it was written again leaves the one before`() = check {
        val kept = halfway()
        File(root, "owner/server-a/42.ticket.tmp").writeText("{\"record\":")
        val app = app()
        app.work()
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
        assertEquals(listOf<String?>("bytes=$kept-"), ranges())
        assertEquals(listOf("owner/server-a/42.json", "owner/server-a/42.mkv"), files())
    }

    @Test
    fun `a film is not finished before its record is on disk`() = check {
        record.mkdirs()
        val app = app()
        app.start(key, "Den", item("42"))
        app.until<DownloadState.Failed>(key)
        assertTrue(waiting.isFile)
        assertArrayEquals(bytes, part.readBytes())
        record.delete()
        online.value = false
        asked.clear()
        isThere()
    }

    /** The rest that the server sends is of another file, so nothing of the first may be left. */
    private suspend fun startsOver(change: () -> Unit) {
        halfway()
        bytes = ByteArray(bytes.size) { 7 }
        change()
        val app = app()
        app.work()
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
        assertEquals("the rest is refused, then all of it asked for", listOf(true, false), ranges().map { it != null })
    }

    @Test
    fun `another file of the same size starts over`() = check { startsOver { etag = "\"v2\"" } }

    @Test
    fun `another file of another size starts over`() = check {
        startsOver {
            bytes = ByteArray(900_000) { 7 }
            etag = "\"v2\""
        }
    }

    @Test
    fun `a file whose ETag is gone starts over`() = check { startsOver { etag = null } }

    @Test
    fun `a file with another date starts over, though its ETag is the same`() = check { startsOver { date = "Tue, 29 Dec 2026 10:00:00 GMT" } }

    @Test
    fun `a file with only a date, and another one now, starts over`() = check {
        etag = null
        startsOver { date = "Tue, 29 Dec 2026 10:00:00 GMT" }
    }

    @Test
    fun `an answer may leave out the date when the ETag is the same`() = check {
        val kept = halfway()
        date = null
        val app = app()
        app.work()
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
        assertEquals(listOf<String?>("bytes=$kept-"), ranges())
    }

    @Test
    fun `a server without ETag or date is held to the size`() = check {
        etag = null
        date = null
        halfway()
        bytes = ByteArray(1_300_000) { 7 }
        val app = app()
        app.work()
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
        assertEquals("the rest is refused, then all of it asked for", 2, ranges().size)
    }

    @Test
    fun `without a network it waits, and goes on once there is one`() = check {
        online.value = false
        val app = app()
        app.start(key, "Den", item("42"))
        app.until<DownloadState.Waiting>(key) { it.why == Why.Network }
        assertTrue(asked.isEmpty())
        online.value = true
        app.until<DownloadState.Done>(key)
    }

    @Test
    fun `a server that is gone leaves it waiting, not failed, and it goes on by itself`() = check {
        refusal = 503
        val app = app()
        app.start(key, "Den", item("42"))
        app.until<DownloadState.Waiting>(key) { it.why == Why.Server }
        refusal = null
        app.until<DownloadState.Done>(key)
    }

    @Test
    fun `once the server sends one again, the others wait for their turn only`() = check {
        refusal = 503
        val app = app(pauses = listOf(0, 0, 0, 0, 400, 60_000))
        val other = owner.key("7")
        app.start(key, "Den", item("42"))
        app.start(other, "Den", item("7"))
        for (each in listOf(key, other)) app.until<DownloadState.Waiting>(each) { it.why == Why.Server }
        refusal = null
        app.until<DownloadState.Done>(key)
        app.until<DownloadState.Done>(other)
    }

    @Test
    fun `a refused download says so, and trying again goes on`() = check {
        refusal = 404
        val app = app()
        app.start(key, "Den", item("42"))
        val failed = app.until<DownloadState.Failed>(key)
        assertEquals("HTTP 404", failed.error.details)
        assertFalse(failed.error.message, "404" in failed.error.message || "secret" in failed.error.message)
        val later = app()
        later.restore().join()
        assertTrue("it is still there after a restart", later.states.value[key] is DownloadState.Failed)
        refusal = null
        later.start(key, "Den", item("42"))
        later.until<DownloadState.Done>(key)
    }

    @Test
    fun `trying again finds a file that has another address now, and takes nothing of the first`() = check {
        halfway()
        refusal = 404
        val app = app()
        app.work()
        app.until<DownloadState.Failed>(key)
        refusal = null
        bytes = ByteArray(bytes.size) { 7 }
        asked.clear()
        val moved = item("42").let { film -> film.copy(media = film.media.map { it.copy(parts = listOf(Part(key = "/library/parts/43/file.mp4", container = "mp4"))) }) }
        app.start(key, "Den", moved)
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
        assertEquals(listOf("/library/parts/43/file.mp4"), asked.map { it.url.encodedPath })
        assertNull(asked.single().headers["Range"])
        assertEquals("nothing of the first is left", 2, files().size)
    }

    private fun sized(id: String, size: Long?) = item(id).let { it.copy(media = it.media.map { media -> media.copy(parts = media.parts.map { part -> part.copy(size = size) }) }) }

    @Test
    fun `a season that does not fit is known before it starts, with what waits already`() = check {
        online.value = false
        val app = app(room = 1_000)
        val season = listOf(sized("1", 400), sized("2", 400), sized("3", null))
        assertNull(app.shortOfRoom(owner, season))
        app.start(owner.key("9"), "Den", sized("9", 300))
        assertEquals(800L to 700L, app.shortOfRoom(owner, season))
        assertNull("what is on its way is not counted twice", app.shortOfRoom(owner, listOf(sized("9", 300), sized("1", 400))))
        plays = false
        assertNull("nobody knows how large a converted copy will be", app.shortOfRoom(owner, season))
    }

    @Test
    fun `of several downloads only the last makes a sound`() {
        fun ticket(id: String, scope: OfflineScope = owner) = DownloadTicket(DownloadRecord(scope.key(id), "Den", item(id)), 0)
        val last = DownloadNotices.channel(key, emptyList())
        assertNotEquals("others wait", last, DownloadNotices.channel(key, listOf(ticket("43"))))
        assertEquals("one that stopped does not go on", last, DownloadNotices.channel(key, listOf(ticket("43").copy(failure = DownloadFailure("gone")))))
        assertEquals("nor does another profile's", last, DownloadNotices.channel(key, listOf(ticket("43", OfflineScope("guest", "server-a")))))
    }

    @Test
    fun `one runs at a time, in the order they were asked for`() = check {
        val app = app()
        val keys = listOf("42", "7", "9").map(owner::key)
        for (each in keys) app.start(each, "Den", item(each.ratingKey))
        for (each in keys) app.until<DownloadState.Done>(each)
        assertEquals(listOf("/library/parts/42/file.mkv", "/library/parts/7/file.mkv", "/library/parts/9/file.mkv"), asked.map { it.url.encodedPath })
        app.outlook.first { it == Outlook.Idle }
        assertTrue(app.tickets.value.isEmpty())
    }

    @Test
    fun `a converted file that breaks off is made anew by itself, and its first copy leaves the server`() = check {
        plays = false
        ranges = false
        breaks = 1
        val app = app()
        app.start(key, "Den", item("42"))
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
        assertEquals("converted anew", 2, asked.count { it.url.encodedPath == "/downloadQueue/2/add" })
        while (asked.count { it.method == "DELETE" && it.url.encodedPath == "/downloadQueue/2/items/20" } < 2) delay(10)
        assertEquals("nothing of the first is left", 2, files().size)
    }

    @Test
    fun `a converted file that always breaks off is not made anew forever`() = check {
        plays = false
        ranges = false
        breaks = 1_000
        val app = app()
        app.start(key, "Den", item("42"))
        val failed = app.until<DownloadState.Failed>(key)
        assertTrue(failed.error.message, "Try again to start over" in failed.error.message)
        assertEquals(0, failed.keptBytes)
        assertEquals(4, asked.count { it.url.encodedPath == "/downloadQueue/2/add" })
        breaks = 0
        app.start(key, "Den", item("42"))
        assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
    }

    @Test
    fun `a server that restarted and forgot the copy is asked for another`() = check {
        plays = false
        for (forgets in listOf("""{"MediaContainer":{"DownloadQueueItem":[]}}""" to 200, "" to 404)) {
            queueItem = forgets
            asked.clear()
            val app = app()
            app.start(key, "Den", item("42"))
            assertArrayEquals(bytes, app.until<DownloadState.Done>(key).file.readBytes())
            assertEquals(2, asked.count { it.url.encodedPath == "/downloadQueue/2/add" })
            app.delete(key)
        }
    }

    @Test
    fun `a video that had to be encoded is encoded again, not copied as if it had been fine`() = check {
        plays = false
        ranges = false
        breaks = 1
        val app = app()
        val film = item("42").let { it.copy(media = it.media.map { media -> media.copy(videoCodec = "vc1") }) }
        app.start(key, "Den", film)
        app.until<DownloadState.Done>(key)
        val adds = asked.filter { it.url.encodedPath == "/downloadQueue/2/add" }
        assertEquals(listOf("0", "0"), adds.map { it.url.queryParameter("directStream") })
    }

    @Test
    fun `cancelling one whose server stopped sending is quick and leaves nothing`() = check {
        pms.dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest) = MockResponse.Builder().body(Buffer().write(ByteArray(4_000_000))).onResponseBody(SocketEffect.Stall).build()
        }
        val app = app()
        app.start(key, "Den", item("42"))
        app.until<DownloadState.Running>(key) { it.receivedBytes > 0 }
        delay(300)
        withTimeout(3_000) { app.delete(key) }
        assertNull(app.states.value[key])
        assertEquals(emptyList<String>(), files())
        val later = app()
        later.restore().join()
        assertTrue(later.states.value.isEmpty())
    }

    @Test
    fun `another profile neither runs nor loses what the first one started`() = check {
        val kept = halfway()
        profile = "kid"
        val app = app()
        app.work()
        app.outlook.first { it == Outlook.Idle }
        app.restore().join()
        assertTrue(asked.isEmpty())
        assertEquals(kept, File(root, "owner/server-a/42.mkv.part").length())
        profile = "owner"
        app.work()
        app.until<DownloadState.Done>(key)
    }

    @Test
    fun `a partial file without a ticket goes, and the same item of two profiles and servers stays apart`() = check {
        val orphan = File(root, "owner/server-a/7.mkv.part").apply { parentFile?.mkdirs() }.apply { writeText("half a film") }
        val other = OfflineScope("owner", "server-b").key("42")
        val app = app()
        app.start(key, "Den", item("42"))
        app.start(other, "Attic", item("42"))
        app.until<DownloadState.Done>(key)
        app.until<DownloadState.Done>(other)
        assertFalse(orphan.exists())
        app.delete(key)
        val later = app()
        later.restore().join()
        assertNull(later.local(key))
        assertEquals("Film 42", later.local(other)?.item?.title)
        assertEquals(listOf(other), DownloadManager.completed(later.states.value, "owner").map { it.record.key })
    }
}
