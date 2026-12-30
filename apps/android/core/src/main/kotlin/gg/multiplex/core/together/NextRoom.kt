package gg.multiplex.core.together

import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.valueOrNull
import gg.multiplex.core.syncplay.RoomSnapshot
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeoutOrNull

/** How long seats wait for each other when a room goes on. The same in every app. */
data class NextRoomTimes(
    /** Between two looks at the list of rooms. */
    val lookMs: Long = 1_500,
    /** How long each seat gives the one before it to make the room, which takes Plex half a second. */
    val turnMs: Long = 2_500,
    /** How long a room that another seat makes at the same moment can take to be listed. */
    val settleMs: Long = 1_000,
    /** How long the first one ready waits for others to come, who may stay behind on purpose. */
    val comeMs: Long = 2_500,
    /** How long it then waits for those who came to load. */
    val graceMs: Long = 5_000,
    /** How long each seat gives the one before it to start the room. */
    val startMs: Long = 2_000,
)

/** Why this seat goes on: the viewer pressed Play Now, or the episode is over. */
enum class GoOn { Asked, Due }

/** What going on asks of Plex, for the signed-in account. */
interface RoomService {
    val userId: Long
    suspend fun list(): PlexResult<List<Room>>
    suspend fun get(id: String): PlexResult<Room>
    suspend fun create(input: RoomInput): PlexResult<Room>
    suspend fun leave(id: String): PlexResult<Unit>

    /** The accounts of this viewer's friends. */
    suspend fun friends(): PlexResult<List<Long>>
}

/** The seat a viewer goes on from: the room, everybody's name in it, and the viewer's own. */
data class Seated(val room: Room, val names: List<String>, val own: String)

/** The room for the next episode: finding or making it, and starting it once the others are there. */
class NextRoom(private val rooms: RoomService, private val times: NextRoomTimes = NextRoomTimes()) {
    /** [leftOut] are those who were in the room before, and could not be invited to this one. */
    data class Opened(val room: Room, val leftOut: List<String> = emptyList())

    /** The room that somebody has made for [source], if there is one. Leaves those made twice. */
    suspend fun look(from: Room, source: SourceUri): PlexResult<Room?> = when (val listed = rooms.list()) {
        is PlexResult.Err -> listed
        is PlexResult.Ok -> {
            val found = Succession.find(listed.value, from, source, rooms.userId)
            // Plex ends a room nobody is in any more. If this fails, it only stays in a list.
            found.twins.forEach { rooms.leave(it.id) }
            PlexResult.ok(found.first)
        }
    }

    /**
     * The room for [next], which is at [source]. Made here when it is this seat's turn, or at once when the
     * viewer asked for it; otherwise the seat before this one makes it.
     */
    suspend fun open(from: Seated, next: MediaItem, source: SourceUri, why: GoOn): PlexResult<Opened> {
        val others = Succession.others(from.names, from.own).size
        val turn = if (why == GoOn.Asked) 0 else Succession.turn(from.names, from.own, from.room.hostId)

        // The last look also finds the room of an earlier try whose answer got lost.
        val found = lookFor(turn, from.room, source) ?: when (val last = look(from.room, source)) {
            is PlexResult.Err -> return last
            is PlexResult.Ok -> last.value
        }
        if (found != null) return PlexResult.ok(Opened(if (others > 1) settled(found, from.room, source) else found))

        // Friends may have been invited since this seat opened the room, and others have left it.
        val members = (rooms.get(from.room.id).valueOrNull() ?: from.room).users.filter { it.id != rooms.userId }
        suspend fun create(users: List<RoomUser>): PlexResult<Opened> =
            when (val made = rooms.create(RoomInput(next.title, source.toString(), users.map { it.id }))) {
                is PlexResult.Err -> made
                is PlexResult.Ok -> {
                    val room = if (others > 0) settled(made.value, from.room, source) else made.value
                    PlexResult.ok(Opened(room, members.filter { user -> room.users.none { it.id == user.id } }.map { it.title }))
                }
            }

        val refused = when (val made = create(members)) {
            is PlexResult.Ok -> return made
            is PlexResult.Err -> made
        }
        if (!refused.error.isRefusal) return refused
        // Not everybody here has to be a friend of this viewer's. Another seat may be allowed to.
        lookFor(others, from.room, source)?.let { return PlexResult.ok(Opened(it)) }
        val friends = rooms.friends().valueOrNull() ?: return refused
        return create(members.filter { it.id in friends })
    }

    /** Looks for as long as [turns] last. A look that fails is made up for by the next one. */
    private suspend fun lookFor(turns: Int, from: Room, source: SourceUri): Room? {
        var leftMs = turns * times.turnMs
        while (leftMs > 0) {
            look(from, source).valueOrNull()?.let { return it }
            delay(minOf(leftMs, times.lookMs))
            leftMs -= times.lookMs
        }
        return null
    }

    /** [found], or the one that another seat made at the same moment and everybody takes. */
    private suspend fun settled(found: Room, from: Room, source: SourceUri): Room {
        delay(times.settleMs)
        return look(from, source).valueOrNull() ?: found
    }

    /** Plex understood, and said no to what was asked, not to this sign-in or to so many requests. */
    private val PlexError.isRefusal get() = this is PlexError.Http && status in 400..499 && status != 401 && status != 429

    companion object {
        /**
         * Waits until it is this seat's turn to start [room]: once this player can play, and those [awaited]
         * can too or have had their time. One seat starts it, and the next one if it did not. False when the
         * room plays already. [hasStarted] is looked at with every change of [state].
         */
        suspend fun awaitStart(state: StateFlow<RoomSnapshot>, hasStarted: () -> Boolean, room: Room, awaited: List<String>, times: NextRoomTimes = NextRoomTimes()): Boolean {
            val own = { state.value.machine.localDeviceId }
            suspend fun until(holds: (RoomSnapshot) -> Boolean) = state.first { hasStarted() || holds(it) }
            until { it.seats[own()]?.isReady == true }
            withTimeoutOrNull(times.comeMs) { until { Succession.isComplete(it.seats.values, own(), awaited) } }
            withTimeoutOrNull(times.graceMs) { until { Succession.isComplete(it.seats.values, own(), emptyList()) } }
            val turn = Succession.turn(state.value.seats.keys, own(), room.hostId)
            if (turn > 0) withTimeoutOrNull(turn * times.startMs) { until { false } }
            return !hasStarted()
        }
    }
}
