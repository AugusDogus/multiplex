package gg.multiplex.android

import gg.multiplex.android.playback.QueuedPlaces
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class QueuedPlacesTest {
    private val places = QueuedPlaces()

    @Test
    fun `the next chapter goes on where it was left, and a song from its beginning`() {
        assertNull("it opened at its place", places.enter("1", 90_000, loaded = true))
        assertEquals(60_000L, places.enter("2", 60_000, loaded = false))
        assertNull(places.enter("3", 0, loaded = false))
    }

    @Test
    fun `going back to a chapter starts it over, and a new queue knows nothing of the last`() {
        places.enter("1", 90_000, loaded = true)
        places.enter("2", 60_000, loaded = false)
        assertNull(places.enter("1", 90_000, loaded = false))
        assertNull(places.enter("2", 60_000, loaded = false))
        places.enter("9", 0, loaded = true)
        assertEquals(60_000L, places.enter("2", 60_000, loaded = false))
    }

    @Test
    fun `a chapter that is loaded ahead is prepared from its place, and one that was played from its beginning`() {
        places.enter("1", 90_000, loaded = true)
        assertEquals(60_000L, places.ahead("2", 60_000))
        assertEquals(0L, places.ahead("1", 90_000))
    }
}
