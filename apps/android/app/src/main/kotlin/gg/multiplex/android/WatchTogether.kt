package gg.multiplex.android

import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.SourceUri
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.combine

/** A room to create, and the invitee selection left once it is sent: each pick invites one room only. */
data class RoomCreation(val input: RoomInput, val remainingInvitees: Set<Long>)

/** What the room's primary action offers this seat. */
sealed interface RoomStart {
    /** The host, once everyone present is ready (buffered on an open link) and the link is open. */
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

    /** Buffer ahead of the playhead a seat needs before SyncPlay calls it ready. */
    const val READY_BUFFER_MS = 10_000L

    /**
     * SyncPlay `Set.ready`: whether this seat can play the room's item smoothly right now. Never a
     * user choice; true only on an open link with the room's item prepared (`STATE_READY` /
     * `STATE_ENDED`) and [READY_BUFFER_MS] buffered ahead, or buffered to the end. A live stream
     * never buffers far past its edge, so any prepared buffer counts. Buffering, idle, failed,
     * other media and a dropped link are all not ready.
     */
    fun seatReady(link: LinkState, status: PlaybackStatus, roomRatingKey: String?): Boolean {
        if (link != LinkState.Open || roomRatingKey == null) return false
        val active = status as? PlaybackStatus.Active ?: return false
        if (active.nowPlaying.ratingKey != roomRatingKey || active.buffering || active.error != null) return false
        val ahead = active.bufferedPositionMs - active.positionMs
        return when {
            active.nowPlaying.live -> ahead > 0
            ahead >= READY_BUFFER_MS -> true
            else -> active.durationMs?.let { active.bufferedPositionMs >= it } == true
        }
    }

    /**
     * Drives SyncPlay `Set.ready` from the player's buffer and the room link, never from a button:
     * sent on each readiness change, and again on every reconnect. Runs until cancelled (room left).
     */
    suspend fun reportReadiness(session: SyncPlaySession, status: Flow<PlaybackStatus>, roomRatingKey: String?) {
        val report = ReadyReport()
        combine(session.state, status) { snapshot, playback -> snapshot.link to seatReady(snapshot.link, playback, roomRatingKey) }
            .collect { (link, ready) ->
                val isReady = report.next(link, ready) ?: return@collect
                // Only NotConnected can fail a send: the socket is going away, the room shows the
                // link dropping, and the next sample or reconnect sends the current readiness again.
                if (session.setReady(isReady) is PlexResult.Err) report.undelivered()
            }
    }

    /** A seat's read-only readiness label in the roster. */
    fun seatStatus(isReady: Boolean?): String = when (isReady) {
        true -> "Ready"
        false -> "Buffering"
        null -> "Waiting"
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

/**
 * Deduplicates the automatic `Set.ready` reports of one room session. Nothing is sent while the
 * link is down, and every new connection starts unreported (SyncPlay forgets a dropped seat), so
 * the current readiness goes out again once the link reopens.
 */
class ReadyReport {
    private var reported: Boolean? = null

    /** The `Set.ready` value to send for this sample, or null when it is unchanged or cannot be sent. */
    fun next(link: LinkState, ready: Boolean): Boolean? {
        if (link != LinkState.Open) {
            reported = null
            return null
        }
        if (reported == ready) return null
        reported = ready
        return ready
    }

    /** The last report never reached SyncPlay; the next sample sends again. */
    fun undelivered() {
        reported = null
    }
}
