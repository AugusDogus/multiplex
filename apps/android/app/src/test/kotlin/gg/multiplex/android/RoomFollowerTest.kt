package gg.multiplex.android

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackEngine
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.reach.ServerLoss
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.SyncplayEvent
import gg.multiplex.core.syncplay.SyncplayMachine
import kotlin.math.abs
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** A player whose jumps take the next of [loadMs], over and over, or [decodeMs] when the place is buffered. */
internal class SlowEngine(private val nowMs: () -> Long, private val loadMs: List<Long>, private val decodeMs: (Long) -> Long) : PlaybackEngine {
    private val film = NowPlaying("101", "Film", null, null, MediaTrack.Video, live = false)
    override val status = MutableStateFlow<PlaybackStatus>(active(0, paused = true, buffering = false))
    val jumps = mutableListOf<Long>()
    val rates = mutableListOf<Double>()
    var loads = 0

    /** How many times as fast as it plays its buffer fills. */
    var fill = 3.0

    /** With this its buffer grows by whole segments instead, each taking that long. */
    var segmentMs: Long? = null
    var heldMs = 0L
    var pauses = 0
    private var position = 0.0
    private var paused = true
    private var held = false
    private var rate = 1.0
    private var landsAt: Long? = null
    private var buffer = 0L..30_000L

    /** Its server is away and nothing is left to play. Without a loss it goes on with [leftMs]. */
    var leftMs = 3_000L
    var loss: ServerLoss? = null
        set(value) {
            field = value
            buffer = position.toLong()..position.toLong() + if (value == null) leftMs else 0
            tell()
        }

    private fun active(positionMs: Long, paused: Boolean, buffering: Boolean) =
        PlaybackStatus.Active(film, positionMs, 7_200_000, paused, buffering, 1f, hasNext = false, sampledAtMs = nowMs(), loading = false)

    private fun tell() {
        status.value = active(position.toLong(), paused, landsAt != null || loss != null)
            .copy(bufferedPositionMs = if (landsAt == null) buffer.last else position.toLong(), held = held, rate = rate.toFloat(), waitsFor = loss)
    }

    fun pass(ms: Long) {
        if (loss != null) return tell()
        landsAt?.let { if (nowMs() >= it) landsAt = null }
        if (landsAt == null && !paused) if (held) heldMs += ms else position += ms * rate
        val every = segmentMs
        val grown = if (every == null) (ms * fill).toLong() else if (nowMs() % every == 0L) 6_000 else 0
        if (landsAt == null) buffer = position.toLong()..buffer.last + grown
        tell()
    }

    override fun seekTo(positionMs: Long) {
        val inside = positionMs in buffer
        if (!inside) buffer = positionMs..positionMs + 2_000
        landsAt = nowMs() + if (inside) decodeMs(positionMs) else loadMs[loads++ % loadMs.size]
        position = positionMs.toDouble()
        jumps += positionMs
        tell()
    }

    fun opens(at: Long) {
        buffer = 0L..0L
        seekTo(at)
    }

    override fun play() {
        paused = false
        tell()
    }

    override fun pause() {
        paused = true
        pauses += 1
        tell()
    }

    override fun hold(held: Boolean) {
        this.held = held
        tell()
    }

    override fun setRate(rate: Double) {
        if (rate != this.rate) rates += rate
        this.rate = rate
        tell()
    }

    override fun load(queue: List<QueueEntry>, startIndex: Int, startMs: Long, autoPlay: Boolean) = Unit
    override fun skipNext() = Unit
    override fun skipPrevious() = Unit
    override fun stop() = Unit

    @Composable
    override fun VideoSurface(modifier: Modifier) = Unit
}

@OptIn(ExperimentalCoroutinesApi::class)
class RoomFollowerTest {
    /** A seat in a room that ticks once a second, on the test's own clock. */
    private class Seat(private val test: TestScope, vararg loadMs: Long, decodeMs: (Long) -> Long = { 100 }) {
        val engine = SlowEngine({ test.currentTime }, loadMs.toList(), decodeMs)
        val follower = RoomFollower(test.backgroundScope, engine, "101", { test.currentTime }, { test.currentTime })
        var room = SyncplayMachine("me", commandId = 0, paused = true, positionMs = 0, lastUpdateMs = 0)

        val offMs get() = (engine.status.value as PlaybackStatus.Active).positionMs - room.projectedPositionMs(test.currentTime)
        val holds get() = (engine.status.value as PlaybackStatus.Active).held

        fun hear(commandId: Long = room.commandId, paused: Boolean = room.paused, positionMs: Long = room.projectedPositionMs(test.currentTime)) {
            val measured = WatchTogether.measuredPositionMs(engine.status.value, "101", test.currentTime)
            val step = room.step(SyncplayEvent.RemoteState(test.currentTime, "host", commandId, paused, positionMs, measured))
            room = step.machine
            follower.follow(step)
        }

        fun pass(ms: Long) = repeat((ms / STEP_MS).toInt()) {
            test.advanceTimeBy(STEP_MS)
            test.runCurrent()
            engine.pass(STEP_MS)
            follower.settle()
            if (test.currentTime % 1_000 == 0L) hear()
        }

        /** Another seat sends the room to [positionMs], and it plays on for a while. */
        fun goTo(positionMs: Long, forMs: Long = 20_000): List<Long> {
            engine.jumps.clear()
            engine.heldMs = 0
            hear(room.commandId + 1, paused = false, positionMs = positionMs)
            pass(forMs)
            return engine.jumps.toList()
        }

        fun start() = apply {
            hear(1, paused = false, positionMs = 0)
            pass(2_000)
        }
    }

    private fun near(expected: Long, actual: Long, withinMs: Long = 20) = assertTrue("$actual is not $expected", abs(actual - expected) <= withinMs)

    @Test
    fun `a jump that lands behind is made once more, and the picture waits for the room`() = runTest {
        val seat = Seat(this, 2_000, 1_200).start()
        seat.engine.fill = 1.1
        // The first lands 2 s late, and its buffer does not reach the room within a second. The next aims
        // 2.5 s ahead, and needs only 1.2 of them.
        val jumps = seat.goTo(600_000)
        assertEquals(2, jumps.size)
        near(605_500, jumps[1])
        near(1_300, seat.engine.heldMs)
        near(0, seat.offMs)
        assertFalse(seat.holds)
        assertEquals(0, seat.engine.pauses)
    }

    @Test
    fun `a buffer that reaches the room in a moment is not given up`() = runTest {
        val seat = Seat(this, 2_000).start()
        seat.engine.fill = 8.0
        assertEquals(2, seat.goTo(600_000).size)
        assertEquals("the second jump loaded nothing", 1, seat.engine.loads)
        near(0, seat.offMs)
    }

    @Test
    fun `a segment on its way is waited for`() = runTest {
        val seat = Seat(this, 2_600).start()
        seat.engine.segmentMs = 2_300
        val jumps = seat.goTo(600_000)
        assertEquals("$jumps", 2, jumps.size)
        assertEquals("the second jump loaded nothing", 1, seat.engine.loads)
        near(0, seat.offMs)
    }

    @Test
    fun `a player that knows how long a jump takes needs one`() = runTest {
        val seat = Seat(this, 1_600, 1_900, 1_500, 1_950, 2_300).start()
        seat.goTo(600_000)
        for (place in listOf(1_200_000L, 300_000L, 2_400_000L)) {
            val loads = seat.engine.loads
            seat.goTo(place)
            assertEquals("landing a little short is put right from the buffer", loads + 1, seat.engine.loads)
            assertTrue(abs(seat.offMs) <= 400)
        }
        // Even where a jump takes longer than a picture is usually held.
        val slow = Seat(this, 7_000).start()
        slow.goTo(600_000, forMs = 30_000)
        assertEquals(1, slow.goTo(1_200_000).size)
        near(0, slow.offMs)
    }

    @Test
    fun `a quick player is not aimed ahead`() = runTest {
        val seat = Seat(this, 300).start()
        assertEquals(listOf(1_200_000L), seat.goTo(1_200_000))
        assertEquals(listOf(1_800_000L), seat.goTo(1_800_000))
        assertEquals(0, seat.engine.heldMs)
    }

    @Test
    fun `jumps inside the buffer have a cost of their own`() = runTest {
        // Decoding from the last keyframe takes up to 1.7 s, although nothing has to load.
        val seat = Seat(this, 4_000, decodeMs = { 700 + it % 10_000 / 10 }).start()
        seat.pass(20_000)
        repeat(8) {
            val here = seat.room.projectedPositionMs(testScheduler.currentTime)
            val jumps = seat.goTo(here + 7_000).size
            assertTrue("$jumps jumps", jumps <= if (it == 0) 2 else 1)
            near(0, seat.offMs)
        }
        assertEquals(0, seat.engine.loads)
    }

    @Test
    fun `a video that opens ahead of a playing room is left to open`() = runTest {
        val seat = Seat(this, 1_500, decodeMs = { 600 }).start()
        seat.goTo(600_000)
        // Its video was closed, and is opened again.
        seat.engine.jumps.clear()
        seat.engine.heldMs = 0
        seat.engine.pause()
        seat.follower.end()
        val here = seat.room.projectedPositionMs(testScheduler.currentTime)
        seat.engine.opens(at = seat.follower.startMs(seat.room))
        seat.follower.rejoin(seat.room)
        seat.pass(5_000)
        assertEquals("where it opened", listOf(here + 2_000), seat.engine.jumps)
        near(500, seat.engine.heldMs)
        near(0, seat.offMs)
    }

    @Test
    fun `the first jump that loads allows for as long as the video took to open`() = runTest {
        val seat = Seat(this, 3_000).start()
        seat.engine.pause()
        seat.follower.end()
        seat.engine.opens(at = seat.follower.startMs(seat.room))
        seat.follower.rejoin(seat.room)
        seat.pass(5_000)
        assertEquals(listOf(603_000L), seat.goTo(600_000))
        near(0, seat.offMs)
    }

    @Test
    fun `a moment told from before a jump is no landing`() = runTest {
        val seat = Seat(this, 3_000).start()
        val before = seat.engine.status.value as PlaybackStatus.Active
        seat.engine.jumps.clear()
        seat.hear(2, paused = false, positionMs = 600_000)
        seat.engine.status.value = before.copy(sampledAtMs = testScheduler.currentTime)
        seat.follower.settle()
        seat.hear()
        assertEquals(listOf(600_000L), seat.engine.jumps)
    }

    @Test
    fun `ticks while a jump loads start nothing over`() = runTest {
        val seat = Seat(this, 6_000).start()
        assertEquals(1, seat.goTo(600_000, forMs = 5_500).size)
    }

    @Test
    fun `going on after a pause loads nothing`() = runTest {
        val seat = Seat(this, 2_000).start()
        val here = seat.room.projectedPositionMs(testScheduler.currentTime)
        seat.hear(2, paused = true, positionMs = here)
        seat.pass(3_000)
        seat.engine.jumps.clear()
        seat.hear(3, paused = false, positionMs = here)
        seat.pass(3_000)
        assertEquals(emptyList<Long>(), seat.engine.jumps)
        near(0, seat.offMs)
    }

    /** One that landed ahead of the room, and waits for it. */
    private fun TestScope.held(): Seat {
        val seat = Seat(this, 3_000, 200).start()
        seat.engine.fill = 1.1
        seat.goTo(600_000, forMs = 5_000)
        assertTrue(seat.holds)
        assertEquals(0, seat.engine.pauses)
        assertTrue(WatchTogether.seatReady(LinkState.Open, seat.engine.status.value, "101"))
        seat.engine.jumps.clear()
        return seat
    }

    @Test
    fun `whatever the room or the viewer does next ends a hold`() = runTest {
        val sent = held()
        sent.hear(sent.room.commandId + 1, paused = false, positionMs = 30_000)
        assertFalse(sent.holds)
        assertEquals(1, sent.engine.jumps.size)

        val paused = held()
        paused.hear(paused.room.commandId + 1, paused = true, positionMs = 601_000)
        paused.pass(2_000)
        assertFalse(paused.holds)
        assertEquals(601_000L, (paused.engine.status.value as PlaybackStatus.Active).positionMs)

        val viewer = held()
        viewer.follower.sent(20_000)
        assertFalse(viewer.holds)
    }

    @Test
    fun `a nudge keeps its speed until the gap is closed`() = runTest {
        val seat = Seat(this, 100).start()
        seat.engine.rates.clear()
        seat.hear(positionMs = seat.room.projectedPositionMs(testScheduler.currentTime) + 200)
        seat.pass(20_000)
        assertEquals("one speed, then the normal one", 2, seat.engine.rates.size)
        assertEquals(1.0, seat.engine.rates.last(), 0.0)
        near(0, seat.offMs)
    }

    @Test
    fun `an older command leaves the player alone`() = runTest {
        val seat = Seat(this, 100).start()
        seat.engine.jumps.clear()
        seat.hear(commandId = 0, paused = true, positionMs = 0)
        assertEquals(emptyList<Long>(), seat.engine.jumps)
        assertEquals(0, seat.engine.pauses)
    }

    @Test
    fun `leaving during a nudge returns the player to normal speed`() = runTest {
        val seat = Seat(this, 100).start()
        seat.hear(positionMs = seat.room.projectedPositionMs(testScheduler.currentTime) + 200)
        seat.follower.end()
        assertEquals(1.0, seat.engine.rates.last(), 0.0)
        val calls = seat.engine.rates.size
        seat.follower.end()
        assertEquals("nothing to undo", calls, seat.engine.rates.size)
    }

    private companion object {
        const val STEP_MS = 10L
    }
}
