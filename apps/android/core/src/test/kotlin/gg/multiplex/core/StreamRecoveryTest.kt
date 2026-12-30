package gg.multiplex.core

import gg.multiplex.core.playback.FilmLength
import gg.multiplex.core.playback.StreamRecovery
import gg.multiplex.core.reach.ServerLoss
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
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

    @Test
    fun `a server that restarts twice in a row is asked for the stream both times`() {
        assertTrue(recovery.reopens(404))
        now = 5_000
        recovery.retryDelayMs(ServerLoss.Silent)
        recovery.flows()
        now = 9_000
        assertTrue(recovery.reopens(404))
    }

    @Test
    fun `a server that does not answer is asked every few seconds, for ten minutes after the last of the film was played`() {
        assertEquals(listOf(1_000L, 2_000L, 3_000L, 3_000L), List(4) { recovery.retryDelayMs(ServerLoss.Silent) })
        now = 400_000
        assertEquals("there is still some to play", 3_000L, recovery.retryDelayMs(ServerLoss.Silent))
        recovery.ranOut()
        now = 999_000
        assertEquals(3_000L, recovery.retryDelayMs(ServerLoss.Failing))
        now = 1_000_000
        assertNull(recovery.retryDelayMs(ServerLoss.Failing))
        assertFalse(recovery.goesOn())
    }

    @Test
    fun `a film paused for long goes on trying once it has nothing left to play`() {
        recovery.retryDelayMs(ServerLoss.Silent)
        now = 3_600_000
        assertNull("nobody waits for it", recovery.retryDelayMs(ServerLoss.Silent))
        assertTrue(recovery.goesOn())
        assertNotNull(recovery.retryDelayMs(ServerLoss.Silent))
        now += StreamRecovery.PATIENCE_MS
        assertFalse(recovery.goesOn())
    }

    @Test
    fun `the viewer hears of it only when nothing is left to play, and not about one lost request`() {
        recovery.ranOut()
        recovery.retryDelayMs(ServerLoss.Silent)
        assertNull(recovery.waitsFor)
        recovery.retryDelayMs(ServerLoss.Failing)
        assertEquals(ServerLoss.Failing, recovery.waitsFor)
        recovery.plays()
        assertNull(recovery.waitsFor)
        recovery.ranOut()
        assertEquals(ServerLoss.Failing, recovery.waitsFor)
        recovery.flows()
        assertNull(recovery.waitsFor)
        recovery.retryDelayMs(ServerLoss.Silent, tookMs = 8_000)
        assertEquals("a long silence says enough", ServerLoss.Silent, recovery.waitsFor)
    }

    @Test
    fun `a new film and Try Again start the ten minutes over`() {
        recovery.ranOut()
        recovery.retryDelayMs(ServerLoss.Silent)
        now = StreamRecovery.PATIENCE_MS
        assertNull(recovery.retryDelayMs(ServerLoss.Silent))
        recovery.reset()
        recovery.ranOut()
        assertEquals(1_000L, recovery.retryDelayMs(ServerLoss.Silent))
    }

    @Test
    fun `a stream that ends minutes before its film is cut`() {
        assertTrue(FilmLength.isCut(400_000, 888_000))
        assertFalse(FilmLength.isCut(886_000, 888_000))
        assertFalse("rounding", FilmLength.isCut(8_000, 14_000))
        assertFalse(FilmLength.isCut(400_000, null))
    }
}
