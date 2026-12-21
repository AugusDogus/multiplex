package gg.multiplex.android

import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.ProgressQueueStore
import gg.multiplex.android.playback.PlayerTracks
import gg.multiplex.android.playback.TrackLabels
import gg.multiplex.android.playback.TrackOption
import gg.multiplex.android.playback.TrackType
import gg.multiplex.android.ui.Destination
import gg.multiplex.android.ui.screens.LibraryTab
import gg.multiplex.android.ui.primitives.tileTitle
import gg.multiplex.android.ui.screens.HeroCopy
import gg.multiplex.android.ui.screens.LibraryOrder
import gg.multiplex.android.ui.screens.continueWatchingArt
import gg.multiplex.android.ui.screens.featuredItem
import gg.multiplex.android.ui.screens.heroMetadata
import gg.multiplex.android.ui.screens.profileLabel
import gg.multiplex.android.ui.screens.qualityLabel
import gg.multiplex.android.ui.screens.resumeFor
import gg.multiplex.android.ui.screens.resumeShelf
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Section
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.OfflineScope
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.ProgressAction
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
    fun `three tabs, with movies resuming only movies and home resuming everything`() {
        assertEquals(listOf("Home", "Library", "Rooms"), Destination.entries.map { it.label })
        val movie = MediaItem(ratingKey = "1", key = "/library/metadata/1", type = "movie", title = "Heat")
        val episode = MediaItem(ratingKey = "2", key = "/library/metadata/2", type = "episode", title = "Pilot")
        val resume = listOf(episode, movie)
        assertEquals(listOf(movie), resumeFor(MediaKind.Movies, resume))
        assertEquals(listOf(episode), resumeFor(MediaKind.Tv, resume))
        assertEquals(resume, resumeFor(null, resume))
        assertTrue(resumeFor(MediaKind.Music, resume).isEmpty())
    }

    @Test
    fun `home hero features a resuming item, or a distinct library pick when only one resumes`() {
        fun item(key: String, art: String? = null, show: String? = null) =
            MediaItem(ratingKey = key, key = "/library/metadata/$key", type = "episode", title = key, art = art, grandparentRatingKey = show)
        val plain = item("plain")
        val backdrop = item("backdrop", art = "/art")
        val movie = item("movie", art = "/movie-art")
        val show = item("show", art = "/show-art")
        // The first resuming entry with a backdrop wins.
        assertEquals(backdrop, featuredItem(listOf(plain, backdrop), listOf(movie), listOf(show)))
        // A lone resume entry yields to a library pick that is neither it nor its show.
        val episode = item("ep", art = "/ep-art", show = "show")
        assertEquals(movie, featuredItem(listOf(episode), emptyList(), listOf(show, movie)))
        assertEquals(episode, featuredItem(listOf(episode), emptyList(), listOf(show)))
        // Nothing resuming: first movie, then first show.
        assertEquals(movie, featuredItem(emptyList(), listOf(movie), listOf(show)))
        assertEquals(show, featuredItem(emptyList(), emptyList(), listOf(show)))
        assertNull(featuredItem(emptyList(), emptyList(), emptyList()))
    }

    @Test
    fun `continue watching drops the hero only when the row stays full`() {
        val items = (1..4).map { MediaItem(ratingKey = "$it", key = "/library/metadata/$it", type = "movie", title = "$it") }
        assertEquals(items.drop(1), resumeShelf(items, items.first()))
        assertEquals(items.take(3), resumeShelf(items.take(3), items.first()))
        assertEquals(items, resumeShelf(items, null))
    }

    @Test
    fun `libraries tab gives every non-empty section its own tab, in plex order`() {
        fun library(kind: MediaKind, key: String, title: String, empty: Boolean = false) =
            Library(kind, Section(key, kind.name.lowercase(), title), if (empty) emptyList() else listOf(MediaItem(ratingKey = key, key = "/library/metadata/$key", type = "movie", title = key)))
        val libraries = listOf(
            library(MediaKind.Movies, "1", "Movies"),
            library(MediaKind.Tv, "2", "TV Shows"),
            library(MediaKind.Tv, "7", "Anime"),
            library(MediaKind.Music, "3", "Music", empty = true),
        )
        assertEquals(
            listOf("Movies", "TV Shows", "Anime", "Live TV", "Downloads"),
            LibraryTab.available(libraries, "machine-den", pins = emptyList(), hasLiveTv = true, hasDownloads = true).map { it.label },
        )
        // A DVR section without channels is not a Live TV tab.
        assertEquals(
            listOf("Movies", "TV Shows", "Anime"),
            LibraryTab.available(libraries, "machine-den", pins = emptyList(), hasLiveTv = false, hasDownloads = false).map { it.label },
        )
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
    fun `library order puts recent additions first and keeps unknowns in server order`() {
        val old = episode.copy(ratingKey = "1", type = "movie", title = "The Matrix", titleSort = "Matrix", year = 1999, addedAt = 100)
        val new = episode.copy(ratingKey = "2", type = "movie", title = "Arrival", year = 2016, addedAt = 300)
        val undated = episode.copy(ratingKey = "3", type = "movie", title = "Zodiac")
        val items = listOf(old, undated, new)
        assertEquals(listOf(new, old, undated), LibraryOrder.RecentlyAdded.sort(items))
        assertEquals(listOf(new, old, undated), LibraryOrder.Title.sort(items))
        assertEquals(listOf(new, old, undated), LibraryOrder.Year.sort(items))
        assertEquals("869 items", MediaFormat.itemCount(869))
        assertEquals("1 item", MediaFormat.itemCount(1))
    }

    @Test
    fun `tile titles drop the trailing year disambiguator only`() {
        assertEquals("86 Eighty-Six", tileTitle("86 Eighty-Six (2021)"))
        assertEquals("1917", tileTitle("1917"))
        assertEquals("(2021)", tileTitle("(2021)"))
        assertEquals("Doctor Who (2005) Specials", tileTitle("Doctor Who (2005) Specials"))
    }

    @Test
    fun `hero metadata and landscape art use the appropriate episode and movie fields`() {
        val ep = episode.copy(grandparentTitle = "Silo", parentIndex = 1, index = 1, thumb = "/still", grandparentThumb = "/poster", art = "/art")
        val movie = episode.copy(type = "movie", year = 1957, duration = 96 * 60_000L, thumb = "/poster", art = "/art")
        assertEquals("Silo · S1 · E1", heroMetadata(ep))
        assertEquals("1957 · 1h 36m", heroMetadata(movie))
        assertEquals(HeroCopy("Silo", "S1 · E1 · Pilot"), HeroCopy.of(ep))
        assertEquals(HeroCopy("Silo", "E1 · Pilot"), HeroCopy.of(ep.copy(parentIndex = null)))
        assertEquals(HeroCopy("Pilot", "S1 · E1"), HeroCopy.of(ep.copy(grandparentTitle = null)))
        assertEquals(HeroCopy("Silo", "S1 · E1 · Pilot · 12m left"), HeroCopy.of(ep.copy(duration = 50 * 60_000L, viewOffset = 38 * 60_000L)))
        assertEquals(HeroCopy("Pilot", "1957 · 1h 36m"), HeroCopy.of(movie))
        assertEquals(HeroCopy("Pilot", "1957 · 1h 6m left"), HeroCopy.of(movie.copy(viewOffset = 30 * 60_000L)))
        assertEquals("/still", continueWatchingArt(ep))
        assertEquals("/art", continueWatchingArt(ep.copy(thumb = "/poster")))
        assertEquals("/art", continueWatchingArt(movie))
        assertNull(continueWatchingArt(movie.copy(art = null)))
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
