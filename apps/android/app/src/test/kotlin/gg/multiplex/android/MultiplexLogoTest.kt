package gg.multiplex.android

import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.vector.VectorPath
import androidx.compose.ui.graphics.vector.addPathNodes
import gg.multiplex.android.ui.primitives.MULTIPLEX_LOGO_PATH
import gg.multiplex.android.ui.primitives.MultiplexLogoVector
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class MultiplexLogoTest {
    @Test
    fun drawsTheExactLoopedSquareMarkAsARoundStroke() {
        assertEquals("M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3", MULTIPLEX_LOGO_PATH)
        assertEquals(24f, MultiplexLogoVector.viewportWidth)
        assertEquals(24f, MultiplexLogoVector.viewportHeight)
        val path = MultiplexLogoVector.root.single() as VectorPath
        assertEquals(addPathNodes(MULTIPLEX_LOGO_PATH), path.pathData)
        assertNull(path.fill)
        assertEquals(2f, path.strokeLineWidth)
        assertEquals(StrokeCap.Round, path.strokeLineCap)
        assertEquals(StrokeJoin.Round, path.strokeLineJoin)
    }
}
