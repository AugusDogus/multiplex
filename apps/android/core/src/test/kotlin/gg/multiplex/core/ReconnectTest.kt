package gg.multiplex.core

import gg.multiplex.core.discovery.Resource
import gg.multiplex.core.discovery.ServerSurvey
import gg.multiplex.core.discovery.UnreachableServer
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.reach.Attempt
import gg.multiplex.core.reach.NextTry
import gg.multiplex.core.reach.ReachWhy
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.Reconnect
import gg.multiplex.core.reach.Unreached
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Deferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.async
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Waiting for a server that does not answer: when it is tried, what ends it, and what the viewer reads. */
@OptIn(ExperimentalCoroutinesApi::class)
class ReconnectTest {
    private val off = Attempt.Failed(Unreached(ReachWhy.Server))

    /** Tries answered by hand, on the test's clock. */
    private class Tries(scope: TestScope) {
        val answers = mutableListOf<CompletableDeferred<Attempt<String>>>()
        val link = Reconnect(Reaching("Haus", "Augie"), { scope.currentTime }) { CompletableDeferred<Attempt<String>>().also(answers::add).await() }
        val end: Deferred<Attempt<String>> = scope.backgroundScope.async { link.run() }
    }

    private fun tries(scope: TestScope) = Tries(scope).also { scope.runCurrent() }

    @Test
    fun `it is tried again after 3 s, then twice as long each time, up to half a minute`() = runTest {
        val tries = tries(this)
        for (wait in listOf(3L, 6, 12, 24, 30, 30)) {
            tries.answers.last().complete(off)
            runCurrent()
            assertEquals("Trying again in $wait s", tries.link.state.value.status(currentTime))
            val before = tries.answers.size
            advanceTimeBy(wait * 1_000)
            assertEquals(before, tries.answers.size)
            runCurrent()
            assertEquals(before + 1, tries.answers.size)
        }
        tries.answers.last().complete(Attempt.Opened("Haus"))
        assertEquals(Attempt.Opened("Haus"), tries.end.await())
        assertFalse("the first try failed at once", tries.link.state.value.slow)
    }

    @Test
    fun `a first try without an answer is called slow after six seconds, and goes on`() = runTest {
        val tries = tries(this)
        advanceTimeBy(6_000)
        assertFalse(tries.link.state.value.hasCard)
        runCurrent()
        assertEquals("Waiting for Haus", tries.link.state.value.title)
        assertEquals("Still trying", tries.link.state.value.status(currentTime))
        assertEquals(1, tries.answers.size)
        tries.answers.single().complete(Attempt.Opened("Haus"))
        assertEquals(Attempt.Opened("Haus"), tries.end.await())
    }

    @Test
    fun `only a refused sign-in ends it otherwise`() = runTest {
        val tries = tries(this)
        tries.answers.single().complete(Attempt.Refused)
        assertEquals(Attempt.Refused, tries.end.await())
    }

    @Test
    fun `it stops without a word about the sign-in once nobody needs it`() = runTest {
        val tries = tries(this)
        tries.answers.single().complete(Attempt.Over)
        assertEquals(Attempt.Over, tries.end.await())
    }

    @Test
    fun `the notice says what there is to see, and never that a server which answers with an error has yet to answer`() {
        val starting = Reaching("Haus", "Augie", Unreached(ReachWhy.ServerError))
        assertEquals("It answers, but only with an error. It may still be starting. What is missing here comes as soon as it is back.", starting.notice(homeBlocked = false, lacks = true))
        assertTrue(starting.notice(homeBlocked = false, lacks = false).endsWith("You are seeing what was here last time."))
    }

    @Test
    fun `Try Again skips the wait, and a network that is back also gives up on the try from before it`() = runTest {
        val tries = tries(this)
        tries.link.again()
        runCurrent()
        assertEquals("one is under way", 1, tries.answers.size)
        tries.link.again(restart = true)
        runCurrent()
        assertEquals(2, tries.answers.size)
        assertTrue(tries.answers.first().isCancelled || !tries.answers.first().isCompleted)
        tries.answers.last().complete(off)
        runCurrent()
        assertEquals("the tap while it was under way is spent", 2, tries.answers.size)
        tries.link.again()
        runCurrent()
        assertEquals(3, tries.answers.size)
    }

    @Test
    fun `nothing moves under a viewer who is busy, and it goes on once they are done`() = runTest {
        val tries = tries(this)
        tries.answers.last().complete(off)
        runCurrent()
        tries.link.hold(true)
        advanceTimeBy(60_000)
        assertEquals(1, tries.answers.size)
        tries.link.hold(false)
        runCurrent()
        assertEquals(2, tries.answers.size)
        tries.link.hold(true)
        tries.answers.last().complete(Attempt.Opened("Haus"))
        runCurrent()
        assertTrue(tries.end.isActive)
        tries.link.hold(false)
        assertEquals(Attempt.Opened("Haus"), tries.end.await())
    }

    @Test
    fun `it says what it waits for, why, and that the viewer is still signed in`() {
        val first = Reaching("Haus", "Augie")
        assertEquals("Connecting to Haus" to "Signed in as Augie", first.connecting to first.signedIn)
        assertEquals("Connecting to your Plex server", Reaching().connecting)
        for (why in ReachWhy.entries) {
            val card = first.copy(failure = Unreached(why), next = NextTry.Waiting(3_000))
            assertTrue(card.reason.endsWith("You are still signed in as Augie."))
            val title = when (why) {
                ReachWhy.NoServers -> "No server to connect to"
                ReachWhy.Plex, ReachWhy.PlexError -> "Cannot reach plex.tv"
                else -> "Cannot reach Haus"
            }
            assertEquals(title, card.title)
        }
        assertEquals(
            "It says where your servers are, and it does not answer. Check this device's network connection. You are still signed in as Augie.",
            first.copy(failure = Unreached(ReachWhy.Plex)).reason,
        )
        assertEquals("Trying again in 3 s", first.copy(next = NextTry.Waiting(3_000)).status(1))
    }

    private fun http(status: Int) = PlexError.Http("Load", "https://haus", status, "HTTP $status")
    private val network = PlexError.Network("Load", "https://haus", "refused", "unreachable")

    @Test
    fun `only a 401 from plex tv is a refused sign-in`() {
        assertNull(Unreached.ofPlex(http(401)))
        for (status in listOf(403, 429, 500, 503)) assertEquals("HTTP $status", ReachWhy.PlexError, Unreached.ofPlex(http(status))?.why)
        assertEquals(ReachWhy.Plex, Unreached.ofPlex(network)?.why)

        val haus = VerifiedServer("Haus", "haus", "https://haus", "t", local = true, relay = false)
        val survey = ServerSurvey(listOf(haus, haus.copy(name = "Cabin", machineIdentifier = "cabin")), emptyList())
        assertEquals(ReachWhy.Refused, Unreached.ofServer("haus", survey, http(401)).why)
        val failed = Unreached.ofServer("haus", survey, http(500))
        assertEquals(ReachWhy.ServerError, failed.why)
        assertEquals("Haus" to "Cabin", failed.server?.name to failed.other?.name)
        assertEquals(ReachWhy.Server, Unreached.ofServer("haus", survey, network).why)
    }

    @Test
    fun `an offline server is named, and only one that answers is offered`() {
        fun gone(name: String, answered: Boolean) =
            UnreachableServer(Resource(name, "PMS", "server", name.lowercase()), PlexError.ServerUnreachable(name, name.lowercase(), emptyList(), "off", answered))
        val haus = gone("Haus", answered = false)
        val survey = ServerSurvey(emptyList(), listOf(haus, gone("Cabin", answered = true)))
        val unreached = Unreached.ofUnverified(haus, survey)
        assertEquals(ReachWhy.Server to "Haus", unreached.why to unreached.server?.name)
        assertNull(unreached.other)
        assertEquals(ReachWhy.ServerError, Unreached.ofUnverified(survey.unreachable[1], survey).why)
    }
}
