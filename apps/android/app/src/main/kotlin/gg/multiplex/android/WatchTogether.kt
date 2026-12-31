package gg.multiplex.android

import gg.multiplex.android.playback.END_SLACK_MS
import gg.multiplex.android.playback.PlaybackService
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.together.ParticipantStatus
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
    /** The link is open. As in Plex's own apps anybody may start, and nobody is waited for. */
    data object Ready : RoomStart

    /** The link is still opening. */
    data object Connecting : RoomStart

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

    /** Come from the episode before, with the others on their way. */
    Gathering("Starts when the others are here"),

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

    /** The lobby's status line, in the words every app uses: who has not come yet. Start waits for nobody. */
    internal fun lobbyHint(start: RoomStart, seats: List<Seat>, playing: Boolean): String {
        if (start == RoomStart.Reconnect) return "Lost the connection to the room. Reconnect to sync again."
        if (playing) return "Playing now. Join to catch up."
        val missing = seats.filter { it.participant.status == ParticipantStatus.Invited }
        return when {
            seats.size <= 1 -> "Nobody else is invited yet. Invite friends, or start alone."
            missing.isEmpty() -> "Everyone is here. Start when you like."
            missing.size > 2 -> "${missing.size} friends have not joined yet. You can start without them."
            else -> "${missing.joinToString(" and ") { it.participant.name }} ${if (missing.size == 1) "has" else "have"} not joined yet. You can start without them."
        }
    }

    /** What the lobby says once the others have gone on to [next]. [someoneStayed] is whether anybody else is still here. */
    internal fun goneOnHint(next: MediaItem, someoneStayed: Boolean): String =
        "${if (someoneStayed) "Others" else "The others"} have gone on to ${MediaFormat.episodeCode(next.parentIndex, next.index) ?: next.title}."

    /** The discovered server a room's `sourceUri` names, whichever one is selected. */
    fun serverFor(source: SourceUri, servers: List<VerifiedServer>): VerifiedServer? =
        servers.firstOrNull { it.machineIdentifier == source.machineIdentifier }

    fun start(link: LinkState): RoomStart = when (link) {
        LinkState.Closed -> RoomStart.Reconnect
        LinkState.Open -> RoomStart.Ready
        LinkState.Idle, LinkState.Connecting -> RoomStart.Connecting
    }

    /**
     * Where Start plays the room from: where this player is, or where the room is while the video loads
     * here, so that starting early never sends the others back.
     */
    fun startPositionMs(snapshot: RoomSnapshot, status: PlaybackStatus, roomRatingKey: String?, wallMs: Long, elapsedMs: Long): Long =
        measuredPositionMs(status, roomRatingKey, elapsedMs) ?: snapshot.machine.projectedPositionMs(wallMs)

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
     * never buffers far past its edge, so any prepared buffer counts. A picture that runs is ready until
     * it stops: somebody is watching it, and nobody may take the room back from them. Buffering, idle,
     * failed, other media and a dropped link are all not ready.
     */
    fun seatReady(link: LinkState, status: PlaybackStatus, roomRatingKey: String?): Boolean {
        if (link != LinkState.Open || roomRatingKey == null) return false
        val active = playable(status, roomRatingKey) ?: return false
        if (!active.paused) return true
        val ahead = active.bufferedPositionMs - active.positionMs
        return when {
            active.nowPlaying.live -> ahead > 0
            ahead >= READY_BUFFER_MS || !active.loading -> true
            else -> active.durationMs?.let { active.bufferedPositionMs >= it } == true
        }
    }

    /** The player of the room's item, unless it has nothing to show. */
    private fun playable(status: PlaybackStatus, roomRatingKey: String?): PlaybackStatus.Active? =
        (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.ratingKey == roomRatingKey && !it.buffering && it.error == null }

    /** Whether a player that waited for its server has got something. One that gives up on a piece first plays the rest it had, which was too little to go on with. */
    private fun hasMore(status: PlaybackStatus, roomRatingKey: String?): Boolean {
        val active = playable(status, roomRatingKey) ?: return false
        return active.bufferedPositionMs - active.positionMs >= PlaybackService.NOTHING_LEFT_MS || active.durationMs?.let { active.bufferedPositionMs >= it - END_SLACK_MS } == true
    }

    /**
     * Drives SyncPlay `Set.ready` from the player's buffer and the room link, never from a button:
     * sent on each readiness change, and again on every reconnect. Runs until cancelled (room left).
     *
     * Before the first picture after an outage counts as ready, the room goes where [follower] takes it and
     * this player goes along with [rejoin]. Whoever comes back later finds a seat with a picture.
     */
    suspend fun reportReadiness(session: SyncPlaySession, status: Flow<PlaybackStatus>, roomRatingKey: String?, follower: RoomFollower, rejoin: () -> Unit) {
        val report = ReadyReport()
        combine(session.state, status, ::Pair)
            .collect { (snapshot, playback) ->
                follower.hear(snapshot)
                if (follower.isStill && hasMore(playback, roomRatingKey)) {
                    follower.goOn(session)
                    rejoin()
                }
                val isReady = report.next(snapshot.link, !follower.isStill && seatReady(snapshot.link, playback, roomRatingKey)) ?: return@collect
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
            // Its server is away, also when that is just before the end.
            local.waitsFor != null -> SyncStatus.Syncing
            // Finished: the room's clock runs on, and there is nothing left to catch up with.
            local.durationMs?.let { local.positionMs >= it - END_SLACK_MS } == true -> SyncStatus.InSync
            // Stopped by a problem, it does not try to catch up until the viewer retries.
            local.error != null -> SyncStatus.Connected
            local.paused || local.buffering -> SyncStatus.Syncing
            // Small drift shows as the arbiter's rate nudge; past the hard threshold the player is about to seek.
            machine.playbackRate != 1.0 -> SyncStatus.Syncing
            abs(machine.projectedPositionMs(wallMs) - local.positionAt(elapsedMs)) > machine.drift.hardSeekThresholdMs -> SyncStatus.Syncing
            else -> SyncStatus.InSync
        }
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
