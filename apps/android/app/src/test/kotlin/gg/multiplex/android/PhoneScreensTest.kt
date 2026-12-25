package gg.multiplex.android

import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material3.Text
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.screens.hubShelves
import gg.multiplex.android.ui.theme.MultiplexTheme
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.MediaItem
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
    fun `two hubs with one identifier are both shown`() {
        val hubs = listOf("Top Rated", "More Top Rated").map { Hub("movie.toprated", it, items = listOf(movie("1", "Heat"))) }
        compose.setContent { MultiplexTheme { LazyColumn { hubShelves(hubs) { Text(it.title) } } } }
        hubs.forEach { compose.onNodeWithText(it.title).assertExists() }
    }
}
