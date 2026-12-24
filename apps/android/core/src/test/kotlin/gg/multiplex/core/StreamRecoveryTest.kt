package gg.multiplex.core

import gg.multiplex.core.playback.StreamRecovery
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class StreamRecoveryTest {
    private var now = 0L
    private val recovery = StreamRecovery { now }

    @Test
    fun `a dropped stream reopens after every long pause`() {
        assertTrue(recovery.reopens(404))
        now = 300_000
        assertTrue(recovery.reopens(404))
    }

    @Test
    fun `a stream that drops again at once is not reopened again`() {
        assertTrue(recovery.reopens(404))
        now = 5_000
        assertFalse(recovery.reopens(404))
    }

    @Test
    fun `other refusals are not a dropped stream`() {
        assertFalse(recovery.reopens(401))
        assertFalse(recovery.reopens(503))
        assertTrue(recovery.reopens(404))
    }
}
