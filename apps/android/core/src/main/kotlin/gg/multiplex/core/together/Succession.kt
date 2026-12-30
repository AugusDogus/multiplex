package gg.multiplex.core.together

import gg.multiplex.core.syncplay.Seat

/**
 * Going on to the next episode together. A room's item never changes, so the next episode needs a room of
 * its own: one seat makes it, inviting the same people, and the others find it among their rooms. Every seat
 * works out by itself, from what all of them see, who does what. All apps have to agree, so the rules are in
 * `spec/conformance/README.md` and their cases in `succession.vectors.json`.
 */
object Succession {
    /** The room to go on in, and those made for the same people at the same moment, which everybody leaves. */
    data class Found(val first: Room?, val twins: List<Room>)

    /** The other seats that go on by themselves. Other apps stay, and come through their invitation. */
    fun others(names: Collection<String>, own: String): List<String> = names.filter { it != own && SeatName.goesOn(it) }

    /**
     * When it is this seat's turn to act for all: 0 is first, and whoever comes later only steps in for one
     * that did not. The room's host goes first, since the people in it are their friends.
     */
    fun turn(names: Collection<String>, own: String, host: Long?): Int =
        (others(names, own) + own).sortedWith(compareBy<String> { if (host != null && SeatName.account(it) == host) 0 else 1 }.thenBy { it }).indexOf(own)

    /**
     * The room among [rooms] in which the people of [current] go on with [source]. Plex lists only rooms this
     * viewer is invited to; one left over from another evening is older than the one they are in.
     */
    fun find(rooms: List<Room>, current: Room, source: SourceUri, own: Long): Found {
        fun isNewer(room: Room) = room.startsAt == null || current.startsAt == null || room.startsAt >= current.startsAt
        val known = current.users.map { it.id }.toSet() + setOfNotNull(own, current.hostId)
        val found = rooms
            .filter { it.id != current.id && it.sourceUri?.let(SourceUri::parse) == source && isNewer(it) }
            .sortedWith(compareBy({ it.startsAt ?: 0 }, { it.id }))
        val theirs = found.filter { it.hostId in known }
        // Whoever was invited after this seat opened the room is not known here, but makes rooms too.
        val first = theirs.firstOrNull() ?: found.firstOrNull()
        return Found(first, theirs.filter { it != first })
    }

    /** Whether everybody who was [awaited] sits here, and all who go on by themselves can play. */
    fun isComplete(seats: Collection<Seat>, own: String, awaited: List<String>): Boolean {
        val here = seats.filter { it.username != own && SeatName.goesOn(it.username) }
        return here.all { it.isReady == true } && awaited.all { name -> here.any { SeatName.bare(it.username) == SeatName.bare(name) } }
    }
}
