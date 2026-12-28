package gg.multiplex.android

import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material3.Text
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.screens.Guide
import gg.multiplex.android.ui.screens.SignInScreen
import gg.multiplex.android.ui.screens.hubShelves
import gg.multiplex.android.ui.screens.rememberGuide
import gg.multiplex.android.ui.theme.MultiplexTheme
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.MediaItem
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner

/** Real phone composables, laid out with what servers really send. */
@RunWith(RobolectricTestRunner::class)
class PhoneScreensTest {
    @get:Rule
    val compose = createComposeRule()

    private fun movie(key: String, title: String) = MediaItem(ratingKey = key, key = "/library/metadata/$key", type = "movie", title = title)

    @Test
    fun `a shelf shows an item its server listed twice once`() {
        val heat = movie("1", "Heat")
        compose.setContent { MultiplexTheme { MultiplexShelf("Recently Added", listOf(heat, movie("2", "Ronin"), heat), key = { it.ratingKey }) { Text(it.title) } } }
        compose.onAllNodesWithText("Heat").assertCountEquals(1)
        compose.onNodeWithText("Ronin").assertExists()
    }

    @Test
    fun `a guide left open is loaded again once its first hour has passed`() {
        val server = VerifiedServer("Den", "machine-den", "https://den.plex.direct:32400", "t", local = true, relay = false, owned = true)
        var now by mutableLongStateOf(0L)
        var shown: Guide = Guide.Loading
        var loads = 0
        compose.setContent {
            shown = rememberGuide(server, now) {
                loads++
                LiveTv(listOf(Dvr("dvr-1", lineup = "lineup") to emptyList()), emptyList(), windowStartMs = now, windowEndMs = now + 4 * HOUR_MS)
            }
        }
        compose.waitForIdle()
        now = LiveTv.MAX_AGE_MS - 1
        compose.waitForIdle()
        assertEquals("still current", 1, loads)
        // Plex corrects its listings as it goes, so an open guide is read again every few minutes.
        now = LiveTv.MAX_AGE_MS
        compose.waitForIdle()
        assertEquals(2, loads)
        now = 5 * HOUR_MS
        compose.waitForIdle()
        assertEquals(3, loads)
        assertEquals("programs can be tuned again", 5 * HOUR_MS, (shown as? Guide.Ready)?.tv?.windowStartMs)
    }

    @Test
    fun `while Plex's page is open, the phone offers it again and a way out, and no code`() {
        val pressed = mutableListOf<String>()
        compose.setContent { MultiplexTheme { SignInScreen(SignInStep.Browser("page"), {}, { pressed += it }, { pressed += "back" }, { pressed += "cancel" }) } }
        compose.onNodeWithText("Finish signing in on Plex").assertExists()
        compose.onNodeWithContentDescription("Waiting for Plex sign-in").assertExists()
        compose.onNodeWithText("Open Plex sign-in").performClick()
        compose.onNodeWithText("Cancel").performClick()
        assertEquals("being back in front asks Plex first", listOf("back", "page", "cancel"), pressed)
    }

    @Test
    fun `two hubs with one identifier are both shown`() {
        val hubs = listOf("Top Rated", "More Top Rated").map { Hub("movie.toprated", it, items = listOf(movie("1", "Heat"))) }
        compose.setContent { MultiplexTheme { LazyColumn { hubShelves(hubs) { Text(it.title) } } } }
        hubs.forEach { compose.onNodeWithText(it.title).assertExists() }
    }

    private companion object {
        const val HOUR_MS = 3_600_000L
    }
}
