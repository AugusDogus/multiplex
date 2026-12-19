package gg.multiplex.android

import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.playback.PlayerTracks
import gg.multiplex.android.playback.TrackLabels
import gg.multiplex.android.playback.TrackOption
import gg.multiplex.android.playback.TrackType
import gg.multiplex.android.ui.Destination
import gg.multiplex.android.ui.screens.profileLabel
import gg.multiplex.android.ui.screens.qualityLabel
import gg.multiplex.android.ui.screens.resumeFor
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.playback.PlaybackQuality
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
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
        assertEquals("abc_123", RoomDeepLink.parse("https://multiplex.gg/r/abc_123"))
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
    fun `five tabs, with movies resuming only movies and home resuming everything`() {
        assertEquals(listOf("Home", "Movies", "TV", "Music", "Rooms"), Destination.entries.map { it.label })
        val movie = MediaItem(ratingKey = "1", key = "/library/metadata/1", type = "movie", title = "Heat")
        val episode = MediaItem(ratingKey = "2", key = "/library/metadata/2", type = "episode", title = "Pilot")
        val resume = listOf(episode, movie)
        assertEquals(listOf(movie), resumeFor(MediaKind.Movies, resume))
        assertEquals(listOf(episode), resumeFor(MediaKind.Tv, resume))
        assertEquals(resume, resumeFor(null, resume))
        assertTrue(resumeFor(MediaKind.Music, resume).isEmpty())
    }

    // Track labels

    private fun option(type: TrackType, index: Int, label: String, language: String? = null, codec: String? = null) =
        TrackOption(type, groupIndex = index, trackIndex = 0, label = label, language = language, selected = false, codec = codec)

    @Test
    fun `duplicate plex stream titles are told apart by title, codec and delivery`() {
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
        assertEquals("English · SDH", labels[2])
        assertTrue(labels[1].contains("ASS"))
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

    @Test
    fun `downloads stream to a part file, complete with metadata, restore, and delete cleanly`() = runTest {
        val root = Files.createTempDirectory("downloads").toFile()
        try {
            MockWebServer().use { pms ->
                pms.start()
                val bytes = ByteArray(200_000) { (it % 251).toByte() }
                pms.enqueue(MockResponse.Builder().body(okio.Buffer().write(bytes)).build())
                val manager = DownloadManager(root, OkHttpClient(), backgroundScope, Dispatchers.IO)
                manager.start(episode, pms.url("/library/parts/42/file.mkv?download=1&X-Plex-Token=t").toString())
                val done = expect<DownloadState.Done>(manager.states.first { it["42"] is DownloadState.Done }["42"])
                assertEquals(File(root, "42.mkv"), done.file)
                assertTrue(done.file.readBytes().contentEquals(bytes))
                assertTrue(done.uri.startsWith("file:///"))
                assertEquals("mkv", done.container)
                assertTrue(File(root, "42.json").isFile)
                assertFalse(File(root, "42.mkv.part").exists())
                assertEquals("1", pms.takeRequest().url.queryParameter("download"))

                val restored = DownloadManager(root, OkHttpClient(), backgroundScope, Dispatchers.IO)
                restored.restore().join()
                assertEquals("Pilot", restored.local("42")?.item?.title)

                restored.delete("42")
                assertNull(restored.local("42"))
                assertTrue(root.listFiles().orEmpty().isEmpty())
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
                manager.start(episode, pms.url("/library/parts/42/file.mkv?X-Plex-Token=secret").toString())
                val failed = expect<DownloadState.Failed>(manager.states.first { it["42"] is DownloadState.Failed }["42"])
                assertTrue(failed.error.message.contains("HTTP 500"))
                assertTrue(failed.error.message.contains("Nothing was kept"))
                assertFalse(failed.error.message.contains("secret"))
                assertNull(manager.local("42"))
                assertTrue(root.listFiles().orEmpty().isEmpty())
            }
        } finally {
            root.deleteRecursively()
        }
    }
}
