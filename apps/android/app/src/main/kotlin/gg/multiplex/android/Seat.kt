package gg.multiplex.android

import gg.multiplex.core.account.Friend
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.together.LobbyRoster
import gg.multiplex.core.together.Participant
import gg.multiplex.core.together.ParticipantStatus
import gg.multiplex.core.together.Room

/** Someone in a room, or asked to it. [ready] is whether their player has loaded enough to play. */
internal data class Seat(val participant: Participant, val ready: Boolean) {
    /** How they are doing in the lobby. */
    val status: String get() = if (participant.status == ParticipantStatus.InLobby && ready) "Ready" else participant.status.label
    val name: String get() = if (participant.isYou) "${participant.name} (You)" else participant.name

    companion object {
        /** Everyone in or asked to [room], you first. */
        fun of(room: Room, snapshot: RoomSnapshot, you: PlexUser, friends: List<Friend>): List<Seat> {
            val playing = snapshot.link == LinkState.Open && !snapshot.machine.paused
            fun roster(names: Collection<String>) = LobbyRoster.of(room.users, names, playing, you, friends)
            // The roster matches seats to people; asked about the ready seats alone, it says who is ready.
            val ready = roster(snapshot.seats.filterValues { it.isReady == true }.keys).filter { it.status != ParticipantStatus.Invited && !it.isYou }.map { it.key }.toSet()
            val youReady = snapshot.seats[snapshot.machine.localDeviceId]?.isReady == true
            return roster(snapshot.seats.keys).map { Seat(it, if (it.isYou) youReady else it.key in ready) }
        }

        /** Who is watching along right now. Once the room is gone, nobody is known to be. */
        fun here(room: Room, snapshot: RoomSnapshot, you: PlexUser, friends: List<Friend>): List<Seat> =
            if (snapshot.link == LinkState.Closed) emptyList() else of(room, snapshot, you, friends).filter { it.participant.status != ParticipantStatus.Invited }
    }
}
