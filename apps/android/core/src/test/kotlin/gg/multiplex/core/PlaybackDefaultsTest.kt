package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.playback.Language
import gg.multiplex.core.playback.PlaybackDefaults
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.PlaybackSetting
import gg.multiplex.core.playback.SubtitleMode
import org.junit.Assert.assertEquals
import kotlinx.serialization.Serializable
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class PlaybackDefaultsTest {
    private fun audio(id: Long, code: String?, selected: Boolean = false, title: String? = null) = Stream(id, 2, languageCode = code, selected = selected, title = title)
    private fun subtitle(id: Long, code: String, selected: Boolean = false, forced: Boolean = false, sdh: Boolean = false) =
        Stream(id, 3, languageCode = code, selected = selected, forced = forced, hearingImpaired = sdh)

    private fun tracks(defaults: PlaybackDefaults, vararg streams: Stream) = defaults.tracks(Part("/part", id = 1, streams = streams.toList()), Language.English)

    private val film = arrayOf(audio(1, "jpn", selected = true), audio(2, "eng", title = "Commentary"), audio(3, "eng"), subtitle(10, "eng", sdh = true), subtitle(11, "eng"), subtitle(12, "fre"))

    @Test
    fun `untouched settings leave every track to Plex`() {
        assertEquals(StreamSelection(1, null), tracks(PlaybackDefaults(), *film))
        assertEquals(StreamSelection(1, 12), tracks(PlaybackDefaults(), audio(1, "jpn", selected = true), subtitle(12, "fre", selected = true)))
    }

    @Test
    fun `a preferred language takes the plain track, and Plex's own choice where there is none`() {
        assertEquals(StreamSelection(3, null), tracks(PlaybackDefaults(audio = Language.English), *film))
        assertEquals("a track set already stays", StreamSelection(2, null), tracks(PlaybackDefaults(audio = Language.English), audio(2, "eng", selected = true, title = "Commentary"), audio(3, "eng")))
        assertEquals(StreamSelection(1, null), tracks(PlaybackDefaults(audio = Language.German), *film))
        assertEquals("bibliographic codes count too", 12L, tracks(PlaybackDefaults(subtitles = Language.French, showSubtitles = SubtitleMode.Always), *film).subtitleStreamId)
    }

    @Test
    fun `subtitles show when they are asked to`() {
        fun shown(mode: SubtitleMode, audio: Language? = null, language: Language? = Language.English, vararg streams: Stream = film) = tracks(PlaybackDefaults(audio = audio, subtitles = language, showSubtitles = mode), *streams).subtitleStreamId
        assertEquals(11L, shown(SubtitleMode.Always))
        assertEquals("without a language, the device's", 11L, shown(SubtitleMode.Always, language = null))
        assertNull(shown(SubtitleMode.Never))
        assertEquals("Japanese is foreign to an English device", 11L, shown(SubtitleMode.ForeignAudio))
        assertNull("English now plays", shown(SubtitleMode.ForeignAudio, audio = Language.English))
        assertNull("Japanese is the preferred language", shown(SubtitleMode.ForeignAudio, audio = Language.Japanese))
        assertNull("audio in no known language is not called foreign", shown(SubtitleMode.ForeignAudio, streams = arrayOf(audio(1, null), subtitle(11, "eng"))))
        assertEquals("forced ones stay", 13L, shown(SubtitleMode.ForeignAudio, streams = arrayOf(audio(3, "eng"), subtitle(11, "eng"), subtitle(13, "eng", selected = true, forced = true))))
    }

    @Test
    fun `the language alone changes which subtitles, not whether they show`() {
        val french = PlaybackDefaults(subtitles = Language.French)
        assertNull(tracks(french, *film).subtitleStreamId)
        assertEquals(12L, tracks(french, audio(1, "eng"), subtitle(11, "eng", selected = true), subtitle(12, "fra")).subtitleStreamId)
    }

    @Test
    fun `home is the server's own network`() {
        val server = VerifiedServer("Den", "den", "https://den.example", "t", local = true, relay = false)
        val defaults = PlaybackDefaults(awayQuality = PlaybackQuality.P720)
        assertEquals(PlaybackQuality.Original, defaults.quality(server))
        assertEquals(PlaybackQuality.P720, defaults.quality(server.copy(local = false)))
        assertEquals(PlaybackQuality.P720, defaults.quality(server.copy(local = false, relay = true)))
    }

    @Test
    fun `every app has the same settings in the same order`() {
        assertEquals(listOf("Quality at Home", "Quality Away", "Audio Language", "Subtitle Language", "Show Subtitles"), PlaybackSetting.entries.map { it.label })
        val none = PlaybackDefaults()
        assertEquals(listOf("Original", "Original", "Set by Plex", "Set by Plex", "Set by Plex"), PlaybackSetting.entries.map { it.value(none) })
        assertEquals(listOf("Original", "1080p · 12 Mbps", "720p · 4 Mbps", "480p · 1.5 Mbps"), PlaybackSetting.HomeQuality.choices(none).map { it.label })
        assertEquals(listOf("Set by Plex", "Always", "With Foreign Audio", "Never"), PlaybackSetting.ShowSubtitles.choices(none).map { it.label })
        for (setting in PlaybackSetting.entries) for (choice in setting.choices(none)) assertEquals(choice.label, setting.value(choice.result))
    }

    @Test
    fun `a language is known by any of its codes`() {
        assertEquals(Language.German, Language.of("ger"))
        assertEquals(Language.Portuguese, Language.of("pt-BR"))
        assertNull(Language.of("und"))
        assertNull(Language.of(null))
    }

    @Serializable
    private data class Vectors(val cases: List<Case>)

    @Serializable
    private data class Case(val name: String, val device: String? = null, val preferences: Preferences, val streams: List<Stream>, val expect: Expected)

    @Serializable
    private data class Preferences(val audio: String? = null, val subtitles: String? = null, val show: String)

    @Serializable
    private data class Expected(val audio: Long? = null, val subtitle: Long? = null)

    @Test
    fun `every app decides the shared cases the same way`() {
        val path = checkNotNull(System.getProperty("multiplex.preferenceVectors")) { "Gradle did not say where the shared cases are" }
        val cases = PlexJson.decodeFromString(Vectors.serializer(), File(path).readText()).cases
        assertTrue("the file has cases", cases.isNotEmpty())
        val shows = mapOf("plex" to SubtitleMode.Plex, "always" to SubtitleMode.Always, "foreign" to SubtitleMode.ForeignAudio, "never" to SubtitleMode.Never)
        val wrong = cases.mapNotNull { case ->
            val defaults = PlaybackDefaults(audio = Language.of(case.preferences.audio), subtitles = Language.of(case.preferences.subtitles), showSubtitles = shows.getValue(case.preferences.show))
            val tracks = defaults.tracks(Part("/part", id = 1, streams = case.streams), Language.of(case.device))
            val expected = StreamSelection(case.expect.audio, case.expect.subtitle)
            "${case.name}: expected $expected, was $tracks".takeIf { tracks != expected }
        }
        assertEquals(emptyList<String>(), wrong)
    }
}
