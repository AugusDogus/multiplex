package gg.multiplex.android

import android.content.Context
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.playback.Language
import gg.multiplex.core.playback.PlaybackDefaults
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.SubtitleMode
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], application = android.app.Application::class)
class AppPreferencesTest {
    private fun preferences() = AppPreferences(RuntimeEnvironment.getApplication(), Endpoints.Live)

    @Test
    fun playbackSettingsOutliveTheApp() {
        assertEquals(PlaybackDefaults(), preferences().playback.value)
        val set = PlaybackDefaults(PlaybackQuality.P1080, PlaybackQuality.P480, Language.Japanese, Language.English, SubtitleMode.ForeignAudio)
        preferences().setPlayback(set)
        assertEquals(set, preferences().playback.value)
        preferences().setPlayback(set.copy(audio = null))
        assertEquals(set.copy(audio = null), preferences().playback.value)
    }

    @Test
    fun aNameThisVersionDoesNotKnowCountsAsUnset() {
        RuntimeEnvironment.getApplication().getSharedPreferences("preferences", Context.MODE_PRIVATE).edit()
            .putString("homeQuality", "P4320").putString("audioLanguage", "Klingon").putString("showSubtitles", "Sometimes").commit()
        assertEquals(PlaybackDefaults(), preferences().playback.value)
    }

    @Test
    fun chosenTracksAreKeptPerServerAndTheOldestGoFirst() {
        val preferences = preferences()
        preferences.rememberChosenTracks("den", 1)
        assertTrue(preferences().hasChosenTracks("den", 1))
        assertFalse(preferences().hasChosenTracks("cabin", 1))
        for (part in 2L..500L) preferences.rememberChosenTracks("den", part)
        preferences.rememberChosenTracks("den", 1)
        preferences.rememberChosenTracks("den", 501)
        assertTrue("chosen again since", preferences().hasChosenTracks("den", 1))
        assertFalse(preferences().hasChosenTracks("den", 2))
    }

    @Test
    fun searchesAreKeptForEachProfileUntilSigningOut() {
        val preferences = preferences()
        preferences.setSearches("robin", listOf("top gun", "silo"))
        preferences.setSearches("mika", listOf("bluey"))
        assertEquals(mapOf("robin" to listOf("top gun", "silo"), "mika" to listOf("bluey")), preferences().searches.value)
        preferences.setSearches("mika", emptyList())
        assertEquals(setOf("robin"), preferences().searches.value.keys)
        preferences.forgetSearches()
        assertEquals(emptyMap<String, List<String>>(), preferences().searches.value)
    }

    @Test
    fun theSameSearchMovesToTheFrontAndTheOldestOfFiveGoes() {
        val searches = listOf("five", "four", "three", "two", "one").reversed().fold(emptyList<String>()) { kept, words -> AppPreferences.remembering(words, kept) }
        assertEquals(listOf("five", "four", "three", "two", "one"), searches)
        assertEquals(listOf("TWO", "five", "four", "three", "one"), AppPreferences.remembering(" TWO ", searches))
        assertEquals(listOf("six", "five", "four", "three", "two"), AppPreferences.remembering("six", searches))
        assertEquals("nothing was searched for", searches, AppPreferences.remembering("  ", searches))
    }
}
