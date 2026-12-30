package gg.multiplex.core

import gg.multiplex.core.reach.Attempt
import gg.multiplex.core.reach.ReachWhy
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.ServerChoice
import gg.multiplex.core.reach.ServerWatch
import gg.multiplex.core.reach.Unreached
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** When a server counts as gone, and what happens once it is back. */
@OptIn(ExperimentalCoroutinesApi::class)
class ServerWatchTest {
    private class Haus(scope: TestScope) {
        var isUp = true
        var hasHome = true
        val ends = mutableListOf<Attempt<String>>()
        var isWatched = true
        var looks = 0
        var tries = 0
        val back = mutableListOf<String>()
        val opened = mutableListOf<String>()
        private val why = Unreached(ReachWhy.Server, ServerChoice("haus", "Haus", reachable = false))
        val watch = ServerWatch<String>(
            scope.backgroundScope,
            { scope.currentTime },
            isWatched = { isWatched },
            look = { looks++; why.takeUnless { isUp } },
            reopen = { _, _ -> tries++; if (!hasHome) Attempt.Over else if (isUp) Attempt.Opened("Haus") else Attempt.Failed(why) },
            first = { _, why -> Reaching("Haus", "Augie", failure = why) },
            onEnd = { _, end -> ends += end; if (end is Attempt.Opened) opened += end.value },
            onBack = { back += it },
        )
        val title get() = watch.gone.value["haus"]?.title
    }

    @Test
    fun `one lost request says nothing, and is made again once`() = runTest {
        val haus = Haus(this)
        haus.watch.doubt("haus", missed = true)
        haus.watch.doubt("haus", missed = true)
        advanceTimeBy(2_000)
        assertNull(haus.title)
        assertEquals(1, haus.looks)
        assertEquals(listOf("haus"), haus.back)
        // It fails again and again, on a server that is there.
        repeat(5) {
            haus.watch.doubt("haus", missed = true)
            advanceTimeBy(2_000)
        }
        assertEquals(listOf("haus"), haus.back)
        assertNull(haus.title)
        val looks = haus.looks
        advanceTimeBy(600_000)
        assertEquals("a server that answers is not asked", looks, haus.looks)
        assertEquals(0, haus.tries)
    }

    @Test
    fun `a server that is gone is said to be, tried every half minute, and read again once it is back`() = runTest {
        val haus = Haus(this)
        haus.isUp = false
        haus.watch.doubt("haus", missed = true)
        advanceTimeBy(1_500)
        assertEquals("Cannot reach Haus", haus.title)
        advanceTimeBy(120_000)
        val before = haus.tries
        advanceTimeBy(60_000)
        assertTrue("${haus.tries - before} tries in a minute", haus.tries - before in 1..3)
        haus.isUp = true
        haus.watch.again("haus")
        runCurrent()
        assertNull(haus.title)
        assertEquals(listOf("Haus"), haus.opened)
        assertEquals(listOf("haus"), haus.back)
        val tries = haus.tries
        advanceTimeBy(600_000)
        assertEquals(tries, haus.tries)
    }

    @Test
    fun `pages that keep asking do not have a server that is gone tried without a pause`() = runTest {
        val haus = Haus(this)
        haus.isUp = false
        haus.watch.doubt("haus", missed = true)
        advanceTimeBy(1_500)
        val before = haus.tries
        repeat(300) {
            haus.watch.wanted("haus")
            advanceTimeBy(100)
        }
        assertTrue("${haus.tries - before} tries in half a minute", haus.tries - before in 5..12)
    }

    @Test
    fun `a Home that was left ends the watch quietly, and is no refused sign-in`() = runTest {
        val haus = Haus(this)
        haus.isUp = false
        haus.watch.doubt("haus", missed = true)
        advanceTimeBy(1_500)
        haus.hasHome = false
        haus.watch.again("haus")
        runCurrent()
        assertEquals(listOf<Attempt<String>>(Attempt.Over), haus.ends)
        assertNull(haus.title)
        assertTrue(haus.back.isEmpty())
        val tries = haus.tries
        advanceTimeBy(600_000)
        assertEquals(tries, haus.tries)
    }

    @Test
    fun `a page that opens has a server looked at that is gone, and nobody asks for one no page is on`() = runTest {
        val haus = Haus(this)
        haus.isUp = false
        haus.watch.doubt("haus", missed = false)
        advanceTimeBy(100_000)
        haus.isUp = true
        haus.watch.wanted("haus")
        runCurrent()
        assertNull(haus.title)

        haus.isUp = false
        haus.watch.doubt("haus", missed = true)
        advanceTimeBy(1_500)
        haus.isWatched = false
        haus.watch.leaveUnwatched()
        assertNull(haus.title)
        val tries = haus.tries
        haus.watch.doubt("haus", missed = true)
        advanceTimeBy(600_000)
        assertEquals(tries, haus.tries)
    }
}
