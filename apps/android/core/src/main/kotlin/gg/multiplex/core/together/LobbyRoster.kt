package gg.multiplex.core.together

import gg.multiplex.core.account.Friend
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.net.PlexJson
import kotlinx.serialization.SerializationException
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive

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
            val here = unmatched.filter { seat -> accountId(seat)?.let { it == user.id } ?: (normalized(seat) in names) }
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
        val guests = unmatched.map { seat ->
            val isYou = normalized(seat) == normalized(you.username)
            Participant("seat:$seat", if (isYou) you.title else seat.takeIf { accountId(it) == null } ?: "Plex user", if (isYou) you.thumb else null, isYou, connected)
        }
        return (invited + guests).sortedByDescending { it.isYou }
    }

    /** How many people are in the room. Someone here on two devices has two [seats], and is one person. */
    fun countHere(users: List<RoomUser>, seats: Collection<String>, you: PlexUser, friends: List<Friend>): Int =
        of(users, seats, playing = true, you, friends).count { it.status != ParticipantStatus.Invited }

    /** The account in the JSON username Plex's own clients join with, `{"userID":"81",...}`. */
    private fun accountId(seat: String): Long? {
        if (!seat.startsWith("{")) return null
        val identity = try {
            // SyncPlay appends underscores to a name already taken.
            PlexJson.parseToJsonElement(seat.trimEnd('_'))
        } catch (_: SerializationException) {
            return null
        }
        return ((identity as? JsonObject)?.get("userID") as? JsonPrimitive)?.content?.toLongOrNull()
    }

    /** `Viewer 81` and `viewer81_` are one person. */
    private fun normalized(name: String): String = name.filter(Char::isLetterOrDigit).lowercase()
}
