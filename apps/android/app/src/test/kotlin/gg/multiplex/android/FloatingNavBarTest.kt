package gg.multiplex.android

import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.Size
import gg.multiplex.android.ui.Destination
import gg.multiplex.android.ui.selectorBounds
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class FloatingNavBarTest {
    private val row = Size(290f, 56f)
    private val tabs = Destination.entries.size

    private fun bounds(position: Float, rtl: Boolean = false, press: Float = 0f, speed: Float = 0f): Rect =
        selectorBounds(row, tabs, position, rtl, press, speed, swell = 2f, stretch = 8f, squash = 2f)

    @Test
    fun `at rest the selector covers exactly its tab`() {
        assertEquals(Rect(0f, 0f, 145f, 56f), bounds(0f))
        assertEquals(Rect(145f, 0f, 290f, 56f), bounds(1f))
        assertEquals(bounds(1f), bounds(0f, rtl = true))
    }

    @Test
    fun `pressed, stretched or overshooting, the selector stays inside the capsule's inset`() {
        for (position in listOf(-0.1f, 0f, 0.3f, 0.5f, 1f, 1.1f)) for (rtl in listOf(true, false)) {
            val b = bounds(position, rtl, press = 1f, speed = 1f)
            assertTrue("$position $b", b.left >= -4f && b.right <= row.width + 4f && b.top >= -4f && b.bottom <= row.height + 4f)
        }
    }

    @Test
    fun `mid-swipe it stretches evenly around its centre`() {
        assertEquals(Rect(64.5f, 2f, 225.5f, 54f), bounds(0.5f, speed = 1f))
    }
}
