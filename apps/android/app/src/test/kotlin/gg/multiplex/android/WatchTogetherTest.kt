package gg.multiplex.android

import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackProblem
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.screens.homeRooms
import gg.multiplex.android.ui.screens.roomParticipants
import gg.multiplex.core.media.Marker
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.reach.ServerLoss
import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlaySocketListener
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.syncplay.SyncplayEvent
import gg.multiplex.core.syncplay.SyncplayMachine
import gg.multiplex.core.together.Room as TogetherRoom
import gg.multiplex.core.together.SourceUri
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
        error: PlaybackProblem? = null,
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
        assertFalse("STATE_IDLE after an error", WatchTogether.seatReady(LinkState.Open, buffered.copy(error = PlaybackProblem.LostConnection), roomItem.ratingKey))
        assertFalse("nothing loaded", WatchTogether.seatReady(LinkState.Open, PlaybackStatus.Idle, roomItem.ratingKey))
        assertFalse("other media", WatchTogether.seatReady(LinkState.Open, buffered.copy(nowPlaying = roomItem.copy(ratingKey = "2")), roomItem.ratingKey))
        assertFalse("no room item", WatchTogether.seatReady(LinkState.Open, buffered, null))
        listOf(LinkState.Idle, LinkState.Connecting, LinkState.Closed).forEach {
            assertFalse("link $it", WatchTogether.seatReady(it, buffered, roomItem.ratingKey))
        }
    }

    @Test
    fun `a player that has all it wants is ready, whatever it said last about its buffer`() {
        val early = active(bufferedPositionMs = 4_000)
        assertFalse(WatchTogether.seatReady(LinkState.Open, early, roomItem.ratingKey))
        assertTrue(WatchTogether.seatReady(LinkState.Open, early.copy(loading = false), roomItem.ratingKey))
        assertFalse("nothing to play yet", WatchTogether.seatReady(LinkState.Open, early.copy(loading = false, buffering = true), roomItem.ratingKey))
    }

    @Test
    fun `a picture that runs is ready until it stops, however little is left of its buffer`() {
        val last = active(positionMs = 60_000, bufferedPositionMs = 60_500).copy(paused = false)
        assertTrue(WatchTogether.seatReady(LinkState.Open, last, roomItem.ratingKey))
        assertFalse(WatchTogether.seatReady(LinkState.Open, last.copy(buffering = true, waitsFor = ServerLoss.Silent), roomItem.ratingKey))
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
    fun `In sync means measured playback on the room's timeline, not just an open link`() {
        val playing = SyncplayMachine("augie", commandId = 3, paused = false, positionMs = 60_000, lastUpdateMs = 1_000)
        val onTime = active(bufferedPositionMs = 90_000).copy(positionMs = 60_000, paused = false, sampledAtMs = 500)
        fun status(machine: SyncplayMachine = playing, playback: PlaybackStatus = onTime, link: LinkState = LinkState.Open, joinedBefore: Boolean = true) =
            WatchTogether.syncStatus(RoomSnapshot(machine, emptyMap(), link, joinedBefore = joinedBefore), playback, roomItem.ratingKey, wallMs = 3_000, elapsedMs = 2_500)

        assertEquals(SyncStatus.InSync, status())
        assertEquals("one second behind", SyncStatus.Syncing, status(playback = onTime.copy(positionMs = 59_000)))
        assertEquals("nudging small drift", SyncStatus.Syncing, status(machine = playing.copy(playbackRate = 1.02)))
        assertEquals("our command is unconfirmed", SyncStatus.Syncing, status(machine = playing.copy(authority = Authority.Claimed)))
        assertEquals(SyncStatus.Syncing, status(playback = onTime.copy(buffering = true)))
        val waits = onTime.copy(buffering = true, waitsFor = ServerLoss.Silent)
        assertEquals("its server is away", SyncStatus.Syncing, status(playback = waits))
        assertEquals("away a moment before the end", SyncStatus.Syncing, status(playback = waits.copy(durationMs = 60_400)))
        assertEquals("stopped by a problem", SyncStatus.Connected, status(playback = onTime.copy(positionMs = 30_000, error = PlaybackProblem.LostConnection)))
        assertEquals("the room plays while this player is paused", SyncStatus.Syncing, status(playback = onTime.copy(paused = true)))
        assertEquals(SyncStatus.Paused, status(machine = playing.copy(paused = true)))
        assertEquals("not playing the room's video", SyncStatus.Connected, status(playback = PlaybackStatus.Idle))
        assertEquals(SyncStatus.Connecting, status(link = LinkState.Connecting, joinedBefore = false))
        assertEquals(SyncStatus.Reconnecting, status(link = LinkState.Connecting))
        listOf(LinkState.Idle, LinkState.Closed).forEach { assertEquals(SyncStatus.Offline, status(link = it)) }
    }

    @Test
    fun `a video that is still loading is not sent on again by every tick`() {
        val room = SyncplayMachine("augie", commandId = 3, paused = false, positionMs = 60_000, lastUpdateMs = 0)
        val loading = active(positionMs = 60_000, buffering = true).copy(paused = false)
        fun tick(status: PlaybackStatus, second: Int): SyncplayAction {
            val nowMs = second * 1_000L
            val measured = WatchTogether.measuredPositionMs(status, roomItem.ratingKey, elapsedMs = nowMs)
            return room.step(SyncplayEvent.RemoteState(nowMs, "host", 3, paused = false, positionMs = 60_000 + nowMs, localPositionMs = measured)).action
        }

        for (second in 1..5) assertEquals(SyncplayAction.None, tick(loading, second))
        val ready = loading.copy(buffering = false, sampledAtMs = 5_000)
        assertEquals("then it catches up once", SyncplayAction.HardSeek(65_000, paused = false), tick(ready, 5))
        assertNull("other media", WatchTogether.measuredPositionMs(ready, "2", elapsedMs = 5_000))
    }

    @Test
    fun `starting before the video has loaded here keeps the room's place`() {
        val room = RoomSnapshot(SyncplayMachine("augie", commandId = 3, paused = true, positionMs = 60_000, lastUpdateMs = 0), emptyMap(), LinkState.Open)
        fun from(status: PlaybackStatus) = WatchTogether.startPositionMs(room, status, roomItem.ratingKey, wallMs = 5_000, elapsedMs = 5_000)
        assertEquals(60_000, from(PlaybackStatus.Idle))
        assertEquals("still opening", 60_000, from(active(positionMs = 0, buffering = true)))
        assertEquals("other media", 60_000, from(active(positionMs = 9_000, nowPlaying = roomItem.copy(ratingKey = "2"))))
        assertEquals("the viewer's own place", 59_800, from(active(positionMs = 59_800)))
    }

    @Test
    fun `a viewer is offered the next episode for as long as its card is up`() {
        val credits = Marker(type = "credits", startTimeOffset = 90_000, endTimeOffset = 110_000)
        val episode = MediaItem("1", "/library/metadata/1", "episode", "Pilot")
        val next = MediaItem("2", "/library/metadata/2", "episode", "The next one")
        fun offered(atMs: Long, item: MediaItem = episode, next: MediaItem? = MediaItem("2", "/library/metadata/2", "episode", "The next one")) = GoingOn.isOffered(item, next, atMs, 120_000)
        assertFalse(offered(89_000))
        assertTrue(offered(90_000))
        assertFalse("the last one", offered(119_000, next = null))
        val marked = episode.copy(markers = listOf(credits))
        assertEquals(listOf(false, true, false, true), listOf(89_000L, 95_000L, 112_000L, 116_000L).map { offered(it, marked, next) })
    }

    @Test
    fun `the next episode stays on offer through a room's last seconds`() {
        assertEquals(listOf(false, true, true), listOf(114_000L, 115_000L, 120_000L).map { GoingOn.isEnding(active(positionMs = it, durationMs = 120_000)) })
        assertFalse(GoingOn.isEnding(active(durationMs = null)))
    }

    @Test
    fun `a player that never got to the end is taken along three seconds after it`() {
        assertFalse(GoingOn.isOver(roomMs = 123_000, durationMs = 120_000))
        assertTrue(GoingOn.isOver(roomMs = 123_001, durationMs = 120_000))
        assertFalse("nobody knows where the end is", GoingOn.isOver(roomMs = 999_000, durationMs = null))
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
            WatchTogether.reportReadiness(room.session, status, roomItem.ratingKey, RoomFollower(this, SlowEngine({ 0 }, listOf(0L)) { 0 }, roomItem.ratingKey, { 1_000 }, { 0 })) {}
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
        assertTrue("the next connect is a reconnect", room.session.state.value.joinedBefore)
        with(room) { connect() }
        assertEquals(listOf(notReady, ready, notReady, ready, ready), room.readyFrames)
    }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test
    fun `any dropped link is rejoined, at most once per half minute`() = runTest {
        val room = Room()
        var now = 0L
        var rejoins = 0
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
            WatchTogether.rejoinDropped(room.session, { now }) { rejoins++ }
        }
        // 1001: the server restarts. 1006: Wi-Fi to mobile, a TCP reset or a missed ping. 4000: the watchdog.
        listOf(1001, 1006, 4000).forEachIndexed { index, code ->
            with(room) { connect() }
            now += WatchTogether.REJOIN_SPACING_MS
            room.listener.onClosed(code, "dropped")
            assertEquals("close code $code", index + 1, rejoins)
        }
        with(room) { connect() }
        now += WatchTogether.REJOIN_SPACING_MS - 1
        room.listener.onClosed(1006, "dropped again")
        assertEquals("a server that keeps closing is left to the Reconnect button", 3, rejoins)
        now += WatchTogether.REJOIN_SPACING_MS
        val connecting = async(start = CoroutineStart.UNDISPATCHED) { room.session.connect(timeoutMs = 5_000) }
        room.listener.onClosed(1006, "refused")
        assertTrue(connecting.await() is PlexResult.Err)
        assertEquals("a connect that never opened answers for itself", 3, rejoins)
    }

    @Test
    fun `a room dropped with the network is rejoined when the network is back`() = runTest {
        val room = Room()
        val online = MutableStateFlow(true)
        var rejoins = 0
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) {
            WatchTogether.rejoinOnline(room.session, online) { rejoins++ }
        }
        with(room) { connect() }
        online.value = false
        online.value = true
        assertEquals("a link that outlived the gap is left alone", 0, rejoins)
        online.value = false
        room.listener.onClosed(1006, "network lost")
        assertEquals("nothing to try while offline", 0, rejoins)
        online.value = true
        assertEquals(1, rejoins)
    }

    @Test
    fun `home rooms shelf surfaces lobby or active rooms and hides when empty`() {
        val roomA = TogetherRoom("room-a", "Heat", sourceUri = SourceUri("machine-den", "/library/metadata/1").toString())
        val roomB = TogetherRoom("room-b", "Pilot", sourceUri = SourceUri("machine-den", "/library/metadata/2").toString())
        assertEquals(emptyList<TogetherRoom>(), homeRooms(TogetherState.Lobby(emptyList())))
        assertEquals(listOf(roomA, roomB), homeRooms(TogetherState.Lobby(listOf(roomA, roomB))))
        val active = TogetherState.InRoom(roomA, Room().session, itemRatingKey = "1", hosting = true)
        assertEquals(listOf(roomA), homeRooms(active))
    }

    @Test
    fun `room cards name the people in the room`() {
        assertEquals("Watch Together", roomParticipants(emptyList()))
        assertEquals("Watch Together", roomParticipants(listOf(" ")))
        assertEquals("Alex", roomParticipants(listOf("Alex")))
        assertEquals("Alex and Sam", roomParticipants(listOf("Alex", "Sam")))
        assertEquals("Alex and 2 others", roomParticipants(listOf("Alex", "Sam", "Jo")))
    }
}
