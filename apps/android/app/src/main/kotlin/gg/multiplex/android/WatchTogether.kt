package gg.multiplex.android

import gg.multiplex.android.playback.END_SLACK_MS
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.syncplay.SyncplayStep
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.SourceUri
import kotlin.math.abs
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.map

/** What the room's primary action offers this seat. */
sealed interface RoomStart {
    /** The host, once everyone present is ready (buffered on an open link) and the link is open. */
    data object Ready : RoomStart

    /** The host, while someone present is not ready yet. */
    data object WaitingForReady : RoomStart

    /** A guest: the host starts the room. */
    data object WaitingForHost : RoomStart

    /** Anyone whose link to the room is closed: nothing else works until it opens again. */
    data object Reconnect : RoomStart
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
     * The lobby's status line. It says what is being waited for, and only promises what will
     * happen. [everyoneHere] is whether everyone invited is connected.
     */
    fun lobbyHint(start: RoomStart, alone: Boolean, everyoneHere: Boolean, playing: Boolean): String = when {
        start == RoomStart.Reconnect -> "Lost the connection to the room. Reconnect to sync again."
        playing -> "Playing now. Join to catch up."
        alone -> "Invite a friend to start watching together."
        start == RoomStart.WaitingForHost -> "Waiting for the host to start."
        !everyoneHere && start == RoomStart.Ready -> "Waiting for everyone to join. You can start without them."
        !everyoneHere -> "Waiting for everyone to join."
        start == RoomStart.Ready -> "Everyone is here. Press Start when you are ready."
        else -> "Getting the stream ready."
    }

    /** The discovered server a room's `sourceUri` names, whichever one is selected. */
    fun serverFor(source: SourceUri, servers: List<VerifiedServer>): VerifiedServer? =
        servers.firstOrNull { it.machineIdentifier == source.machineIdentifier }

    fun everyoneReady(snapshot: RoomSnapshot): Boolean =
        snapshot.seats.isNotEmpty() && snapshot.seats.values.all { it.isReady == true }

    fun start(snapshot: RoomSnapshot, hosting: Boolean): RoomStart = when {
        snapshot.link == LinkState.Closed -> RoomStart.Reconnect
        !hosting -> RoomStart.WaitingForHost
        snapshot.link == LinkState.Open && everyoneReady(snapshot) -> RoomStart.Ready
        else -> RoomStart.WaitingForReady
    }

    /** The least time between two automatic rejoins, so a server that keeps closing is not hammered. */
    const val REJOIN_SPACING_MS = 30_000L

    /**
     * Calls [rejoin] when an open link drops, whatever closed it: the watchdog, the server or the
     * network. A [SyncPlaySession.connect] that never opened reports its own failure. Within
     * [REJOIN_SPACING_MS] of the last one the lobby's Reconnect is left to the viewer.
     */
    suspend fun rejoinDropped(session: SyncPlaySession, nowMs: () -> Long, rejoin: () -> Unit) {
        var open = false
        var rejoinedAt: Long? = null
        session.state.map { it.link }.distinctUntilChanged().collect { link ->
            val dropped = open && link == LinkState.Closed
            open = link == LinkState.Open
            if (!dropped) return@collect
            val now = nowMs()
            if (rejoinedAt?.let { now - it < REJOIN_SPACING_MS } == true) return@collect
            rejoinedAt = now
            rejoin()
        }
    }

    /** Calls [rejoin] when the device is [online] again and the room's link is still closed: the rejoin made while offline could not work. */
    suspend fun rejoinOnline(session: SyncPlaySession, online: Flow<Boolean>, rejoin: () -> Unit) =
        online.distinctUntilChanged().drop(1).collect { if (it && session.state.value.link == LinkState.Closed) rejoin() }

    /** Buffer ahead of the playhead a seat needs before SyncPlay calls it ready. */
    const val READY_BUFFER_MS = 10_000L

    /**
     * SyncPlay `Set.ready`: whether this seat can play the room's item smoothly right now. Never a
     * user choice; true only on an open link with the room's item prepared (`STATE_READY` /
     * `STATE_ENDED`) and [READY_BUFFER_MS] buffered ahead, or buffered to the end, or with a player
     * that has stopped loading because it holds all it wants. A live stream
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
            ahead >= READY_BUFFER_MS || !active.loading -> true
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

    /**
     * Where the player is at [elapsedMs], or null when that says nothing about the room: other media,
     * or a video that is still loading. The room moves on meanwhile, and a correction for that would
     * start the loading over, once a second and for good on a device or server that needs longer.
     */
    fun measuredPositionMs(status: PlaybackStatus, roomRatingKey: String?, elapsedMs: Long): Long? =
        (status as? PlaybackStatus.Active)?.takeIf { roomRatingKey != null && it.nowPlaying.ratingKey == roomRatingKey && !it.buffering }?.positionAt(elapsedMs)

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
            // Finished: the room's clock runs on, and there is nothing left to catch up with.
            local.durationMs?.let { local.positionMs >= it - END_SLACK_MS } == true -> SyncStatus.InSync
            local.paused || local.buffering || local.error != null -> SyncStatus.Syncing
            // Small drift shows as the arbiter's rate nudge; past the hard threshold the player is about to seek.
            machine.playbackRate != 1.0 -> SyncStatus.Syncing
            abs(machine.projectedPositionMs(wallMs) - local.positionAt(elapsedMs)) > machine.drift.hardSeekThresholdMs -> SyncStatus.Syncing
            else -> SyncStatus.InSync
        }
    }
}

/**
 * Aims the jumps that keep a player with a playing room. The room does not wait while a player gets
 * going again, so one that needs longer than the room's hard limit would land behind every time and
 * be sent on for good. Once a second jump in a row has missed, the next aim ahead by what it lost.
 */
class JumpLead {
    private var leadMs = 0L

    /** The room's command, and the jumps made under it since the player was last near enough. */
    private var command: Long? = null
    private var jumps = 0

    /** [step] with its jump aimed ahead. Both positions are of this moment; [playerMs] is null while the player loads. */
    fun aim(step: SyncplayStep, roomMs: Long, playerMs: Long?): SyncplayStep {
        val room = step.machine
        if (room.paused || room.commandId != command) {
            command = room.commandId
            jumps = 0
        }
        val jump = step.action as? SyncplayAction.HardSeek
        if (playerMs != null) {
            // The first jump may have had to fetch the video, which the next need not. How that one
            // lands says how quick the player itself is.
            if (jumps >= 2) leadMs = (leadMs + roomMs - playerMs).coerceIn(0, MAX_LEAD_MS)
            if (jump == null) jumps = 0
        }
        if (jump == null || room.paused) return step
        jumps += 1
        return step.copy(action = jump.copy(targetPositionMs = jump.targetPositionMs + leadMs))
    }

    private companion object {
        const val MAX_LEAD_MS = 5_000L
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
