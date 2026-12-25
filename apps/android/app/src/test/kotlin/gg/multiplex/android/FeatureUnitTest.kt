package gg.multiplex.android

import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.ProgressQueueStore
import gg.multiplex.android.playback.PlayerTracks
import gg.multiplex.android.playback.TrackChoice
import gg.multiplex.android.playback.TrackLabels
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.playback.TrackRequest
import gg.multiplex.android.playback.TrackOption
import gg.multiplex.android.playback.TrackType
import gg.multiplex.android.ui.primitives.tileTitle
import gg.multiplex.android.ui.screens.PlayerSettings
import gg.multiplex.android.ui.screens.SettingsPane
import gg.multiplex.android.ui.screens.homeRows
import gg.multiplex.android.ui.screens.profileLabel
import gg.multiplex.android.ui.screens.qualityLabel
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.OfflineScope
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.ProgressAction
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.SocketEffect
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.file.Files

class FeatureUnitTest {
    private inline fun <reified T> expect(value: Any?): T = value as? T ?: throw AssertionError("expected ${T::class.simpleName}, got $value")

    // Deep links

    @Test
    fun `room deep links parse both the custom scheme and the verified app link`() {
        assertEquals("abc-123", RoomDeepLink.parse("multiplex://room/abc-123"))
        assertEquals("https://multiplex.gg/room/abc_123", RoomDeepLink.of("abc_123"))
        assertEquals("abc_123", RoomDeepLink.parse(RoomDeepLink.of("abc_123")))
        assertEquals("abc_123", RoomDeepLink.parse("https://multiplex.gg/r/abc_123"))
        assertEquals("abc_123", RoomDeepLink.parse("https://multiplex.gg/watch/abc_123?utm=x"))
        assertNull(RoomDeepLink.parse("https://multiplex.gg/watch/abc/extra"))
        assertNull(RoomDeepLink.parse("https://evil.example/watch/abc"))
        assertEquals("abc", RoomDeepLink.parse("https://MULTIPLEX.gg/r/abc?utm=x"))
        assertEquals("abc", RoomDeepLink.parse("multiplex://room/abc/"))
    }

    @Test
    fun `anything that is not exactly a room link is ignored`() {
        listOf(
            null,
            "",
            "multiplex://rooms/abc",
            "multiplex://room/",
            "multiplex://room/a/b",
            "http://multiplex.gg/r/abc",
            "https://evil.example/r/abc",
            "https://multiplex.gg.evil.example/r/abc",
            "https://multiplex.gg:8443/r/abc",
            "https://multiplex.gg/x/abc",
            "https://multiplex.gg/r/abc/extra",
            "https://multiplex.gg/r/a%2Fb",
            "multiplex://room/../../etc",
            "not a uri at all",
        ).forEach { assertNull(it, RoomDeepLink.parse(it)) }
    }

    // Navigation

    @Test
    fun `a room's copied link opens that room`() {
        assertEquals("abc-123", RoomDeepLink.parse(RoomDeepLink.of("abc-123")))
    }

    @Test
    fun `Home has rooms, Continue Watching and the Watchlist above the server's rows, and nothing empty`() {
        val movie = MediaItem(ratingKey = "1", key = "/library/metadata/1", type = "movie", title = "Heat")
        val entry = WatchlistItem("2", "movie", "Ronin")
        val hubs = listOf(Hub("home.movies.recent", "Recently Added Movies", items = listOf(movie)), Hub("home.television.recent", "Recently Added TV", items = listOf(movie)))
        assertEquals(
            listOf("Watch Together", "Continue Watching", "Watchlist", "Recently Added Movies", "Recently Added TV"),
            homeRows(hasRooms = true, listOf(movie), listOf(entry), hubs),
        )
        assertEquals(listOf("Recently Added Movies", "Recently Added TV"), homeRows(hasRooms = false, emptyList(), emptyList(), hubs))
    }

    @Test
    fun `player settings show every value, and leave out what a room or a live stream cannot change`() {
        val audio = listOf(TrackChoice("English (AC3 5.1)", true, TrackRequest.Audio(2)), TrackChoice("Japanese", false, TrackRequest.Audio(3)))
        val solo = PlayerSettings(PlaybackQuality.Original, 1.0, TrackMenu(audio, emptyList()), autoPlay = true)
        assertEquals(
            listOf("Quality" to "Original", "Playback Speed" to "Normal", "Audio Stream" to "English (AC3 5.1)", "Subtitles" to "None"),
            solo.rows.map { (pane, value) -> pane.label to value },
        )
        assertTrue(solo.opens(SettingsPane.Audio))
        assertFalse(solo.opens(SettingsPane.Subtitles))
        val room = solo.copy(speed = null, autoPlay = null)
        assertEquals(listOf("Quality", "Audio Stream", "Subtitles"), room.rows.map { it.first.label })
        assertEquals(listOf("Subtitles"), PlayerSettings(null, null, TrackMenu(emptyList(), emptyList()), null).rows.map { it.first.label })
    }

    // Track labels

    private fun option(type: TrackType, index: Int, label: String, language: String? = null, codec: String? = null) =
        TrackOption(type, groupIndex = index, trackIndex = 0, label = label, language = language, selected = false, codec = codec)

    @Test
    fun `subtitles preserve meaningful detail and number duplicates without exposing codecs`() {
        val part = Part(
            key = "/library/parts/1/file.mkv",
            streams = listOf(
                Stream(id = 1, streamType = 3, codec = "srt", language = "English", displayTitle = "English"),
                Stream(id = 2, streamType = 3, codec = "ass", language = "English", displayTitle = "English"),
                Stream(id = 3, streamType = 3, codec = "srt", language = "English", displayTitle = "English", title = "SDH"),
                Stream(id = 4, streamType = 3, codec = "srt", language = "English", displayTitle = "English", key = "/library/streams/4"),
            ),
        )
        val tracks = PlayerTracks(audio = emptyList(), subtitles = (0..3).map { option(TrackType.Subtitle, it, "en") })
        val labels = TrackLabels.withPlex(tracks, part).subtitles.map { it.label }
        assertEquals(labels.toSet().size, labels.size)
        assertEquals(listOf("English (1)", "English (2)", "English SDH", "English (3)"), labels)
    }

    @Test
    fun `subtitle labels hide raw codec tokens from both Plex and the player`() {
        val tracks = PlayerTracks(emptyList(), listOf(
            option(TrackType.Subtitle, 0, "MOV_TEXT", "en", "mov_text"),
            option(TrackType.Subtitle, 1, "English SDH (MOV_TEXT)", "en"),
            option(TrackType.Subtitle, 2, "Chinese", "zh", "tx3g"),
            option(TrackType.Subtitle, 3, "Chinese", "zh", "pgs"),
        ))
        val expected = listOf("English", "English SDH", "Chinese (1)", "Chinese (2)")
        assertEquals(expected, TrackLabels.withPlex(tracks, null).subtitles.map { it.label })
        val part = Part("/part", streams = tracks.subtitles.mapIndexed { i, option ->
            Stream(i.toLong(), 3, language = if (i < 2) "English" else "Chinese", extendedDisplayTitle = option.label, codec = "mov_text")
        })
        assertEquals(expected, TrackLabels.withPlex(tracks, part).subtitles.map { it.label })
    }

    @Test
    fun `player labels are disambiguated with language, codec, then numbering`() {
        assertEquals(listOf("A · X", "A · Y", "B"), TrackLabels.unique(listOf("A", "A", "B"), listOf(listOf("X"), listOf("Y"), emptyList())))
        assertEquals(listOf("A (1)", "A (2)"), TrackLabels.unique(listOf("A", "A"), listOf(emptyList(), emptyList())))
        val audio = listOf(option(TrackType.Audio, 0, "English", codec = "eac3"), option(TrackType.Audio, 1, "English", codec = "aac"))
        assertEquals(listOf("English · EAC3", "English · AAC"), TrackLabels.withPlex(PlayerTracks(audio, emptyList()), null).audio.map { it.label })
    }

    // Labels

    @Test
    fun `quality and profile labels`() {
        assertEquals(listOf("Original", "1080p", "720p", "480p"), PlaybackQuality.entries.map(::qualityLabel))
        assertEquals("Admin", profileLabel(HomeUser(1, "u1", "Owner", admin = true)))
        assertEquals("Managed · PIN", profileLabel(HomeUser(2, "u2", "Kid", restricted = true, pinProtected = true)))
    }

    // Downloads

    private val episode = MediaItem(
        ratingKey = "42",
        key = "/library/metadata/42",
        type = "episode",
        title = "Pilot",
        media = listOf(MediaInfo(container = "mkv", parts = listOf(Part("/library/parts/42/file.mkv", "mkv")))),
    )

    private val owner = OfflineScope("owner", "server-a")
    private val key = owner.key("42")

    @Test
    fun `tile titles drop the trailing year disambiguator only`() {
        assertEquals("86 Eighty-Six", tileTitle("86 Eighty-Six (2021)"))
        assertEquals("1917", tileTitle("1917"))
        assertEquals("(2021)", tileTitle("(2021)"))
        assertEquals("Doctor Who (2005) Specials", tileTitle("Doctor Who (2005) Specials"))
    }

    @Test
    fun `downloads stream to a part file, complete with metadata, restore, and delete cleanly`() = runTest {
        val root = Files.createTempDirectory("downloads").toFile()
        try {
            MockWebServer().use { pms ->
                pms.start()
                val bytes = ByteArray(200_000) { (it % 251).toByte() }
                pms.enqueue(MockResponse.Builder().body(okio.Buffer().write(bytes)).build())
                val manager = DownloadManager(root, OkHttpClient(), backgroundScope, Dispatchers.IO)
                manager.start(key, "Den", episode, pms.url("/library/parts/42/file.mkv?download=1&X-Plex-Token=t").toString())
                val done = expect<DownloadState.Done>(manager.states.first { it[key] is DownloadState.Done }[key])
                assertEquals(File(root, "owner/server-a/42.mkv"), done.file)
                assertTrue(done.file.readBytes().contentEquals(bytes))
                assertTrue(done.uri.startsWith("file:///"))
                assertEquals("mkv", done.container)
                assertTrue(File(root, "owner/server-a/42.json").isFile)
                assertFalse(File(root, "owner/server-a/42.mkv.part").exists())
                assertEquals("1", pms.takeRequest().url.queryParameter("download"))

                val restored = DownloadManager(root, OkHttpClient(), backgroundScope, Dispatchers.IO)
                restored.restore().join()
                assertEquals("Pilot", restored.local(key)?.item?.title)

                restored.delete(key)
                assertNull(restored.local(key))
                assertTrue(root.walk().none { it.isFile })
            }
        } finally {
            root.deleteRecursively()
        }
    }

    @Test
    fun `a failed download keeps nothing and explains how to recover`() = runTest {
        val root = Files.createTempDirectory("downloads").toFile()
        try {
            MockWebServer().use { pms ->
                pms.start()
                pms.enqueue(MockResponse.Builder().code(500).build())
                val manager = DownloadManager(root, OkHttpClient(), backgroundScope, Dispatchers.IO)
                manager.start(key, "Den", episode, pms.url("/library/parts/42/file.mkv?X-Plex-Token=secret").toString())
                val failed = expect<DownloadState.Failed>(manager.states.first { it[key] is DownloadState.Failed }[key])
                assertTrue(failed.error.message.contains("HTTP 500"))
                assertTrue(failed.error.message.contains("Nothing was kept"))
                assertFalse(failed.error.message.contains("secret"))
                assertNull(manager.local(key))
                assertTrue(root.walk().none { it.isFile })
            }
        } finally {
            root.deleteRecursively()
        }
    }

    /** Sends half of a file, then nothing more. */
    private fun MockWebServer.stall() = enqueue(MockResponse.Builder().body(okio.Buffer().write(ByteArray(4_000_000))).onResponseBody(SocketEffect.Stall).build())

    /** Waits until everything a [stall]ing server sends is here, and the download blocks on the rest. */
    private suspend fun DownloadManager.untilStalled(key: DownloadKey) {
        states.first { ((it[key] as? DownloadState.Running)?.receivedBytes ?: 0) > 0 }
        withContext(Dispatchers.Default) { delay(500) }
    }

    @Test
    fun `cancelling a download whose server stopped sending does not wait for the network timeout`() = runTest {
        val root = Files.createTempDirectory("stalled").toFile()
        try {
            MockWebServer().use { pms ->
                pms.start()
                pms.stall()
                val manager = DownloadManager(root, OkHttpClient(), backgroundScope, Dispatchers.IO)
                manager.start(key, "Den", episode, pms.url("/part").toString())
                manager.untilStalled(key)
                withContext(Dispatchers.Default) { withTimeout(3_000) { manager.delete(key) } }
                assertNull(manager.states.value[key])
                assertTrue(root.walk().none { it.isFile })
            }
        } finally {
            root.deleteRecursively()
        }
    }

    @Test
    fun `a partial file left by a killed app is removed at the next start, but not one still downloading`() = runTest {
        val root = Files.createTempDirectory("orphans").toFile()
        try {
            MockWebServer().use { pms ->
                pms.start()
                pms.stall()
                val orphan = File(root, "owner/server-a/7.mkv.part").apply { parentFile?.mkdirs() }.apply { writeText("half a film") }
                val manager = DownloadManager(root, OkHttpClient(), backgroundScope, Dispatchers.IO)
                manager.start(key, "Den", episode, pms.url("/part").toString())
                manager.untilStalled(key)
                manager.restore().join()
                assertFalse("the orphan", orphan.exists())
                assertTrue("the running download", File(root, "owner/server-a/42.mkv.part").exists())
                manager.delete(key)
            }
        } finally {
            root.deleteRecursively()
        }
    }

    @Test
    fun `same rating key on two profiles and two servers restores and deletes in isolation`() = runTest {
        val root = Files.createTempDirectory("scoped").toFile()
        try {
            MockWebServer().use { pms ->
                pms.start()
                val kid = OfflineScope("kid", "server-a")
                val other = OfflineScope("owner", "server-b")
                val manager = DownloadManager(root, OkHttpClient(), backgroundScope)
                File(root, "42.json").writeText("{}")
                for (scope in listOf(owner, kid, other)) {
                    val id = scope.key("42")
                    pms.enqueue(MockResponse.Builder().body(id.toString()).build())
                    manager.start(id, scope.serverMachineId, episode, pms.url("/part").toString())
                    manager.states.first { it[id] is DownloadState.Done }
                }
                val restored = DownloadManager(root, OkHttpClient(), backgroundScope)
                restored.restore().join()
                val states = restored.states.value
                assertEquals(3, states.size)
                assertEquals(listOf(kid.key("42")), DownloadManager.completed(states, "kid").map { it.record.key })
                assertEquals(2, DownloadManager.completed(states, "owner").size)
                assertEquals(mapOf("42" to restored.local(key)), DownloadManager.scoped(states, owner))
                restored.delete(key)
                assertNull(restored.local(key))
                for (id in listOf(kid.key("42"), other.key("42"))) {
                    assertEquals(id.toString(), restored.local(id)?.file?.readText())
                }
            }
        } finally {
            root.deleteRecursively()
        }
    }

    @Test
    fun `offline resume survives process restart and a successful sync without crossing profiles`() = runTest {
        val dir = Files.createTempDirectory("progress").toFile()
        try {
            val file = File(dir, "progress.json")
            val store = ProgressQueueStore(file)
            val report = ProgressAction.Timeline("42", TimelineState.Stopped, 91_000, 100_000)
            assertTrue(store.update { it.record(key, report, true).record(key, ProgressAction.Scrobble("42"), true) } is PlexResult.Ok)
            val cold = ProgressQueueStore(file)
            assertTrue(cold.load() is PlexResult.Ok)
            val queue = cold.queue.value
            assertEquals(91_000L, queue.of(key)?.positionMs)
            assertEquals(100_000L, queue.of(key)?.durationMs)
            assertEquals(true, queue.of(key)?.scrobbled)
            assertNull(queue.resume(key.copy(profileUuid = "kid")))
            assertTrue(cold.update { it.without(queue.entries) } is PlexResult.Ok)
            val synced = ProgressQueueStore(file)
            assertTrue(synced.load() is PlexResult.Ok)
            assertNull(synced.queue.value.of(key))
            assertEquals(queue.of(key), synced.queue.value.resume(key))
        } finally {
            dir.deleteRecursively()
        }
    }
}
