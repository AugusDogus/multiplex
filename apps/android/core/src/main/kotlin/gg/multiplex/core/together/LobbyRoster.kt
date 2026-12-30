package gg.multiplex.core.together

import gg.multiplex.core.account.Friend
import gg.multiplex.core.auth.PlexUser

enum class ParticipantStatus(val label: String) {
    Watching("Watching"),
    InLobby("In lobby"),
    Invited("Invited"),
}

/** Someone in a room, or asked to it. */
data class Participant(val key: String, val name: String, val thumb: String?, val isYou: Boolean, val status: ParticipantStatus)

/**
 * Everyone Plex lists for a room, whether or not they are connected. SyncPlay only knows who is
 * connected and by what name, so [seats] are matched to the invited accounts here.
 */
object LobbyRoster {
    /**
     * [seats] are the connected SyncPlay usernames and [playing] whether the room is running. A seat
     * that matches nobody invited is still a person in the room, so it is listed after them.
     */
    fun of(users: List<RoomUser>, seats: Collection<String>, playing: Boolean, you: PlexUser, friends: List<Friend>): List<Participant> {
        val connected = if (playing) ParticipantStatus.Watching else ParticipantStatus.InLobby
        val unmatched = seats.toMutableList()
        val invited = users.distinctBy { it.id }.map { user ->
            val isYou = user.id == you.id
            val friend = friends.firstOrNull { it.id == user.id }
            val names = setOfNotNull(user.title, friend?.username, friend?.title, you.username.takeIf { isYou }, you.title.takeIf { isYou }).map(::normalized)
            val here = unmatched.filter { seat -> SeatName.account(seat)?.let { it == user.id } ?: (normalized(seat) in names) }
            unmatched.removeAll(here)
            Participant(
                key = user.id.toString(),
                name = if (isYou) you.title else friend?.displayName ?: user.title,
                thumb = if (isYou) you.thumb else friend?.thumb,
                isYou = isYou,
                // You are looking at the lobby, whatever SyncPlay has heard so far.
                status = if (here.isNotEmpty() || isYou) connected else ParticipantStatus.Invited,
            )
        }
        fun isYou(seat: String) = SeatName.account(seat)?.let { it == you.id } ?: (normalized(seat) == normalized(you.username))
        val guests = unmatched.groupBy { seat -> if (isYou(seat)) you.id.toString() else SeatName.account(seat)?.toString() ?: "seat:$seat" }.map { (key, seats) ->
            val seat = seats.first()
            val friend = SeatName.account(seat)?.let { id -> friends.firstOrNull { it.id == id } }
            val plain = seat.trimEnd('_').takeIf { !SeatName.isStructured(seat) && it.isNotBlank() }
            if (isYou(seat)) Participant(key, you.title, you.thumb, isYou = true, connected)
            else Participant(key, friend?.displayName ?: plain ?: "Plex user", friend?.thumb, isYou = false, connected)
        }
        return (invited + guests).sortedByDescending { it.isYou }
    }

    /** `Viewer 81` and `viewer81_` are one person. */
    private fun normalized(name: String): String = name.filter(Char::isLetterOrDigit).lowercase()
}
