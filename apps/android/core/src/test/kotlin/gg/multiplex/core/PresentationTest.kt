package gg.multiplex.core

import gg.multiplex.core.account.Friend
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Subscription
import gg.multiplex.core.media.InfoRow
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaReport
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.TrackLine
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.playback.AutoPlay
import gg.multiplex.core.together.LobbyRoster
import gg.multiplex.core.together.ParticipantStatus.InLobby
import gg.multiplex.core.together.ParticipantStatus.Invited
import gg.multiplex.core.together.ParticipantStatus.Watching
import gg.multiplex.core.together.RoomUser
import gg.multiplex.core.together.SeatName
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** What item pages, Get Info, the lobby and Auto Play say, from full `/library/metadata/{id}` payloads. */
class PresentationTest {
    private val movie = PlexJson.decodeFromString(
        MediaItem.serializer(),
        """{"ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"First Light","year":2024,"duration":120000,"contentRating":"PG-13",
        "audienceRating":8.7,"rating":7.9,"librarySectionID":1,"librarySectionTitle":"Movies","Genre":[{"id":1,"tag":"Drama"}],
        "Director":[{"tag":"Mara Voss"},{"tag":"Eli Hart"}],"Role":[{"id":3,"tag":"Ana Reyes","role":"Captain"}],
        "Media":[{"id":1,"container":"mkv","videoResolution":"1080","width":1920,"height":1080,"videoCodec":"h264","videoFrameRate":"24p","bitrate":8000,"audioCodec":"ac3","audioChannels":6,
          "Part":[{"id":1,"key":"/library/parts/1/f.mkv","file":"/media/101.mkv","size":4187593114,"duration":120000,"Stream":[
            {"id":1,"streamType":1,"codec":"h264","width":1920,"height":1080,"bitDepth":8,"frameRate":23.976,"displayTitle":"1080p (H.264)"},
            {"id":2,"streamType":2,"codec":"ac3","channels":6,"language":"English","displayTitle":"English (AC3 5.1)","selected":true},
            {"id":4,"streamType":3,"codec":"srt","language":"English","displayTitle":"English (SRT)"}]}]}]}""",
    )
    private val episode = MediaItem("3", "/library/metadata/3", "episode", "Orbit 1", grandparentTitle = "Orbital", parentIndex = 1, index = 1, duration = 120_000, contentRating = "PG-13")

    @Test
    fun `an item page names its credits, facts and score`() {
        assertEquals("Directed by Mara Voss, Eli Hart", MediaFacts.directedBy(movie))
        assertEquals(listOf("2024", "2m", "PG-13"), MediaFacts.facts(movie))
        assertEquals("87%", MediaFacts.score(movie))
        assertEquals("79%", MediaFacts.score(movie.copy(audienceRating = null)))
        assertNull(MediaFacts.score(movie.copy(audienceRating = null, rating = null)))
        assertEquals("Captain", movie.roles.single().role)
        assertNull(MediaFacts.directedBy(episode))
    }

    @Test
    fun `episodes are headed by their show, and shows count their seasons`() {
        assertEquals("Orbital" to "Orbit 1", MediaFacts.title(episode) to MediaFacts.secondaryTitle(episode))
        assertEquals("First Light" to null, MediaFacts.title(movie) to MediaFacts.secondaryTitle(movie))
        assertEquals(listOf("2m", "PG-13", "S1 · E1"), MediaFacts.facts(episode))
        assertEquals("Episode 1 • 2m", MediaFacts.episodeLine(episode))
        assertEquals(listOf("Orbit 1", "S1 · E1"), MediaFacts.cardLines(episode))
        val show = MediaItem("2", "/library/metadata/2", "show", "Orbital", childCount = 2, leafCount = 5, contentRating = "PG-13")
        assertEquals(listOf("2 seasons", "5 episodes", "PG-13"), MediaFacts.facts(show))
        assertEquals(listOf("TV Show"), MediaFacts.cardLines(show))
        // Without its show's name a season has only one title to give.
        val season = MediaItem("4", "/library/metadata/4", "season", "Season 1", leafCount = 1)
        assertNull(MediaFacts.secondaryTitle(season))
        assertEquals("Season 1", MediaFacts.secondaryTitle(season.copy(parentTitle = "Orbital")))
        assertEquals(listOf("1 episode"), MediaFacts.facts(season))
    }

    @Test
    fun `music is called what it is, and an album says who it is by`() {
        val album = MediaItem("5", "/library/metadata/5", "album", "Llamigos", parentTitle = "The Herd")
        val song = MediaItem("6", "/library/metadata/6", "track", "Spit", parentTitle = "Llamigos", grandparentTitle = "The Herd")
        assertEquals("The Herd", MediaFacts.secondaryTitle(album))
        assertEquals(listOf("1 album", "2 songs", "1 song", "2 items", "0 items"), listOf(listOf(album), listOf(song, song), listOf(song), listOf(song, album), emptyList()).map(MediaFormat::count))
    }

    @Test
    fun `last watched counts days, then gives the date`() {
        val day = 86_400_000L
        val watched = movie.copy(lastViewedAt = 1_000_000)
        fun at(days: Long) = MediaFacts.lastWatched(watched, 1_000_000_000L + days * day) { "Jan 12" }
        assertEquals(listOf("Watched today", "Watched yesterday", "Watched 3 days ago", "Watched Jan 12"), listOf(0L, 1L, 3L, 9L).map(::at))
        assertEquals("a song is not watched", "Played today", MediaFacts.lastWatched(watched.copy(type = "track"), 1_000_000_000L) { "" })
        assertNull(MediaFacts.lastWatched(movie.copy(lastViewedAt = 0), 0) { "" })
    }

    @Test
    fun `Get Info lists the media, the file and every stream`() {
        val version = MediaReport.of(movie).single()
        assertEquals("Media", version.label)
        assertEquals(InfoRow("Resolution", "1080p (1920×1080)"), version.rows[1])
        assertTrue(InfoRow("Bitrate", "8.0 Mbps") in version.rows)
        val part = version.parts.single()
        assertEquals("/media/101.mkv", part.file)
        assertEquals(listOf(InfoRow("Size", "3.9 GB"), InfoRow("Duration", "2m")), part.rows)
        assertEquals(listOf("1080p (H.264)", "English (AC3 5.1)", "English (SRT)"), part.streams.map { it.title })
        assertTrue(InfoRow("Frame rate", "23.976 fps") in part.streams[0].rows)
        assertEquals(listOf("Version 1", "Version 2"), MediaReport.of(movie.copy(media = movie.media + movie.media)).map { it.label })
        assertTrue(MediaReport.of(episode).isEmpty())
    }

    @Test
    fun `Get Info in short starts with what people look for, and counts the tracks`() {
        val file = MediaReport.brief(movie).single()
        assertNull("the only file needs no name", file.label)
        assertEquals("/media/101.mkv", file.file)
        assertEquals(listOf("Size", "Length", "Resolution", "HDR", "Sound", "Video", "Bitrate"), file.facts.map { it.label })
        assertEquals(listOf("3.9 GB", "2m", "1080p (1920×1080)", "No", "English AC3 5.1", "H.264", "8.0 Mbps"), file.facts.map { it.value })
        assertEquals("English", MediaReport.count(file.subtitles))
        assertEquals(listOf("Version 1", "Version 2"), MediaReport.brief(movie.copy(media = movie.media + movie.media)).map { it.label })
        assertTrue(MediaReport.brief(episode).isEmpty())
    }

    private fun withStreams(vararg streams: Stream) =
        MediaReport.brief(movie.copy(media = movie.media.map { media -> media.copy(parts = media.parts.map { it.copy(streams = streams.toList()) }) })).single()

    @Test
    fun `a track is one line of its language, its format, and whether it is forced or SDH`() {
        val file = withStreams(
            Stream(1, 1, codec = "hevc", bitDepth = 10, colorTrc = "smpte2084"),
            Stream(2, 2, codec = "eac3", language = "English", channels = 6),
            Stream(3, 2, codec = "aac", language = "English", channels = 2, title = "Commentary"),
            Stream(4, 3, codec = "srt", language = "English", forced = true),
            Stream(5, 3, codec = "srt", language = "Italiano", hearingImpaired = true),
            Stream(6, 3, codec = "pgs", title = "Signs"),
        )
        assertEquals(listOf(TrackLine("English", listOf("EAC3", "5.1")), TrackLine("English", listOf("AAC", "Stereo", "Commentary"))), file.audio)
        assertEquals(listOf(TrackLine("English", listOf("SRT", "Forced")), TrackLine("Italiano", listOf("SRT", "SDH")), TrackLine("Unknown language", listOf("PGS", "Signs"))), file.subtitles)
        assertEquals("2 tracks", MediaReport.count(file.audio))
        assertEquals("3 languages", MediaReport.count(file.subtitles))
        assertEquals("HDR10", file.facts.first { it.label == "HDR" }.value)
        assertEquals("Dolby Vision", withStreams(Stream(1, 1, colorTrc = "smpte2084", dolbyVisionProfile = 8)).facts.first { it.label == "HDR" }.value)
        assertTrue("nobody said", withStreams(Stream(1, 1, codec = "hevc")).facts.none { it.label == "HDR" })
    }

    @Test
    fun `the technical strip reads the resolution from the picture when the server omits it`() {
        val strip = listOf(InfoRow("Video", "1080p (H.264)"), InfoRow("Audio", "English (AC3 5.1)"), InfoRow("Subtitles", "English (SRT)"))
        assertEquals(strip, MediaReport.strip(movie))
        assertEquals(strip, MediaReport.strip(movie.copy(media = movie.media.map { it.copy(videoResolution = null, height = null, videoCodec = null) })))
        assertTrue(MediaReport.strip(episode).isEmpty())
    }

    @Test
    fun `the Plex Pass line uses Plex's wording`() {
        val user = PlexUser(1, "u", "sam", "Sam")
        assertEquals("Get Plex Pass", user.plexPassLabel)
        assertEquals("Plex Pass", user.copy(subscription = Subscription(true)).plexPassLabel)
        assertEquals("Lifetime Plex Pass", user.copy(subscription = Subscription(true), subscriptionDescription = "Lifetime Plex Pass").plexPassLabel)
    }

    // Lobby

    private val you = PlexUser(37, "u37", "viewer37", "Viewer 37")
    private val invited = listOf(RoomUser(81, "Viewer 81"), RoomUser(37, "Viewer 37"), RoomUser(82, "Viewer 82"))

    @Test
    fun `the lobby lists everyone invited, you first, and says who is here`() {
        val roster = LobbyRoster.of(invited, listOf("viewer37", "viewer82"), playing = false, you = you, friends = emptyList())
        assertEquals(listOf("Viewer 37" to InLobby, "Viewer 81" to Invited, "Viewer 82" to InLobby), roster.map { it.name to it.status })
        assertEquals(listOf(true, false, false), roster.map { it.isYou })
        assertEquals(listOf(Watching, Invited, Watching), LobbyRoster.of(invited, listOf("viewer37", "viewer82"), playing = true, you = you, friends = emptyList()).map { it.status })
        // Before SyncPlay answers, you are still in your own lobby.
        assertEquals(InLobby, LobbyRoster.of(invited, emptyList(), playing = false, you = you, friends = emptyList()).first().status)
    }

    @Test
    fun `seats match friends by username and Plex's own clients by account id`() {
        val friends = listOf(Friend(81, "Sam & Jo", "samjo", "/sam.png"))
        val seats = listOf("samjo", """{"deviceIdentifier":"tv","deviceName":"TV","userID":"82"}_""")
        val roster = LobbyRoster.of(invited, seats, playing = false, you = you, friends = friends)
        assertEquals(listOf("Viewer 37" to InLobby, "Sam & Jo" to InLobby, "Viewer 82" to InLobby), roster.map { it.name to it.status })
        assertEquals("/sam.png", roster[1].thumb)
    }

    @Test
    fun `a device joins by account and device, and is found by that again`() {
        val name = SeatName.of(37, ClientIdentity("phone-1", device = "Pixel 9"))
        assertEquals("""{"userID":"37","deviceIdentifier":"phone-1","deviceName":"Multiplex Android"}""", name)
        assertEquals(37L, SeatName.account(name))
        assertEquals(37L, SeatName.account("${name}__"))
        listOf("viewer37", "{", """{"userID":"me"}""", """{"deviceName":"TV"}""").forEach { assertEquals(it, null, SeatName.account(it)) }
    }

    @Test
    fun `nobody is ever called by the JSON they joined with`() {
        fun seat(id: Int, device: String) = """{"userID":"$id","deviceIdentifier":"$device","deviceName":"App"}"""
        val seats = listOf(seat(37, "phone"), seat(37, "tv"), seat(90, "tv"), seat(90, "phone"), seat(91, "tv"), """{"userID":"92","devi""")
        val roster = LobbyRoster.of(emptyList(), seats, playing = false, you = you, friends = listOf(Friend(90, "Pat", "pat", "/pat.png")))
        assertEquals(listOf("Viewer 37", "Pat", "Plex user", "Plex user"), roster.map { it.name })
        assertEquals(listOf(true, false, false, false), roster.map { it.isYou })
        assertEquals("/pat.png", roster[1].thumb)
        assertEquals("one entry each", roster.size, roster.map { it.key }.toSet().size)
    }

    @Test
    fun `someone here on two devices is one person`() {
        fun here(vararg seats: String) = LobbyRoster.of(invited, seats.toList(), playing = true, you, emptyList()).count { it.status != Invited }
        assertEquals(2, here("viewer37", "viewer82", "viewer82_"))
        assertEquals(1, here("viewer37", "viewer37_"))
    }

    @Test
    fun `someone connected who was not on the list still shows`() {
        // The underscore is SyncPlay's, for a name that was taken when they came.
        val roster = LobbyRoster.of(invited.take(2), listOf("viewer37", "pat_"), playing = false, you = you, friends = emptyList())
        assertEquals(listOf("Viewer 37", "Viewer 81", "pat"), roster.map { it.name })
        assertEquals(InLobby, roster.last().status)
    }

    // Auto Play

    @Test
    fun `Auto Play counts down the last five seconds, then plays, and never when it is off`() {
        fun at(position: Long, enabled: Boolean = true) = AutoPlay.at(episode, position, 60_000, enabled)
        assertEquals(AutoPlay.Idle, at(50_000))
        assertEquals(AutoPlay.Countdown(episode, 5), at(55_000))
        assertEquals(AutoPlay.Countdown(episode, 1), at(59_200))
        assertEquals(AutoPlay.PlayNow(episode), at(59_600))
        assertEquals(AutoPlay.PlayNow(episode), at(60_500))
        assertEquals(AutoPlay.Idle, at(59_600, enabled = false))
        assertEquals(AutoPlay.Idle, AutoPlay.at(null, 59_600, 60_000, enabled = true))
        assertEquals("a bad duration must not skip an episode as it opens", AutoPlay.Idle, AutoPlay.at(episode, 0, 300, enabled = true))
    }
}
