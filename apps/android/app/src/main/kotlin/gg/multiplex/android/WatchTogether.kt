package gg.multiplex.android

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.SourceUri

/** A room to create, and the invitee selection left once it is sent: each pick invites one room only. */
data class RoomCreation(val input: RoomInput, val remainingInvitees: Set<Long>)

/** What the room's primary action offers this seat. */
sealed interface RoomStart {
    /** The host, once everyone present is ready (and the link is open). */
    data object Ready : RoomStart

    /** The host, while someone present is not ready yet. */
    data object WaitingForReady : RoomStart

    /** A guest: the host starts the room. */
    data object WaitingForHost : RoomStart
}

/** Pure Watch Together rules shared by [AppViewModel] and the room UI, so both decide the same way. */
object WatchTogether {
    /** Playback is room-synced only while the playing item is the active room's item; solo media stays solo. */
    fun syncs(together: TogetherState, nowPlayingRatingKey: String?): Boolean {
        val room = together as? TogetherState.InRoom ?: return false
        return room.itemRatingKey != null && room.itemRatingKey == nowPlayingRatingKey
    }

    /** The `POST /rooms` body for what [source] plays, inviting [invitees] once. */
    fun creation(title: String, source: SourceUri, invitees: Set<Long>): RoomCreation =
        RoomCreation(RoomInput(title, source.toString(), users = invitees.sorted()), remainingInvitees = emptySet())

    /** The discovered server a room's `sourceUri` names, whichever one is selected. */
    fun serverFor(source: SourceUri, servers: List<VerifiedServer>): VerifiedServer? =
        servers.firstOrNull { it.machineIdentifier == source.machineIdentifier }

    /** Only a successful create names the host; the roster alone never does. */
    fun isHost(snapshot: RoomSnapshot, hostUsername: String?): Boolean =
        hostUsername != null && hostUsername == snapshot.machine.localDeviceId

    fun everyoneReady(snapshot: RoomSnapshot): Boolean =
        snapshot.seats.isNotEmpty() && snapshot.seats.values.all { it.isReady == true }

    fun start(snapshot: RoomSnapshot, hostUsername: String?): RoomStart = when {
        !isHost(snapshot, hostUsername) -> RoomStart.WaitingForHost
        snapshot.link == LinkState.Open && everyoneReady(snapshot) -> RoomStart.Ready
        else -> RoomStart.WaitingForReady
    }

    /** The room's link state as one word. */
    fun linkLabel(link: LinkState): String = when (link) {
        LinkState.Open -> "In sync"
        LinkState.Connecting -> "Connecting"
        LinkState.Idle, LinkState.Closed -> "Offline"
    }

    /** The line under the room's Start action. */
    fun startHint(start: RoomStart): String = when (start) {
        RoomStart.Ready -> "Everyone is ready."
        RoomStart.WaitingForReady -> "Start unlocks once everyone in the room is ready."
        RoomStart.WaitingForHost -> "Waiting for the host to start."
    }
}
