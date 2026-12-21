package gg.multiplex.android

import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlaySocketListener
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.async
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** SyncPlay `Set.ready` is the player's automatic buffer signal, never a manual ready-up button. */
class WatchTogetherTest {
    private val roomItem = NowPlaying("1", "Heat", null, null, MediaTrack.Video, live = false)

    private fun active(
        positionMs: Long = 0,
        bufferedPositionMs: Long = positionMs,
        durationMs: Long? = 10_200_000,
        buffering: Boolean = false,
        error: String? = null,
        nowPlaying: NowPlaying = roomItem,
    ) = PlaybackStatus.Active(
        nowPlaying = nowPlaying,
        positionMs = positionMs,
        durationMs = durationMs,
        paused = true,
        buffering = buffering,
        rate = 1f,
        hasNext = false,
        sampledAtMs = 0,
        error = error,
        bufferedPositionMs = bufferedPositionMs,
    )

    private val buffered = active(bufferedPositionMs = WatchTogether.READY_BUFFER_MS)

    @Test
    fun `a seat is ready only with the room item buffered ahead on an open link`() {
        assertTrue(WatchTogether.seatReady(LinkState.Open, buffered, roomItem.ratingKey))
        assertTrue(WatchTogether.seatReady(LinkState.Open, active(60_000, 60_000 + WatchTogether.READY_BUFFER_MS), roomItem.ratingKey))
        assertFalse("not enough buffered", WatchTogether.seatReady(LinkState.Open, active(bufferedPositionMs = WatchTogether.READY_BUFFER_MS - 1), roomItem.ratingKey))
        assertFalse("STATE_BUFFERING", WatchTogether.seatReady(LinkState.Open, buffered.copy(buffering = true), roomItem.ratingKey))
        assertFalse("STATE_IDLE after an error", WatchTogether.seatReady(LinkState.Open, buffered.copy(error = "Playback stopped"), roomItem.ratingKey))
        assertFalse("nothing loaded", WatchTogether.seatReady(LinkState.Open, PlaybackStatus.Idle, roomItem.ratingKey))
        assertFalse("other media", WatchTogether.seatReady(LinkState.Open, buffered.copy(nowPlaying = roomItem.copy(ratingKey = "2")), roomItem.ratingKey))
        assertFalse("no room item", WatchTogether.seatReady(LinkState.Open, buffered, null))
        listOf(LinkState.Idle, LinkState.Connecting, LinkState.Closed).forEach {
            assertFalse("link $it", WatchTogether.seatReady(it, buffered, roomItem.ratingKey))
        }
    }

    @Test
    fun `media buffered to its end is ready, and live needs any prepared buffer`() {
        assertTrue(WatchTogether.seatReady(LinkState.Open, active(positionMs = 5_000, bufferedPositionMs = 8_000, durationMs = 8_000), roomItem.ratingKey))
        assertFalse(WatchTogether.seatReady(LinkState.Open, active(positionMs = 5_000, bufferedPositionMs = 7_999, durationMs = 8_000), roomItem.ratingKey))
        val live = roomItem.copy(live = true)
        assertTrue(WatchTogether.seatReady(LinkState.Open, active(1_000, 3_000, durationMs = null, nowPlaying = live), roomItem.ratingKey))
        assertFalse(WatchTogether.seatReady(LinkState.Open, active(1_000, 1_000, durationMs = null, nowPlaying = live), roomItem.ratingKey))
    }

    @Test
    fun `ready reports are deduplicated and start over on each connection`() {
        val report = ReadyReport()
        assertNull("nothing goes out while connecting", report.next(LinkState.Connecting, ready = false))
        assertEquals(false, report.next(LinkState.Open, ready = false))
        assertNull(report.next(LinkState.Open, ready = false))
        assertEquals(true, report.next(LinkState.Open, ready = true))
        assertNull(report.next(LinkState.Open, ready = true))
        assertNull(report.next(LinkState.Closed, ready = false))
        assertEquals("a reconnect resends the current readiness", true, report.next(LinkState.Open, ready = true))
        report.undelivered()
        assertEquals("an undelivered report is sent again", true, report.next(LinkState.Open, ready = true))
    }

    @Test
    fun `the roster shows readiness read-only as Ready or Buffering`() {
        assertEquals("Ready", WatchTogether.seatStatus(true))
        assertEquals("Buffering", WatchTogether.seatStatus(false))
        assertEquals("Waiting", WatchTogether.seatStatus(null))
    }

    @Test
    fun `the room UI has no manual ready toggle`() {
        val sources = File(System.getProperty("multiplex.appSources") ?: error("multiplex.appSources system property is not set by Gradle"))
        val all = sources.walkTopDown().filter { it.isFile && it.extension == "kt" }.toList()
        assertTrue(all.size > 20)
        all.forEach { file ->
            val text = file.readText()
            listOf("I'm ready", "Not ready", "onReady", "onToggleReady").forEach {
                assertFalse("${file.name} still offers a manual ready toggle ($it)", text.contains(it))
            }
        }
    }

    private class Room {
        val sent = mutableListOf<String>()
        lateinit var listener: SyncPlaySocketListener
        val session = SyncPlaySession(
            SyncPlayOptions(url = "ws://emulator/ws", token = "t", room = "room-1", username = "augie"),
            transport = { _, l ->
                listener = l
                object : SyncPlaySocket {
                    override fun send(text: String): Boolean = sent.add(text)
                    override fun close(code: Int, reason: String) = Unit
                }
            },
            clock = { 1_000 },
        )
        val readyFrames get() = sent.filter { it.contains("\"ready\"") }

        suspend fun TestScope.connect() {
            val connecting = async(start = CoroutineStart.UNDISPATCHED) { session.connect(timeoutMs = 5_000) }
            listener.onOpen()
            listener.onMessage("""{"Hello":{"version":"1.6.4","username":"augie","room":{"name":"room-1"}}}""")
            listener.onMessage("""{"State":{"commandId":1,"playstate":{"paused":true,"position":0.0}}}""")
            assertEquals(PlexResult.ok(Unit), connecting.await())
        }
    }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test
    fun `player buffering drives Set ready automatically, and a reconnect resends it`() = runTest {
        val room = Room()
        val status = MutableStateFlow<PlaybackStatus>(PlaybackStatus.Idle)
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
            WatchTogether.reportReadiness(room.session, status, roomItem.ratingKey)
        }
        val ready = """{"Set":{"ready":{"isReady":true}}}"""
        val notReady = """{"Set":{"ready":{"isReady":false}}}"""

        status.value = active(buffering = true)
        assertEquals("nothing is sent before the link opens", emptyList<String>(), room.readyFrames)
        with(room) { connect() }
        assertEquals(listOf(notReady), room.readyFrames)

        status.value = active(bufferedPositionMs = 4_000)
        assertEquals("prepared but under the threshold stays not ready, unsent", listOf(notReady), room.readyFrames)
        status.value = buffered
        status.value = buffered.copy(sampledAtMs = 250)
        assertEquals(listOf(notReady, ready), room.readyFrames)

        status.value = buffered.copy(buffering = true)
        assertEquals(listOf(notReady, ready, notReady), room.readyFrames)
        status.value = buffered

        room.listener.onClosed(1006, "dropped")
        assertEquals(LinkState.Closed, room.session.state.value.link)
        with(room) { connect() }
        assertEquals(listOf(notReady, ready, notReady, ready, ready), room.readyFrames)
    }
}
