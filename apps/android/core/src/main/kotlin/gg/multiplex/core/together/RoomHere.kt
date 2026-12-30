package gg.multiplex.core.together

import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.SyncPlaySession

/** Makes a room of what already plays here. The player goes on meanwhile, and nothing is asked of it but its place. */
class RoomHere(private val rooms: RoomService) {
    /** Where the player is. */
    data class Place(val paused: Boolean, val positionMs: Long)

    /** A room that has heard where it is, and the seat in it. */
    data class Opened(val room: Room, val session: SyncPlaySession)

    /**
     * Null when [place] has none any more: the viewer has gone elsewhere. Then, and when anything fails, no room
     * is left behind. [seat] takes a seat in the new room, not connected yet.
     */
    suspend fun open(input: RoomInput, seat: (Room) -> PlexResult<SyncPlaySession>, place: () -> Place?): PlexResult<Opened?> {
        val room = when (val made = rooms.create(input)) {
            is PlexResult.Err -> return made
            is PlexResult.Ok -> made.value
        }
        val session = when (val taken = seat(room)) {
            is PlexResult.Err -> return taken.also { rooms.leave(room.id) }
            is PlexResult.Ok -> taken.value
        }
        val connected = session.connect()
        val here = place()
        val told = if (connected is PlexResult.Ok && here != null) session.setPaused(here.paused, here.positionMs) else connected
        if (told is PlexResult.Ok && here != null) return PlexResult.ok(Opened(room, session))
        session.close()
        rooms.leave(room.id)
        return if (told is PlexResult.Err) told else PlexResult.ok(null)
    }
}
