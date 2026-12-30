package gg.multiplex.core

import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.Seat
import gg.multiplex.core.syncplay.SyncplayMachine
import gg.multiplex.core.together.GoOn
import gg.multiplex.core.together.NextRoom
import gg.multiplex.core.together.NextRoomTimes
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.RoomService
import gg.multiplex.core.together.RoomUser
import gg.multiplex.core.together.SeatName
import gg.multiplex.core.together.Seated
import gg.multiplex.core.together.SourceUri
import gg.multiplex.core.together.Succession
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.currentTime
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.Serializable
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test
import java.io.File

/** Every case of `spec/conformance/succession.vectors.json`: which rooms people go on in, who makes and starts them, and when. */
@OptIn(ExperimentalCoroutinesApi::class)
class SuccessionVectorsTest {
    @Serializable
    private data class Times(val lookMs: Long, val turnMs: Long, val settleMs: Long, val comeMs: Long, val graceMs: Long, val startMs: Long)

    @Serializable
    private data class Listed(val id: String, val createdBy: Long? = null, val startsAt: Long? = null, val sourceUri: String, val users: List<Long>) {
        fun room() = Room(id, "An episode", sourceUri = sourceUri, users = users.map(::user), createdBy = createdBy, startsAt = startsAt)
    }

    @Serializable
    private data class SeatCase(val id: String, val seat: String, val goesOn: Boolean, val account: Long?)

    @Serializable
    private data class TurnCase(val id: String, val seats: List<String>, val hostId: Long?, val order: List<String>)

    @Serializable
    private data class NextRoomCase(val id: String, val ownId: Long, val current: Listed, val sourceUri: String, val rooms: List<Listed>, val first: String?, val twins: List<String>)

    @Serializable
    private data class ReadySeat(val name: String, val isReady: Boolean?)

    @Serializable
    private data class CompleteCase(val id: String, val own: String, val seats: List<ReadySeat>, val awaited: List<String>, val isComplete: Boolean)

    @Serializable
    private data class Appears(val atMs: Long, val room: Listed)

    @Serializable
    private data class Made(val atMs: Long, val users: List<Long>)

    @Serializable
    private data class Outcome(val looksAtMs: List<Long>, val makes: List<Made>, val takes: String, val leaves: List<String>, val doneAtMs: Long)

    @Serializable
    private data class OpenCase(
        val id: String, val own: String, val seats: List<String>, val hostId: Long, val members: List<Long>, val friends: List<Long>,
        val refusesOthers: Boolean, val why: GoOn, val listed: List<Appears>, val expect: Outcome,
    )

    @Serializable
    private data class Event(val atMs: Long, val seats: List<ReadySeat>? = null, val hasStarted: Boolean = false)

    @Serializable
    private data class StartCase(val id: String, val own: String, val hostId: Long, val awaited: List<String>, val events: List<Event>, val startsAtMs: Long?)

    @Serializable
    private data class Spec(
        val times: Times, val seatVectors: List<SeatCase>, val turnVectors: List<TurnCase>, val nextRoomVectors: List<NextRoomCase>,
        val completeVectors: List<CompleteCase>, val openVectors: List<OpenCase>, val startVectors: List<StartCase>,
    )

    private val spec = PlexJson.decodeFromString(
        Spec.serializer(),
        File(System.getProperty("multiplex.successionVectors") ?: error("multiplex.successionVectors system property is not set by Gradle")).readText(),
    )

    private val next = MediaItem("204", "/library/metadata/204", "episode", "The next one")
    private val source = SourceUri("pms", next.key)
    private val current = Room("now", "This one", startsAt = 900)

    @Test
    fun `the times are the shared ones`() {
        val mine = NextRoomTimes()
        assertEquals(spec.times, Times(mine.lookMs, mine.turnMs, mine.settleMs, mine.comeMs, mine.graceMs, mine.startMs))
    }

    @Test
    fun `which seats go on by themselves, and whose they are`() = each(spec.seatVectors, { it.id }) {
        assertEquals(it.id, it.goesOn to it.account, SeatName.goesOn(it.seat) to SeatName.account(it.seat))
    }

    @Test
    fun `whose turn it is`() = each(spec.turnVectors, { it.id }) { case ->
        for (names in listOf(case.seats, case.seats.reversed())) {
            assertEquals(case.id, case.order.indices.toList(), case.order.map { Succession.turn(names, it, case.hostId) })
        }
        assertEquals("${case.id}: nobody else has a turn", case.order.toSet(), case.seats.filter(SeatName::goesOn).toSet())
    }

    @Test
    fun `which room is the next one`() = each(spec.nextRoomVectors, { it.id }) { case ->
        val wanted = SourceUri.parse(case.sourceUri) ?: error(case.id)
        val found = Succession.find(case.rooms.map(Listed::room), case.current.room(), wanted, case.ownId)
        assertEquals(case.id, case.first to case.twins, found.first?.id to found.twins.map { it.id })
    }

    @Test
    fun `when everybody is there`() = each(spec.completeVectors, { it.id }) { case ->
        assertEquals(case.id, case.isComplete, Succession.isComplete(seats(case.seats).values, case.own, case.awaited))
    }

    @Test
    fun `who makes the room, and when`() = each(spec.openVectors, { it.id }) { case ->
        runTest {
            val rooms = Rooms(this, case)
            val room = current.copy(createdBy = case.hostId, users = case.members.map(::user))
            val opened = NextRoom(rooms).open(Seated(room, case.seats, case.own), next, source, case.why)
            val taken = (opened as? PlexResult.Ok)?.value?.room?.id ?: "none: $opened"
            assertEquals(case.id, case.expect, Outcome(rooms.looks, rooms.makes, taken, rooms.leaves, currentTime))
        }
    }

    @Test
    fun `who starts the room, and when`() = each(spec.startVectors, { it.id }) { case ->
        runTest {
            val machine = SyncplayMachine(case.own, 0, paused = true, positionMs = 0, lastUpdateMs = 0)
            val state = MutableStateFlow(RoomSnapshot(machine, emptyMap(), LinkState.Open))
            var hasStarted = false
            val starting = async { if (NextRoom.awaitStart(state, { hasStarted }, current.copy(createdBy = case.hostId), case.awaited)) currentTime else null }
            for (event in case.events) {
                delay(event.atMs - currentTime)
                hasStarted = hasStarted || event.hasStarted
                state.update { it.copy(seats = event.seats?.let(::seats) ?: it.seats, machine = it.machine.copy(paused = !hasStarted)) }
            }
            assertEquals(case.id, case.startsAtMs, starting.await())
        }
    }

    /** Plex as an open case has it. Requests take no time. */
    private inner class Rooms(private val test: TestScope, private val case: OpenCase) : RoomService {
        val looks = mutableListOf<Long>()
        val makes = mutableListOf<Made>()
        val leaves = mutableListOf<String>()
        private var mine: Room? = null

        override val userId = SeatName.account(case.own) ?: error(case.id)

        override suspend fun list(): PlexResult<List<Room>> {
            looks += test.currentTime
            return PlexResult.ok(case.listed.filter { it.atMs <= test.currentTime }.map { it.room.room() } + listOfNotNull(mine))
        }

        override suspend fun get(id: String): PlexResult<Room> = PlexResult.ok(current.copy(createdBy = case.hostId, users = case.members.map(::user)))

        override suspend fun create(input: RoomInput): PlexResult<Room> {
            makes += Made(test.currentTime, input.users)
            if (case.refusesOthers && !case.friends.containsAll(input.users)) return PlexResult.err(PlexError.Http("Create", "", 403, "no"))
            val made = Room("mine", input.title, sourceUri = input.sourceUri, users = (listOf(userId) + input.users).map(::user), createdBy = userId, startsAt = 1_000)
            mine = made
            return PlexResult.ok(made)
        }

        override suspend fun leave(id: String): PlexResult<Unit> {
            leaves += id
            return PlexResult.ok(Unit)
        }

        override suspend fun friends(): PlexResult<List<Long>> = PlexResult.ok(case.friends)
    }

    private fun seats(of: List<ReadySeat>) = of.associate { it.name to Seat(it.name, it.isReady) }

    /** Runs every case, and names all that fail rather than the first. */
    private fun <T> each(cases: List<T>, id: (T) -> String, check: (T) -> Unit) {
        assertTrue(cases.isNotEmpty())
        val failed = cases.mapNotNull { case -> runCatching { check(case) }.exceptionOrNull()?.let { "${id(case)}: ${it.message}" } }
        if (failed.isNotEmpty()) fail(failed.joinToString("\n"))
    }

    private companion object {
        fun user(id: Long) = RoomUser(id, "Viewer $id")
    }
}
