package gg.multiplex.android

import gg.multiplex.android.downloads.ProgressQueueStore
import gg.multiplex.android.playback.PlayerTracks
import gg.multiplex.android.playback.TrackChoice
import gg.multiplex.android.playback.TrackLabels
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.playback.TrackRequest
import gg.multiplex.android.playback.TrackOption
import gg.multiplex.android.playback.TrackType
import gg.multiplex.android.ui.primitives.Late
import gg.multiplex.android.ui.primitives.settled
import gg.multiplex.android.ui.primitives.tileTitle
import gg.multiplex.android.ui.screens.PlayerSettings
import gg.multiplex.android.ui.screens.SettingsPane
import gg.multiplex.android.ui.screens.homeRows
import gg.multiplex.android.ui.screens.keyed
import gg.multiplex.android.ui.screens.profileLabel
import gg.multiplex.android.ui.screens.qualityLabel
import gg.multiplex.core.account.HomeUser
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
import gg.multiplex.core.playback.ProgressReport
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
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
    fun `Home has rooms and Continue Watching above the server's rows, and nothing empty`() {
        val movie = MediaItem(ratingKey = "1", key = "/library/metadata/1", type = "movie", title = "Heat")
        val hubs = listOf(Hub("home.movies.recent", "Recently Added Movies", items = listOf(movie)), Hub("home.television.recent", "Recently Added TV", items = listOf(movie)))
        assertEquals(
            listOf("Watch Together", "Continue Watching", "Recently Added Movies", "Recently Added TV"),
            homeRows(hasRooms = true, listOf(movie), hubs).map { it.title },
        )
        assertEquals(listOf("Recently Added Movies", "Recently Added TV"), homeRows(hasRooms = false, emptyList(), hubs).map { it.title })
    }

    @Test
    fun `a row that comes late moves nothing that was seen, and takes its place on the next visit`() {
        fun rows(vararg names: String) = names.toList()
        val shown = rows("continue", "popular", "films", "shows")
        val fresh = rows("rooms", "continue", "new", "popular", "films", "shows")
        assertEquals("the first two are on screen", rows("continue", "popular", "rooms", "new", "films", "shows"), settled(shown, fresh, seen = 1, key = { it }))
        fun at(late: Late, seen: Int) = settled(shown, rows("rooms", "continue", "popular", "films", "shows"), seen, key = { it }, late = { if (it == "rooms") late else Late.Below })
        assertEquals("rooms wait to be asked for on a phone", shown, at(Late.NotYet, seen = 1))
        assertEquals("and are above what has focus on a television", rows("rooms") + shown, at(Late.InFront, seen = 1))
        for (late in Late.entries) assertEquals("or take their place before anything was seen", rows("rooms") + shown, at(late, seen = -1))
        assertEquals("nothing was seen yet", fresh, settled(shown, fresh, seen = -1, key = { it }))
        assertEquals("one that is gone leaves no hole while it is looked at", rows("continue", "popular", "shows"), settled(shown, rows("continue", "shows"), seen = 1, key = { it }))
        assertEquals("unless there is nothing left in it", rows("popular", "shows"), settled(shown, rows("popular", "shows"), seen = 1, key = { it }, stays = { it != "continue" }))
        val newer = settled(listOf("films" to 1, "shows" to 1), listOf("shows" to 2, "films" to 2), seen = 1, key = { it.first })
        assertEquals("what is in them is brought up to date in place", listOf("films" to 2, "shows" to 2), newer)
        val films = Hub("films", "Films")
        assertSame("what is the same is not drawn again", films, settled(listOf(films), listOf(films.copy()), seen = 0, key = { it.title }).single())
    }

    @Test
    fun `a row keeps its key when another comes in front of it`() {
        val films = Hub("films", "Films")
        assertEquals(keyed(listOf(films, films.copy(title = "More"))).map { it.first }, keyed(listOf(Hub("new", "New"), films, films.copy(title = "More"))).drop(1).map { it.first })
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
    fun `offline resume survives process restart and a successful sync without crossing profiles`() = runTest {
        val dir = Files.createTempDirectory("progress").toFile()
        try {
            val file = File(dir, "progress.json")
            val store = ProgressQueueStore(file)
            val report = ProgressReport("42", TimelineState.Stopped, 91_000, 100_000, watched = true)
            assertTrue(store.update { it.record(key, report, true) } is PlexResult.Ok)
            val cold = ProgressQueueStore(file)
            assertTrue(cold.load() is PlexResult.Ok)
            val queue = cold.queue.value
            assertEquals(91_000L, queue.of(key)?.positionMs)
            assertEquals(100_000L, queue.of(key)?.durationMs)
            assertEquals(true, queue.of(key)?.finished)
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
