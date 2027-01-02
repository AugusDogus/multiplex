package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.KeptAnswers
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.valueOrNull
import gg.multiplex.core.reach.ServerLoss
import gg.multiplex.core.reach.Servers
import java.io.File
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.playback.ProgressReport
import gg.multiplex.core.playback.ViewingReporter
import kotlinx.coroutines.async
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.StandardTestDispatcher
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** What is shown of a library while its server does not answer, and what never gets onto the disk. */
@OptIn(ExperimentalCoroutinesApi::class)
class KeptAnswersTest {
    @get:Rule
    val folder = TemporaryFolder()

    private fun TestScope.answers(limitBytes: Long = 1_000_000) = KeptAnswers(folder.root, CoroutineScope(coroutineContext), limitBytes, StandardTestDispatcher(testScheduler))
    private val files get() = folder.root.walk().filter(File::isFile).toList()

    @Test
    fun `an answer is there for its profile, server and request only, and gone after signing out`() = runTest {
        val kept = answers()
        kept.keep("anna", "haus", "/hubs", "for Anna", secret = "t1")
        advanceUntilIdle()
        assertEquals("for Anna", answers().read("anna", "haus", "/hubs"))
        assertNull("another profile", kept.read("ben", "haus", "/hubs"))
        assertNull(kept.read("anna", "cabin", "/hubs"))

        val asked = kept.season
        kept.wipe()
        advanceUntilIdle()
        assertNull(kept.read("anna", "haus", "/hubs"))
        kept.keep("anna", "haus", "/hubs", "asked before, answered after", secret = "t1", asked = asked)
        advanceUntilIdle()
        assertTrue("$files", files.isEmpty())
    }

    @Test
    fun `no token reaches the disk, also not in the address of a picture`() = runTest {
        val kept = answers()
        kept.keep("anna", "haus", "/a", """{"thumb":"/photo?url=x&X-Plex-Token=other1&w=2","authToken":"other2","k":"t0ken"}""", secret = "t0ken")
        advanceUntilIdle()
        assertEquals("""{"thumb":"/photo?url=x&X-Plex-Token=&w=2","authToken":"","k":""}""", kept.read("anna", "haus", "/a"))
        assertFalse(files.any { "haus" in it.path || "anna" in it.path })
    }

    @Test
    fun `what was not used for longest makes room, and an older version is thrown away`() = runTest {
        File(folder.root, "v0").apply { mkdirs() }.resolve("old").writeText("old")
        val kept = answers(limitBytes = 1_000)
        for (n in 1..9) {
            kept.keep("anna", "haus", "/$n", "x".repeat(110), secret = "")
            advanceUntilIdle()
            files.filter { it.lastModified() > 100_000 }.forEach { it.setLastModified(n * 1_000L) }
        }
        assertFalse(File(folder.root, "v0").exists())
        assertTrue("$files", files.sumOf { it.length() } <= 1_000)
        kept.read("anna", "haus", "/1")
        kept.keep("anna", "haus", "/10", "x".repeat(110), secret = "")
        advanceUntilIdle()
        assertEquals("used just now", 110, kept.read("anna", "haus", "/1")?.length)
        assertNull(kept.read("anna", "haus", "/2"))
        assertEquals(110, kept.read("anna", "haus", "/10")?.length)
    }

    private fun MockWebServer.haus(token: String = "t1") = VerifiedServer("Haus", "haus", url("/").toString().trimEnd('/'), token, local = true, relay = false)
    private fun titles(vararg names: String) = MockResponse.Builder().code(200)
        .body("""{"MediaContainer":{"Metadata":[${names.joinToString(",") { """{"ratingKey":"$it","key":"/library/metadata/$it","type":"movie","title":"$it"}""" }}]}}""").build()

    @Test
    fun `a library that was opened is there without its server, and what cannot be read is dropped`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val kept = answers()
            val servers = Servers().apply { open("anna", listOf(pms.haus())) }
            val client = LibraryClient(PlexHttp(OkHttpClient(), ClientIdentity("device")), servers, kept)
            pms.enqueue(titles("Heat"))
            assertEquals(listOf("Heat"), client.children(pms.haus(), "7").valueOrNull()?.map { it.title })
            advanceUntilIdle()

            // Remembered from last time, without a token.
            val remembered = pms.haus(token = "")
            assertEquals(listOf("Heat"), client.kept().children(remembered, "7").valueOrNull()?.map { it.title })
            assertNull(client.kept("ben").children(remembered, "7").valueOrNull())
            assertEquals("no server was asked", 1, pms.requestCount)

            files.single().writeText("{ half an ans")
            assertNull(client.kept().children(remembered, "7").valueOrNull())
            advanceUntilIdle()
            assertTrue(files.isEmpty())
        }
    }

    @Test
    fun `a page asks its server where it is now, not where it was, and does not ask one that is gone`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val servers = Servers()
            val client = LibraryClient(PlexHttp(OkHttpClient(), ClientIdentity("device")), servers, answers())
            val moved = pms.haus().copy(uri = "http://127.0.0.1:1", accessToken = "")
            servers.open("anna", listOf(pms.haus()))
            pms.enqueue(titles("Heat"))
            assertEquals("Heat", client.metadata(moved, "7").valueOrNull()?.title)
            assertEquals("t1", pms.takeRequest().headers["X-Plex-Token"])

            servers.setGone("haus", ServerLoss.Failing)
            val error = client.metadata(moved, "7").errorOrNull()
            assertEquals("Cannot reach Haus. It answers, but only with an error. It may still be starting. Try again in a moment.", error?.message)
            assertTrue(error is PlexError.Network)
            assertEquals(1, pms.requestCount)

            // Of an account that does not have it any more.
            servers.open("ben", emptyList())
            assertTrue(client.metadata(moved, "7").errorOrNull() is PlexError.Network)
        }
    }

    @Test
    fun `nothing that one profile asked for goes out with the sign-in of the next`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val servers = Servers()
            val client = LibraryClient(PlexHttp(OkHttpClient(), ClientIdentity("device")), servers, answers())
            servers.open("anna", listOf(pms.haus(token = "")))
            val waits = async { client.scrobble(pms.haus(token = ""), "7") }
            runCurrent()
            servers.open("ben", listOf(pms.haus(token = "t2")))
            assertTrue("$waits", waits.await().errorOrNull() is PlexError.Network)
            assertEquals(0, pms.requestCount)

            val report = ProgressReport("7", TimelineState.Stopped, 60_000, 600_000)
            val key = DownloadKey("anna", "haus", "7")
            pms.enqueue(MockResponse.Builder().code(200).build())
            assertTrue(ViewingReporter(client).send(pms.haus(), key, report) is PlexResult.Ok)
            assertEquals("t1", pms.takeRequest().headers["X-Plex-Token"])
            assertTrue("it stays on this device", ViewingReporter(client).send(pms.haus(token = ""), key, report) is PlexResult.Err)
            assertEquals(1, pms.requestCount)
        }
    }
}
