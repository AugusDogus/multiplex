package gg.multiplex.android

import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.SourceUri
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.combine
import kotlin.math.abs

/** What the room's primary action offers this seat. */
sealed interface RoomStart {
    /** The host, once everyone present is ready (buffered on an open link) and the link is open. */
    data object Ready : RoomStart

    /** The host, while someone present is not ready yet. */
    data object WaitingForReady : RoomStart

    /** A guest: the host starts the room. */
    data object WaitingForHost : RoomStart
}

/** How this device's playback relates to the room right now, in the words the room and player show. */
enum class SyncStatus(val label: String) {
    /** The room is playing and this player is on its timeline. */
    InSync("In sync"),

    /** A command is unconfirmed, or this player is buffering or correcting drift. */
    Syncing("Syncing"),
    Paused("Paused"),

    /** The room is playing, but this device is not playing the room's video. */
    Connected("Connected"),
    Connecting("Connecting"),
    Reconnecting("Reconnecting"),
    Offline("Offline"),
}

/** Where entering a room lands. */
enum class RoomEntry { Player, Lobby }

/** Pure Watch Together rules shared by [AppViewModel] and the room UI, so both decide the same way. */
object WatchTogether {
    /** Playback is room-synced only while the playing item is the active room's item; solo media stays solo. */
    fun syncs(together: TogetherState, nowPlayingRatingKey: String?): Boolean {
        val room = together as? TogetherState.InRoom ?: return false
        return room.itemRatingKey != null && room.itemRatingKey == nowPlayingRatingKey
    }

    /** The `POST /rooms` body for what [source] plays, inviting the picked friends (plex.tv user ids). */
    fun creation(title: String, source: SourceUri, invited: Set<Long> = emptySet()): RoomInput =
        RoomInput(title, source.toString(), invited.sorted())

    /**
     * Where opening [room] lands: its host waits for friends in the lobby, a guest goes to the video.
     * A room whose video is unavailable only has its lobby. Null when [lastEntered] is this room, so a
     * recreated activity stays where the viewer was.
     */
    fun entry(room: TogetherState.InRoom, lastEntered: String?): RoomEntry? = when {
        room.room.id == lastEntered -> null
        room.itemRatingKey == null || room.hostUsername != null -> RoomEntry.Lobby
        else -> RoomEntry.Player
    }

    /** The picker's action: `Start room`, or `Start room with 2 friends`, as on Web. */
    fun startRoomLabel(invited: Int): String = when (invited) {
        0 -> "Start room"
        1 -> "Start room with 1 friend"
        else -> "Start room with $invited friends"
    }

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

    /**
     * The room's sync state from measured playback, never from an open socket alone. [wallMs] is on
     * the arbiter's clock and [elapsedMs] on the player's; both are read at the same moment.
     */
    fun syncStatus(snapshot: RoomSnapshot, status: PlaybackStatus, roomRatingKey: String?, wallMs: Long, elapsedMs: Long): SyncStatus {
        when (snapshot.link) {
            LinkState.Idle, LinkState.Closed -> return SyncStatus.Offline
            LinkState.Connecting -> return if (snapshot.joinedBefore) SyncStatus.Reconnecting else SyncStatus.Connecting
            LinkState.Open -> Unit
        }
        val machine = snapshot.machine
        val local = (status as? PlaybackStatus.Active)?.takeIf { roomRatingKey != null && it.nowPlaying.ratingKey == roomRatingKey }
        return when {
            machine.authority == Authority.Claimed -> SyncStatus.Syncing
            machine.paused -> SyncStatus.Paused
            local == null -> SyncStatus.Connected
            local.paused || local.buffering || local.error != null -> SyncStatus.Syncing
            // Small drift shows as the arbiter's rate nudge; past the hard threshold the player is about to seek.
            machine.playbackRate != 1.0 -> SyncStatus.Syncing
            abs(machine.projectedPositionMs(wallMs) - local.positionAt(elapsedMs)) > machine.drift.hardSeekThresholdMs -> SyncStatus.Syncing
            else -> SyncStatus.InSync
        }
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
