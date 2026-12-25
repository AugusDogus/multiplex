package gg.multiplex.core

import gg.multiplex.core.auth.Pin
import gg.multiplex.core.auth.PinStatus
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.discovery.Candidate
import gg.multiplex.core.discovery.Connection
import gg.multiplex.core.discovery.ConnectionRanking
import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.discovery.Resource
import gg.multiplex.core.discovery.SchemePolicy
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.AudioQueue
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.RepeatMode
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.Viewport
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.resolveUrl
import gg.multiplex.core.net.SyncPlayFailure
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.SourceUri
import gg.multiplex.core.together.TogetherClient
import kotlinx.coroutines.test.runTest
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.SocketEffect
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class DiscoveryAuthPlaybackTest {
    private fun conn(uri: String, local: Boolean, relay: Boolean = false, ipv6: Boolean = false) =
        Connection(if (uri.startsWith("https")) "https" else "http", "addr", 32400, uri, local, relay, ipv6)

    private val resource = Resource(
        name = "Den",
        product = "Plex Media Server",
        provides = "server",
        clientIdentifier = "machine-1",
        connections = listOf(
            conn("https://relay.plex.direct:8443", local = false, relay = true),
            conn("http://192.168.1.2:32400", local = true),
            conn("https://remote.plex.direct:32400", local = false),
            conn("https://lan.plex.direct:32400", local = true),
            conn("https://lan6.plex.direct:32400", local = true, ipv6 = true),
        ),
    )

    @Test
    fun `https-only ranking orders local, remote, relay and refuses plain http`() {
        val candidates = ConnectionRanking.candidates(resource, SchemePolicy.HttpsOnly)
        val tried = candidates.filterIsInstance<Candidate.Try>().map { it.connection.uri }
        assertEquals(
            listOf("https://lan.plex.direct:32400", "https://lan6.plex.direct:32400", "https://remote.plex.direct:32400", "https://relay.plex.direct:8443"),
            tried,
        )
        assertEquals(listOf("http://192.168.1.2:32400"), candidates.filterIsInstance<Candidate.Refused>().map { it.uri })
    }

    @Test
    fun `emulator allows explicit LAN http unless the server requires https`() {
        val emulator = PlexContext(Endpoints.Emulator("http://127.0.0.1:32401"), ClientIdentity("c"))
        assertEquals(SchemePolicy.AllowExplicitLanHttp, ConnectionRanking.policyFor(emulator, resource))
        assertEquals(SchemePolicy.HttpsOnly, ConnectionRanking.policyFor(emulator, resource.copy(httpsRequired = true)))
        assertEquals(SchemePolicy.HttpsOnly, ConnectionRanking.policyFor(PlexContext(Endpoints.Live, ClientIdentity("c")), resource))
    }

    @Test
    fun `a PIN check that loses the network keeps the code, and gives up at the deadline`() = runTest {
        MockWebServer().use { server ->
            server.start()
            val dropped = MockResponse.Builder().onResponseStart(SocketEffect.CloseSocket()).build()
            server.enqueue(dropped)
            server.enqueue(MockResponse.Builder().body("""{"id":7,"code":"ABCD","authToken":"linked-token"}""").build())
            val base = server.url("/").toString().trimEnd('/')
            val context = PlexContext(Endpoints.Emulator(base), ClientIdentity("c"))
            var now = 0L
            val auth = PlexAuth(context, PlexHttp(OkHttpClient(), context.identity), clock = { now })
            assertEquals(PlexResult.ok("linked-token"), auth.waitForToken(7, intervalMs = 10, timeoutMs = 1_000))

            server.enqueue(dropped)
            now = 5_000
            assertTrue(auth.waitForToken(7, intervalMs = 10, timeoutMs = 0).errorOrNull() is PlexError.Network)
        }
    }

    @Test
    fun `connect rejects a machine ID mismatch and reports every attempt`() = runTest {
        MockWebServer().use { server ->
            server.start()
            server.enqueue(MockResponse.Builder().body("""{"MediaContainer":{"machineIdentifier":"imposter"}}""").build())
            val base = server.url("/").toString().trimEnd('/')
            val ctx = PlexContext(Endpoints.Emulator(base), ClientIdentity("c"))
            val local = Resource("Den", "Plex Media Server", "server", "machine-1", connections = listOf(Connection("http", "127.0.0.1", server.port, base, true, false)))
            val result = Discovery(ctx, PlexHttp(OkHttpClient(), ctx.identity)).connect(local, "token")
            val error = (result as PlexResult.Err).error
            assertTrue(error is PlexError.ServerUnreachable)
            assertTrue((error as PlexError.ServerUnreachable).attempts.single().outcome.startsWith("machine ID mismatch"))
        }
    }

    @Test
    fun `identity probes never carry a token and the next server is tried when the first is offline`() = runTest {
        MockWebServer().use { server ->
            server.start()
            server.enqueue(MockResponse.Builder().body("""{"MediaContainer":{"machineIdentifier":"machine-2"}}""").build())
            val base = server.url("/").toString().trimEnd('/')
            val ctx = PlexContext(Endpoints.Emulator(base), ClientIdentity("c"))
            val offline = Resource("Den", "Plex Media Server", "server", "machine-1", connections = listOf(Connection("http", "127.0.0.1", 1, "http://127.0.0.1:1", true, false)))
            val online = Resource("Attic", "Plex Media Server", "server", "machine-2", connections = listOf(Connection("http", "127.0.0.1", server.port, base, true, false)))
            val discovery = Discovery(ctx, PlexHttp(OkHttpClient(), ctx.identity))
            assertTrue(discovery.connect(offline, "token") is PlexResult.Err)
            val verified = (discovery.connect(online, "secret-token") as PlexResult.Ok).value
            assertEquals("machine-2", verified.machineIdentifier)
            assertEquals(null, server.takeRequest().headers["X-Plex-Token"])
        }
    }

    @Test
    fun `unauthenticated identity probes do not follow redirects to another server`() = runTest {
        MockWebServer().use { spoof ->
            spoof.start()
            spoof.enqueue(MockResponse.Builder().body("""{"MediaContainer":{"machineIdentifier":"machine-1"}}""").build())
            MockWebServer().use { server ->
                server.start()
                server.enqueue(MockResponse.Builder().code(302).addHeader("Location", spoof.url("/identity").toString()).build())
                val base = server.url("/").toString().trimEnd('/')
                val ctx = PlexContext(Endpoints.Emulator(base), ClientIdentity("c"))
                val local = Resource("Den", "Plex Media Server", "server", "machine-1", connections = listOf(Connection("http", "127.0.0.1", server.port, base, true, false)))
                assertTrue(Discovery(ctx, PlexHttp(OkHttpClient(), ctx.identity)).connect(local, "token") is PlexResult.Err)
                assertEquals(0, spoof.requestCount)
            }
        }
    }

    private fun syncplayUrl(endpoints: Endpoints, host: String?, port: Int? = null): PlexResult<String> {
        val ctx = PlexContext(endpoints, ClientIdentity("c"))
        return TogetherClient(ctx, PlexHttp(OkHttpClient(), ctx.identity)).syncplayUrl(Room("r", "t", syncplayHost = host, syncplayPort = port))
    }

    @Test
    fun `live SyncPlay hosts must be on plex tv and invalid syntax is a value`() {
        assertEquals(PlexResult.ok("wss://syncplay.plex.tv/ws"), syncplayUrl(Endpoints.Live, null))
        assertEquals(PlexResult.ok("wss://sp2.plex.tv:8443/ws"), syncplayUrl(Endpoints.Live, "sp2.plex.tv", 8443))
        listOf("evil.example", "plex.tv.evil.example", "evilplex.tv", "a b.plex.tv", "sp.plex.tv/x", "[::1", "").forEach { host ->
            val error = (syncplayUrl(Endpoints.Live, host) as PlexResult.Err).error
            assertEquals(host, SyncPlayFailure.UnsafeEndpoint, (error as PlexError.SyncPlay).reason)
        }
    }

    @Test
    fun `emulator SyncPlay must stay on the configured emulator origin`() {
        val emulator = Endpoints.Emulator("http://127.0.0.1:32401")
        assertEquals(PlexResult.ok("ws://127.0.0.1:32401/ws"), syncplayUrl(emulator, "127.0.0.1", 32401))
        assertTrue(syncplayUrl(emulator, "127.0.0.1", 9) is PlexResult.Err)
        assertTrue(syncplayUrl(emulator, "sp.plex.tv", 32401) is PlexResult.Err)
    }

    @Test
    fun `the advertised protocol field never upgrades a plain http uri`() {
        val lying = resource.copy(connections = listOf(Connection("https", "addr", 32400, "http://192.168.1.2:32400", true, false)))
        assertTrue(ConnectionRanking.candidates(lying, SchemePolicy.HttpsOnly).single() is Candidate.Refused)
    }

    @Test
    fun `authenticated urls stay on the verified origin`() {
        for (key in listOf("https://evil.example/x", "//evil.example/x", "/\\evil.example", "library/parts/1")) {
            assertTrue(key, resolveUrl("Load", server.uri, key).errorOrNull() is PlexError.UnsafeServerPath)
        }
        val ok = (resolveUrl("Load", server.uri, "/library/parts/1/file.m3u8?session=x") as PlexResult.Ok).value
        assertEquals("lan.plex.direct", ok.host)
        assertEquals("x", ok.queryParameter("session"))
        val evil = item("movie", "m3u8").let { it.copy(media = listOf(it.media.single().copy(parts = listOf(Part("//evil.example/x.m3u8", "m3u8"))))) }
        assertTrue(PlaybackPlanner.plan(identity, server, evil, { _, _, _ -> false }, 0, Viewport(1f, 1f)) is PlexResult.Err)
    }

    @Test
    fun `room source uris carry the library provider and only parse server-relative keys`() {
        val uri = SourceUri("abc", "/library/metadata/9")
        assertEquals("server://abc/com.plexapp.plugins.library/library/metadata/9", uri.toString())
        assertEquals(uri, SourceUri.parse(uri.toString()))
        assertEquals(SourceUri("abc", "/library/metadata/9"), SourceUri.parse("server://abc/library/metadata/9"))
        assertEquals(null, SourceUri.parse("server://abc//evil.example/x"))
    }

    @Test
    fun `pin status derives linked, pending and expired`() {
        assertEquals(PinStatus.Linked("tok"), Pin(1, "ABCD", "tok").status(0))
        assertEquals(PinStatus.Pending("ABCD"), Pin(1, "ABCD", null, "2030-01-01T00:00:00Z").status(0))
        assertEquals(PinStatus.Expired, Pin(1, "ABCD", "", "1970-01-01T00:00:01Z").status(5_000))
    }

    private val server = VerifiedServer("Den", "machine-1", "https://lan.plex.direct:32400", "secret", local = true, relay = false)
    private val identity = ClientIdentity("client-1")
    private fun item(type: String, container: String, duration: Long? = 60_000) = MediaItem(
        ratingKey = "1",
        key = "/library/metadata/1",
        type = type,
        title = "Item",
        duration = duration,
        media = listOf(MediaInfo(container = container, videoCodec = "hevc", parts = listOf(Part("/library/parts/1/file.$container", container)))),
    )

    @Test
    fun `transcode fallback always waits for segments`() {
        val plan = PlaybackPlanner.plan(identity, server, item("movie", "mkv"), { _, _, _ -> false }, 90_000, Viewport(1920f, 1080f))
        val hls = (plan as PlexResult.Ok).value as PlaybackIntent.Hls
        val url = hls.url.toHttpUrl()
        assertEquals("1", url.queryParameter("waitForSegments"))
        assertEquals("90", url.queryParameter("offset"))
        assertEquals("/video/:/transcode/universal/start.m3u8", url.encodedPath)
    }

    @Test
    fun `direct play when decoders support the file, image for photos, live channels skip offsets`() {
        val direct: DecoderSupport = DecoderSupport { _, _, _ -> true }
        assertTrue((PlaybackPlanner.plan(identity, server, item("movie", "mp4"), direct, 0, Viewport(1f, 1f)) as PlexResult.Ok).value is PlaybackIntent.Direct)
        assertTrue((PlaybackPlanner.plan(identity, server, item("photo", "jpeg"), direct, 0, Viewport(800f, 600f)) as PlexResult.Ok).value is PlaybackIntent.Image)
        val live = (PlaybackPlanner.plan(identity, server, item("channel", "m3u8", null), direct, 5_000, Viewport(1f, 1f)) as PlexResult.Ok).value as PlaybackIntent.Hls
        assertTrue(live.live)
        assertEquals(null, live.url.toHttpUrl().queryParameter("waitForSegments"))
    }

    @Test
    fun `all five media kinds map from plex section types`() {
        assertEquals(MediaKind.entries.toList(), listOf("movie", "show", "livetv", "artist", "photo").map { MediaKind.fromSectionType(it) })
    }

    @Test
    fun `epg layout clips airings to the window in slot units`() {
        val start = EpgGrid.slotStart(1_000_000_000L, 30)
        val airing = EpgAiring("a", "ch1", "News", start - 15 * 60_000, start + 45 * 60_000, true, null)
        val cell = EpgGrid.layout(listOf(airing), start, start + 120 * 60_000, 30).getValue("ch1").single()
        assertEquals(0f, cell.startSlot)
        assertEquals(1.5f, cell.spanSlots)
    }

    @Test
    fun `audio queue honours repeat modes`() {
        val tracks = listOf(item("track", "flac"), item("track", "flac").copy(ratingKey = "2"))
        val queue = AudioQueue(tracks, 1)
        assertEquals(null, queue.next(userInitiated = false))
        assertEquals(0, queue.copy(repeat = RepeatMode.All).next(false)?.index)
        assertEquals(1, queue.copy(repeat = RepeatMode.One).next(false)?.index)
        assertEquals(0, queue.copy(repeat = RepeatMode.One).copy(index = 0).next(userInitiated = true)?.index?.minus(1))
    }
}
