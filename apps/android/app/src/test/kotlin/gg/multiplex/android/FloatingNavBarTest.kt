package gg.multiplex.android

import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import gg.multiplex.android.ui.Destination
import gg.multiplex.android.ui.itemAt
import gg.multiplex.android.ui.selectorBounds
import gg.multiplex.android.ui.settledOn
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class FloatingNavBarTest {
    private val row = Size(400f, 56f)
    private val places = Destination.places(withLiveTv = true)
    private val tabs = places.size

    private fun bounds(position: Float, rtl: Boolean = false, press: Float = 0f, speed: Float = 0f): Rect =
        selectorBounds(row, tabs, position, rtl, press, speed, swell = 2f, stretch = 8f, squash = 2f)

    @Test
    fun `at rest the selector covers exactly its tab`() {
        assertEquals(Rect(0f, 0f, 100f, 56f), bounds(0f))
        assertEquals(Rect(100f, 0f, 200f, 56f), bounds(1f))
        assertEquals(Rect(200f, 0f, 300f, 56f), bounds(2f))
        assertEquals(Rect(300f, 0f, 400f, 56f), bounds(3f))
        assertEquals(bounds(3f), bounds(0f, rtl = true))
    }

    @Test
    fun `pressed, stretched or overshooting, the selector stays inside the capsule's inset`() {
        for (position in listOf(-0.1f, 0f, 0.3f, 0.5f, 1f, 1.5f, 2f, 3f, 3.1f)) for (rtl in listOf(true, false)) {
            val b = bounds(position, rtl, press = 1f, speed = 1f)
            assertTrue("$position $b", b.left >= -4f && b.right <= row.width + 4f && b.top >= -4f && b.bottom <= row.height + 4f)
        }
    }

    @Test
    fun `mid-swipe it stretches evenly around its centre`() {
        assertEquals(Rect(42f, 2f, 158f, 54f), bounds(0.5f, speed = 1f))
    }

    @Test
    fun `a scrub selects the nearest place, past the ends too, with and without Live TV`() {
        val all = listOf(Destination.Home, Destination.Home, Destination.Library, Destination.LiveTv, Destination.Downloads, Destination.Downloads)
        assertEquals(all, listOf(-0.2f, 0.4f, 0.6f, 2.3f, 2.6f, 3.4f).map { settledOn(it, places) })
        assertEquals(Destination.Downloads, settledOn(2.3f, Destination.places(withLiveTv = false)))
    }

    @Test
    fun `a held finger enlarges the item under it, in either direction and past the ends`() {
        val under = listOf(-5f, 0f, 99f, 101f, 399f, 420f)
        assertEquals(listOf(0, 0, 0, 1, 3, 3), under.map { itemAt(it, row.width, tabs, rtl = false) })
        assertEquals(listOf(3, 3, 3, 2, 0, 0), under.map { itemAt(it, row.width, tabs, rtl = true) })
    }
}
