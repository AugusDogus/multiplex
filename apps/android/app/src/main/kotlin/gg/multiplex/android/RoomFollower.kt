package gg.multiplex.android

import gg.multiplex.android.playback.END_SLACK_MS
import gg.multiplex.android.playback.PlaybackEngine
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.syncplay.DriftConfig
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.Standstill
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.syncplay.SyncplayMachine
import gg.multiplex.core.syncplay.SyncplayStep
import kotlin.math.abs
import kotlin.math.sign
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * How long jumps take on this device, in this video and from its server. The room does not wait, so a jump to where it is now lands
 * behind by that much, and has to aim ahead instead. Too far costs a moment of holding the picture,
 * too short costs another jump.
 */
class JumpCosts {
    /**
     * What the last few jumps inside the buffer took. The player decodes from the keyframe before the
     * place it goes to, which can take seconds and differs from place to place, so the longest counts.
     */
    private val insideMs = ArrayDeque<Long>()

    /** What the last jump that had to load took. */
    private var outsideMs = 0L

    /** Until a jump inside the buffer has been timed, one that loaded says the most it can take. */
    private val decodeMs get() = insideMs.maxOrNull() ?: minOf(outsideMs, FIRST_GUESS_MS)

    fun took(ms: Long, loaded: Boolean) {
        if (loaded) {
            outsideMs = ms
        } else {
            insideMs.addLast(ms)
            if (insideMs.size > REMEMBERED) insideMs.removeFirst()
        }
    }

    fun leadMs(loads: Boolean): Long {
        val near = DriftConfig().hardSeekThresholdMs
        val tookMs = if (loads) maxOf(outsideMs, decodeMs) else decodeMs
        // Where decoding is quick, a jump that lands a little short is put right from the buffer for free.
        val marginMs = if (decodeMs <= near) 0 else minOf(MARGIN_MS, tookMs / 2)
        // One that lands this close counts as in step, and closes the rest by speed.
        return if (tookMs <= near) 0 else minOf(MAX_LEAD_MS, tookMs + marginMs)
    }

    private companion object {
        const val REMEMBERED = 3
        const val FIRST_GUESS_MS = 1_000L

        /** How long loading takes varies. */
        const val MARGIN_MS = 500L
        const val MAX_LEAD_MS = 10_000L
    }
}

/**
 * Carries out what a room says on the player of its video [ratingKey]. The arbiter decides; how to get
 * there without losing more time than it wins is decided here. [wallMs] is the arbiter's clock and
 * [elapsedMs] the player's.
 */
class RoomFollower(
    private val scope: CoroutineScope,
    private val engine: PlaybackEngine,
    private val ratingKey: String?,
    private val wallMs: () -> Long,
    private val elapsedMs: () -> Long,
) {
    /** [loads] is null where the buffer has only the beginning of the place, which says nothing about later jumps. */
    private class Jump(val atMs: Long, val targetMs: Long, val loads: Boolean?) {
        /**
         * Whether [status] is from after this jump. For a moment the player can still tell of the time
         * before it, playing where it was.
         */
        fun hasLanded(status: PlaybackStatus.Active, nowMs: Long): Boolean {
            if (status.sampledAtMs < atMs) return false
            val sinceMs = nowMs - atMs
            return sinceMs > STALE_MS || status.positionMs in targetMs - NEAR_MS..targetMs + sinceMs + NEAR_MS
        }

        private companion object {
            const val STALE_MS = 1_000L
            const val NEAR_MS = 100L
        }
    }

    private val costs = JumpCosts()
    private var room: SyncplayMachine? = null

    /** The jump under way, until the player goes on from where it went. */
    private var jump: Jump? = null

    /** Playing on behind the room since [sinceMs], when the buffer ended at [bufferedMs]. */
    private class Behind(val sinceMs: Long, val bufferedMs: Long)

    private var behind: Behind? = null

    /** Ends the hold or the nudge under way. */
    private var timer: Job? = null
    private var holding = false
    private var rate = 1.0

    /**
     * Whether the picture stands because its server is away. Until it runs again the room has nothing to
     * correct here: a jump would only ask that server for another place.
     */
    var isStill = false
        private set

    /** Whether anybody in the room has a picture, as far as they say. */
    private var standstill: Standstill = Standstill.Someone

    private val longestHoldMs get() = maxOf(MAX_HOLD_MS, costs.leadMs(loads = true))

    private val active get() = (engine.status.value as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.ratingKey == ratingKey }

    /** Where the player is, or null while it loads. */
    private fun playerMs() = WatchTogether.measuredPositionMs(engine.status.value, ratingKey, elapsedMs())

    /** To be called with every change of the room or its seats. */
    fun hear(snapshot: RoomSnapshot) {
        standstill = standstill.next(snapshot.seats.values.map { it.isReady }, snapshot.machine, wallMs())
    }

    /**
     * The picture is there again after its server was away. If nobody had one meanwhile, the room goes back to
     * where the last of them lost it. This player has to [rejoin] then, wherever the room is.
     */
    fun goOn(session: SyncPlaySession) {
        isStill = false
        // One that fails has no link to the room, and joins it again with the next.
        standstill.goesBackTo(wallMs())?.let(session::seek)
    }

    /** Does what the room asks for in [step]. */
    fun follow(step: SyncplayStep) {
        if (!step.accepted) return
        val isCorrection = room?.commandId == step.machine.commandId
        room = step.machine
        if (isStill) return waitWith(step.machine)
        when (val action = step.action) {
            // The viewer's own change, which the player has made already.
            is SyncplayAction.Broadcast -> Unit
            // By the room's clock: this may have waited here, among others, while the player opened.
            is SyncplayAction.HardSeek -> if (action.paused) stopAt(action.targetPositionMs) else goTo(step.machine.projectedPositionMs(wallMs()), isCorrection)
            // While it loads the player has no gap of its own to close: this one is the room's clock.
            is SyncplayAction.SoftNudge -> if (!keepHolding() && jump == null && playerMs() != null) nudge(action)
            SyncplayAction.None -> if (!keepHolding() && rate == 1.0) engine.setRate(1.0)
        }
    }

    /** What of the room reaches a player whose server is away. */
    private fun waitWith(machine: SyncplayMachine) {
        val status = active ?: return
        if (machine.paused && !status.paused) engine.pause()
        if (!machine.paused && status.paused) engine.play()
    }

    /** Where to open the video of a room that is at [machine]: where the room will be by the time it plays. */
    fun startMs(machine: SyncplayMachine): Long =
        standstill.goesBackTo(wallMs())?.takeIf { isStill } ?: machine.projectedPositionMs(wallMs()) + if (machine.paused) 0 else costs.leadMs(loads = true)

    /** Joins the room where it is now: on entering it, after its link was down, or once its video is back. */
    fun rejoin(machine: SyncplayMachine) {
        if (room?.commandId != machine.commandId) jump = null
        room = machine
        if (isStill) return waitWith(machine)
        val roomMs = machine.projectedPositionMs(wallMs())
        if (machine.paused) stopAt(roomMs) else goTo(roomMs, isCorrection = true)
    }

    /** The viewer sent the player to [positionMs], and the room plays on from there. */
    fun sent(positionMs: Long) {
        end()
        // How long an outage takes says nothing about a jump.
        if (!isStill) jump = Jump(elapsedMs(), positionMs, loads(positionMs))
    }

    /** Ends a hold or a nudge: the viewer, the room or something else is about to use the player. */
    fun end() {
        timer?.cancel()
        jump = null
        behind = null
        if (rate != 1.0) engine.setRate(1.0)
        rate = 1.0
        if (holding) engine.hold(false)
        holding = false
    }

    /** Looks whether a jump has landed. To be called with every new status of the player. */
    fun settle() {
        val status = active ?: return
        if (status.waitsFor != null && !isStill) {
            isStill = true
            end()
        }
        if (status.error != null) return end()
        if (status.buffering) return
        val landed = jump?.takeIf { it.hasLanded(status, elapsedMs()) } ?: return catchUp(status)
        jump = null
        val tookMs = elapsedMs() - landed.atMs
        landed.loads?.let { costs.took(tookMs, it) }
        val room = room ?: return
        if (room.paused || status.paused) return
        if (hold(status.positionAt(elapsedMs()), room.projectedPositionMs(wallMs()))) return
        behind = Behind(elapsedMs(), status.bufferedPositionMs)
        catchUp(status)
    }

    /** Jumps after the room from behind it, inside the buffer if that reaches the room soon enough. */
    private fun catchUp(status: PlaybackStatus.Active) {
        val behind = behind ?: return
        val room = room ?: return
        val roomMs = room.projectedPositionMs(wallMs())
        val isBehind = roomMs - status.positionAt(elapsedMs()) > room.drift.hardSeekThresholdMs
        val aimMs = roomMs + costs.leadMs(loads = false)
        when {
            !isBehind || isPastTheEnd(roomMs, status) -> this.behind = null
            loads(aimMs) == false || !isAboutToReach(aimMs, behind, status.bufferedPositionMs) -> jumpTo(roomMs)
        }
    }

    /** Whether the buffer gets to [aimMs], which moves on too, sooner than a new load would. That gives the buffer up. */
    private fun isAboutToReach(aimMs: Long, behind: Behind, bufferedMs: Long): Boolean {
        val sinceMs = elapsedMs() - behind.sinceMs
        val grownMs = bufferedMs - behind.bufferedMs
        val loadMs = costs.leadMs(loads = true)
        if (sinceMs < TOO_EARLY_MS) return true
        // A segment comes as a whole, and the next one is on its way already.
        if (grownMs <= 0) return sinceMs < loadMs
        val gainMs = grownMs - sinceMs
        return gainMs > 0 && (aimMs + PLAYABLE_MS - bufferedMs) * sinceMs / gainMs < loadMs
    }

    private fun stopAt(positionMs: Long) {
        if (active?.let { it.paused && it.positionMs == positionMs } == true) return end()
        engine.pause()
        end()
        engine.seekTo(positionMs)
    }

    private fun goTo(roomMs: Long, isCorrection: Boolean) {
        val room = room ?: return
        val status = active
        // The room's clock runs on past the end. Following it would replay the last instant forever.
        if (status != null && isPastTheEnd(roomMs, status)) return
        // Going on after a pause, the player is there already. One that is opening is on its way to where the
        // room will be. A seek would load that place again.
        val near = room.drift.hardSeekThresholdMs
        if (status != null && status.paused && status.positionMs - roomMs in -near..(if (status.buffering) longestHoldMs else near)) {
            end()
            if (status.buffering) jump = Jump(elapsedMs(), status.positionMs, loads = true)
            return engine.play()
        }
        // The jump under way says itself how far off it landed.
        if (isCorrection && jump != null) return
        val playerMs = playerMs()
        if (isCorrection && status?.paused == false && playerMs != null) {
            if (hold(playerMs, roomMs)) return
            if (playerMs < roomMs) {
                if (behind == null) behind = Behind(elapsedMs(), status.bufferedPositionMs)
                return catchUp(status)
            }
        }
        jumpTo(roomMs)
        engine.play()
    }

    private fun jumpTo(roomMs: Long) {
        end()
        val inside = roomMs + costs.leadMs(loads = false)
        val aim = if (loads(inside) == false) inside else roomMs + costs.leadMs(loads = true)
        val last = active?.durationMs?.let { maxOf(roomMs, it - END_SLACK_MS) } ?: Long.MAX_VALUE
        val target = minOf(aim, last)
        jump = Jump(elapsedMs(), target, loads(target))
        engine.seekTo(target)
    }

    /**
     * Holds the picture until the room gets to where this player already is. That is exact and loads
     * nothing, unlike a seek back. It is this player's own: neither the room nor the viewer sees a pause.
     */
    private fun hold(playerMs: Long, roomMs: Long): Boolean {
        val aheadMs = playerMs - roomMs
        val soft = room?.drift?.softThresholdMs ?: return false
        if (aheadMs <= soft || aheadMs > longestHoldMs) return false
        end()
        holding = true
        engine.hold(true)
        endIn(aheadMs)
        return true
    }

    /** A tick during a hold only says anew how long that is. */
    private fun keepHolding(): Boolean {
        if (!holding) return false
        val playerMs = playerMs() ?: return true
        val aheadMs = playerMs - (room ?: return false).projectedPositionMs(wallMs())
        if (aheadMs > 0) endIn(aheadMs) else end()
        return true
    }

    /**
     * Closes a small gap by speed. The gap is measured anew every second, and each change of speed costs
     * a few milliseconds, about what a nudge wins in that time. So one that closes the gap keeps its speed
     * until that is done, unless a clearly faster one is due.
     */
    private fun nudge(action: SyncplayAction.SoftNudge) {
        val next = action.playbackRate - 1.0
        val now = rate - 1.0
        if (sign(next) != sign(now) || abs(next) - abs(now) >= CLEARLY_FASTER) {
            rate = action.playbackRate
            engine.setRate(rate)
        }
        val longestMs = room?.drift?.maxNudgeMs ?: return
        endIn(minOf(longestMs, (abs(action.driftMs) / abs(rate - 1.0)).toLong()))
    }

    private fun endIn(ms: Long) {
        timer?.cancel()
        timer = scope.launch {
            delay(ms)
            end()
        }
    }

    private fun isPastTheEnd(roomMs: Long, status: PlaybackStatus.Active): Boolean {
        val end = status.durationMs?.minus(END_SLACK_MS) ?: return false
        return roomMs >= end && status.positionMs >= end
    }

    /** Whether a jump to [positionMs] has to load, or null when a part of it is there. */
    private fun loads(positionMs: Long): Boolean? {
        val status = active ?: return true
        return when {
            positionMs < status.positionMs || positionMs > status.bufferedPositionMs -> true
            positionMs + PLAYABLE_MS <= status.bufferedPositionMs -> false
            else -> null
        }
    }

    private companion object {
        /** A picture is always held for this long. For longer only while another jump would take as long. */
        const val MAX_HOLD_MS = 5_000L


        /** Before this a landing says nothing about how fast the buffer fills. */
        const val TOO_EARLY_MS = 1_000L
        const val CLEARLY_FASTER = 0.005

        /** How much of a buffer after a place makes it playable. */
        const val PLAYABLE_MS = 1_000L
    }
}
