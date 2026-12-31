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
        recovery.flows(piece = true)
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
        assertFalse(recovery.reopens(null, ServerLoss.Silent))
    }

    @Test
    fun `a film paused for long goes on trying once it has nothing left to play`() {
        recovery.retryDelayMs(ServerLoss.Silent)
        now = 3_600_000
        assertNull("nobody waits for it", recovery.retryDelayMs(ServerLoss.Silent))
        assertTrue(recovery.reopens(null, ServerLoss.Silent))
        assertNotNull(recovery.retryDelayMs(ServerLoss.Silent))
        now += StreamRecovery.PATIENCE_MS
        assertFalse(recovery.reopens(null, ServerLoss.Silent))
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
        recovery.flows(piece = true)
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

    /** Opens the stream as often as it may, each time refused with [status] a second after it was asked for. The pauses before. */
    private fun pauses(status: Int): List<Long> = buildList {
        while (size < 20 && recovery.reopens(status)) {
            add(recovery.opensInMs)
            now += recovery.opensInMs + 1_000
            recovery.flows(piece = false)
        }
    }

    @Test
    fun `a server that was away gets four tries, further apart each time, whatever it says of a stream it cannot make yet`() {
        for (status in listOf(404, 400)) {
            recovery.retryDelayMs(ServerLoss.Silent)
            assertEquals("$status", listOf(0L, 3_000L, 6_000L, 9_000L), pauses(status))
        }
        assertFalse("something else is wrong", recovery.reopens(403))
    }

    @Test
    fun `the wait is told while it is opened anew, and until a piece of the film comes`() {
        recovery.retryDelayMs(ServerLoss.Silent)
        recovery.goesOn()
        assertNull("some was left to play", recovery.waitsFor)
        assertTrue(recovery.reopens(404))
        assertEquals(ServerLoss.Failing, recovery.waitsFor)
        recovery.flows(piece = false)
        assertEquals("a playlist plays nothing", ServerLoss.Failing, recovery.waitsFor)
        recovery.flows(piece = true)
        assertNull(recovery.waitsFor)
    }

    @Test
    fun `a stream that plays again is one like any other`() {
        recovery.retryDelayMs(ServerLoss.Silent)
        assertEquals(4, pauses(404).size)
        now += 31_000
        recovery.flows(piece = true)
        assertTrue(recovery.reopens(404))
        assertEquals(0L, recovery.opensInMs)
        now += 5_000
        assertFalse("dropped again at once", recovery.reopens(404))
    }

    @Test
    fun `a loss the stream itself came through leaves one try, and a server that goes away again all of them`() {
        recovery.retryDelayMs(ServerLoss.Silent)
        recovery.flows(piece = true)
        assertEquals(1, pauses(404).size)
        recovery.retryDelayMs(ServerLoss.Silent)
        assertEquals(4, pauses(404).size)
        recovery.retryDelayMs(ServerLoss.Failing)
        assertEquals("it restarted once more", 4, pauses(404).size)
    }

    @Test
    fun `once it plays again, a later jump that loads says nothing of the old loss, and the next loss is told as before`() {
        recovery.ranOut()
        repeat(2) { recovery.retryDelayMs(ServerLoss.Silent) }
        recovery.goesOn()
        recovery.ranOut()
        assertNull(recovery.waitsFor)
        recovery.retryDelayMs(ServerLoss.Silent)
        assertEquals(ServerLoss.Silent, recovery.waitsFor)
    }

    @Test
    fun `a film with enough loaded hears of the server from the rest of the app`() {
        recovery.serverAway()
        now += 200_000
        assertTrue(recovery.reopens(404))
        now += 2_000
        recovery.serverAway()
        assertEquals("the app sees it back only now, which starts nothing over", listOf(3_000L, 6_000L, 9_000L), pauses(404))
    }

    @Test
    fun `another film begun right after gets the time as well, and one begun much later does not`() {
        recovery.retryDelayMs(ServerLoss.Silent)
        now += 20_000
        recovery.reset()
        assertEquals(4, pauses(404).size)
        recovery.retryDelayMs(ServerLoss.Silent)
        now += 61_000
        recovery.reset()
        assertEquals(1, pauses(404).size)
    }

    @Test
    fun `parts a server fails to make have the stream opened anew once nothing is left, but a stream it cannot open is only asked for`() {
        for (tries in 1..5) assertNotNull("some is left to play", recovery.retryDelayMs(ServerLoss.Failing, partTries = tries))
        recovery.ranOut()
        assertNull(recovery.retryDelayMs(ServerLoss.Failing, partTries = 6))
        assertTrue(recovery.reopens(500, ServerLoss.Failing))
        repeat(20) { assertNotNull(recovery.retryDelayMs(ServerLoss.Failing)) }
    }

    @Test
    fun `what failed while the server was away does not count against the stream that is open now`() {
        recovery.ranOut()
        repeat(9) { recovery.retryDelayMs(ServerLoss.Failing) }
        // Before anybody has said that the playlist came: that is noticed on another thread, which can be late.
        assertEquals(1_000L, recovery.retryDelayMs(ServerLoss.Failing, partTries = 1))
        assertEquals(2_000L, recovery.retryDelayMs(ServerLoss.Failing, partTries = 2))
        assertNull(recovery.retryDelayMs(ServerLoss.Failing, partTries = 3))
    }

    @Test
    fun `a stream that ends minutes before its film is cut`() {
        assertTrue(FilmLength.isCut(400_000, 888_000))
        assertFalse(FilmLength.isCut(886_000, 888_000))
        assertFalse("rounding", FilmLength.isCut(8_000, 14_000))
        assertFalse(FilmLength.isCut(400_000, null))
    }
}
