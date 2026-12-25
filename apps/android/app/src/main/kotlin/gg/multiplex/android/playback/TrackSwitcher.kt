package gg.multiplex.android.playback

import android.os.SystemClock
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.media.withSelection
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.playback.Conversion
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.TrackSwitchCoordinator
import gg.multiplex.core.playback.TrackSwitchCoordinator.ServerSelection
import gg.multiplex.core.playback.TrackSwitchCoordinator.Ticket
import gg.multiplex.core.playback.Viewport
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.util.UUID

/**
 * The on-demand video whose tracks the picker switches. [item] carries the current stream
 * selection in its first part's `selected` flags; [entry] is what the player has loaded.
 */
data class VideoPlayback(
    val server: VerifiedServer?,
    val item: MediaItem,
    val entry: QueueEntry,
    val quality: PlaybackQuality,
) {
    val transport: Transport get() = Transport.of(entry.intent)
    val selection: StreamSelection get() = StreamSelection.of(item.firstPart)
}

/**
 * Applies audio, subtitle and quality changes to the playing video. Choices are saved on the
 * server (`PUT /library/parts/{id}`); the player switches in place when it can, otherwise the
 * stream is re-planned at the current position with a fresh transcode session. Saves and the
 * re-plans that follow them run one at a time under [saving], so a transcode never starts before
 * the selection it reads is persisted. [TrackSwitchCoordinator]'s monotonic tickets let only the
 * newest pick re-plan.
 * Main-thread confined, like [TranscodeSessions].
 */
class TrackSwitcher(
    private val identity: ClientIdentity,
    private val library: LibraryClient,
    private val transcodes: TranscodeSessions,
    private val engine: PlaybackEngine,
    private val decoders: DecoderSupport,
    private val scope: CoroutineScope,
    private val onNotice: (String) -> Unit,
    private val isOnline: () -> Boolean,
    private val newSession: () -> String = { UUID.randomUUID().toString() },
    private val clock: () -> Long = SystemClock::elapsedRealtime,
    private val planDispatcher: CoroutineDispatcher = Dispatchers.Default,
) {
    private val _video = MutableStateFlow<VideoPlayback?>(null)
    val video: StateFlow<VideoPlayback?> = _video.asStateFlow()

    private val order = TrackSwitchCoordinator()
    private var applyJob: Job? = null
    private val saving = Mutex()

    /**
     * Embedded subtitle streams of the tracked item this device could not render on direct play,
     * so a re-plan at Original keeps burning them instead of silently dropping them. Learned when
     * a pick on direct play finds no decodable track, when one opens burned at Original, or when
     * direct play loads with one selected (see [applyOnLoad]). Subtitle files the player cannot
     * side-load need no entry: the planner always burns them.
     */
    private var burnRequired: Set<Long> = emptySet()
    /** Media3 can reject a specific stream even when the device advertises its codec. Null is audio Plex lists no stream for. */
    private var audioTranscodeRequired: Set<Long?> = emptySet()
    /** What the server converts since the tracked item failed to play as it is; null until it does. */
    private var recovery: Conversion? = null

    init {
        scope.launch { engine.failures.collect(::recover) }
    }

    /**
     * Tracks [playback], which was just loaded (null when no on-demand video plays). Picks in flight
     * go stale. [onServer] is what Plex has selected where other tracks play: it is told of them
     * before the first stream it has to make.
     */
    fun track(playback: VideoPlayback?, onServer: StreamSelection? = playback?.selection) {
        order.track(onServer)
        burnRequired = emptySet()
        audioTranscodeRequired = emptySet()
        recovery = null
        loaded(playback)
    }

    /** Native tracks can play offline. A transcode must wait for Plex to accept the selection. */
    suspend fun select(request: TrackRequest, online: Boolean): String? {
        if (_video.value == null || request is TrackRequest.Player) {
            playerOnly(request)
            return null
        }
        val mine = order.pick()
        return saving.withLock {
            if (!order.isCurrent(mine)) return@withLock null
            val current = _video.value ?: return@withLock null
            val part = current.item.firstPart
            val server = current.server
            val partId = part?.id
            val canSave = online && server != null && partId != null && !current.entry.nowPlaying.local
            // Audio that already stopped the player needs a new stream, even if the player lists it as playable.
            val failed = recovery == Conversion.Audio && request is TrackRequest.Audio && request.streamId in audioTranscodeRequired
            fun decide(): TrackSwitch {
                val decision = TrackSwitching.decide(request, current.transport, part, engine.tracks.value, canSave)
                return when {
                    !failed || decision !is TrackSwitch.Native -> decision
                    canSave -> TrackSwitch.Replan(burnSubtitles = false)
                    else -> TrackSwitch.Unavailable(TrackSwitching.NEEDS_SERVER)
                }
            }
            val decision = decide()
            val next = TrackSwitching.selection(request, current.selection) ?: return@withLock null
            // A quality barrier waits for an in-place pick already saving. A newer track pick
            // always replaces it, and only the newest operation may start a new stream.
            fun stale() = order.isStale(mine, inPlace = decision is TrackSwitch.Native)
            val previousServerSelection = order.server
            val saveError = if (canSave && decision !is TrackSwitch.Unavailable) persist(server, partId, next) else null
            if (stale()) return@withLock null
            // Media3 may have refreshed the track groups while PMS was saving.
            val latest = if (decision is TrackSwitch.Native) decide() else decision
            val localOnly = saveError is PlexError.Network && latest is TrackSwitch.Native
            val failure = if (saveError != null && !localOnly) {
                "The track was not switched. ${saveError.message}"
            } else {
                applySelection(current.copy(item = current.item.withSelection(next)), latest, mine)
            }
            if (localOnly && failure == null) return@withLock "The track changed on this device. Your server hears of it once you are connected."
            if (failure == null || stale()) return@withLock null
            // Restore a confirmed change (including a superseded pick) immediately. A lost
            // response alone can wait until the next operation that needs Plex.
            val confirmed = if (saveError == null) order.server else previousServerSelection
            val restore = confirmed is ServerSelection.Confirmed && confirmed.selection != current.selection
            val warning = if (canSave && restore) reconcile(current) else null
            when {
                stale() -> null
                warning != null -> "$failure $warning"
                else -> failure
            }
        }
    }

    private suspend fun applySelection(proposed: VideoPlayback, decision: TrackSwitch, mine: Ticket): String? =
        when (decision) {
            is TrackSwitch.Native -> {
                val failure = applyToPlayer { perform(decision.action) }
                if (failure == null) _video.value = proposed
                failure
            }
            is TrackSwitch.Replan -> {
                decision.transcodeAudioId?.let { audioTranscodeRequired = audioTranscodeRequired + it }
                reload(proposed, decision.burnSubtitles, mine)
            }
            is TrackSwitch.Unavailable -> decision.message
        }

    /** The same FIFO mutex orders picks, restores and quality changes, even across item resets. */
    suspend fun changeQuality(quality: PlaybackQuality, online: Boolean): String? {
        val current = _video.value ?: return null
        if (current.entry.nowPlaying.local) return null
        if (!online || current.server == null) return TrackSwitching.NEEDS_SERVER
        val mine = order.barrier()
        return saving.withLock {
            if (!order.isCurrent(mine)) return@withLock null
            val now = _video.value ?: return@withLock null
            val warning = reconcile(now)
            if (!order.isCurrent(mine)) return@withLock null
            if (warning != null) return@withLock "Quality is unchanged. $warning"
            // At Original a transcode only burns a subtitle the player could not render itself.
            val subtitle = now.selection.subtitleStreamId
            reload(now.copy(quality = quality), subtitle != null && subtitle in burnRequired, mine)
        }
    }

    /**
     * Has the server convert the playing file after it failed on this device. When that is not
     * possible, the player keeps its own error, and a retry that fails again lands here again.
     * Nothing is sent to a Watch Together room: only this device's stream changes.
     */
    private suspend fun recover(failure: StreamFailure) = saving.withLock {
        val mine = order.current()
        val now = _video.value ?: return@withLock
        val intent = now.entry.intent
        val url = when (intent) {
            is PlaybackIntent.Direct -> intent.url
            is PlaybackIntent.Hls -> intent.url
            is PlaybackIntent.Image -> return@withLock
        }
        if (url != failure.url || now.entry.nowPlaying.local || !isOnline()) return@withLock
        val tried = recovery
        val conversion = Conversion.after(failure.fault, intent, tried) ?: return@withLock
        if (reconcile(now) != null || !order.isCurrent(mine)) return@withLock
        // Only the track that failed: another one may still play as it is.
        if (conversion == Conversion.Audio) audioTranscodeRequired = audioTranscodeRequired + now.selection.audioStreamId
        recovery = conversion
        reload(now, burnSubtitles = false, mine)
        // The same stream is still loaded, so the attempt was not used.
        if (_video.value?.entry == now.entry) recovery = tried
    }

    /** Plan off the player thread. Only a current plan can replace the playing session. */
    private suspend fun reload(playback: VideoPlayback, burnSubtitles: Boolean, mine: Ticket): String? {
        val server = playback.server ?: return TrackSwitching.NEEDS_SERVER
        val convert = setOfNotNull(
            Conversion.Audio.takeIf { playback.selection.audioStreamId in audioTranscodeRequired },
            recovery.takeUnless { it == Conversion.Audio },
        )
        val planned = withContext(planDispatcher) {
            PlaybackPlanner.plan(
                identity, server, playback.item, decoders, 0, Viewport(1f, 1f), playback.quality,
                burnSubtitles = burnSubtitles, convert = convert, newSession = newSession,
            )
        }
        if (!order.isCurrent(mine)) return null
        val intent = when (planned) {
            is PlexResult.Err -> return "${planned.error.message} Nothing was changed."
            is PlexResult.Ok -> planned.value
        }
        val active = engine.status.value as? PlaybackStatus.Active
        val positionMs = active?.takeIf { it.nowPlaying.ratingKey == playback.item.ratingKey }?.positionAt(clock()) ?: 0
        val entry = playback.entry.copy(intent = intent)
        val queue = listOf(entry)
        val failure = applyToPlayer { engine.load(queue, 0, positionMs, autoPlay = active?.paused == false) }
        if (failure != null) return failure
        transcodes.replace(server, queue, 0)
        loaded(playback.copy(entry = entry))
        return null
    }

    private fun applyToPlayer(action: () -> Unit): String? = try {
        action()
        when (val status = engine.status.value) {
            is PlaybackStatus.Failed -> status.message
            is PlaybackStatus.Active -> status.error?.message()
            PlaybackStatus.Idle -> null
        }
    } catch (cancelled: CancellationException) {
        throw cancelled
    } catch (_: IllegalStateException) {
        "The player is unavailable. Try again."
    } catch (_: IllegalArgumentException) {
        "The player could not use that track. Pick another one, or try again."
    }

    private fun loaded(playback: VideoPlayback?) {
        _video.value = playback
        val burned = (playback?.transport as? Transport.Transcode)?.burnedSubtitleStreamId
        if (burned != null && playback.quality == PlaybackQuality.Original) burnRequired = burnRequired + burned
        applyOnLoad()
    }

    /** Drain an issued PUT even when its caller is cancelled, before releasing the FIFO mutex. */
    private suspend fun persist(server: VerifiedServer, partId: Long, selection: StreamSelection): PlexError? {
        val session = order.session()
        val saved = withContext(NonCancellable) { library.selectStreams(server, partId, selection) }
        // Plex may have applied a failed PUT before the connection dropped, so a failure is unknown.
        order.recordSave(session, selection, saved = saved is PlexResult.Ok)
        currentCoroutineContext().ensureActive()
        return saved.errorOrNull()
    }

    private suspend fun reconcile(current: VideoPlayback): String? {
        val committed = current.selection
        if (order.isConfirmed(committed)) return null
        val server = current.server ?: return TrackSwitching.NEEDS_SERVER
        val partId = current.item.firstPart?.id ?: return TrackSwitching.NEEDS_SERVER
        val failure = persist(server, partId, committed) ?: return null
        return "Your server does not know which tracks are playing. ${failure.message}"
    }

    /** A single replacement handles both rejected audio and subtitles, after any pending PUT. */
    private fun applyOnLoad() {
        applyJob?.cancel()
        val loaded = _video.value ?: return
        applyJob = scope.launch {
            engine.tracks.first { it.audio.isNotEmpty() || it.subtitles.isNotEmpty() }
            val mine = order.current()
            saving.withLock {
                if (!order.isCurrent(mine)) return@launch
                val now = _video.value?.takeIf { it.entry == loaded.entry } ?: return@launch
                val plan = TrackSwitching.onLoad(now.transport, now.item.firstPart, engine.tracks.value)
                val audio = plan.audioTranscodeRequired?.takeUnless { it in audioTranscodeRequired }
                val burn = plan.burnRequired?.takeUnless { it in burnRequired }
                if (audio == null && burn == null) {
                    plan.overrides.forEach(::perform)
                    return@launch
                }
                if (audio != null) audioTranscodeRequired = audioTranscodeRequired + audio
                val warning = if (now.server == null || now.entry.nowPlaying.local || !isOnline()) {
                    TrackSwitching.NEEDS_SERVER
                } else {
                    reconcile(now)
                }
                if (!order.isCurrent(mine)) return@launch
                val failure = warning ?: reload(now, burnSubtitles = burn != null, mine) ?: return@launch
                if (order.isCurrent(mine)) fallbackFailed(now, plan, failure)
            }
        }
    }

    /** Keep the menu and the next save aligned with Media3, even if its groups refreshed during the PUT. */
    private fun fallbackFailed(now: VideoPlayback, plan: TrackLoad, failure: String) {
        val tracks = engine.tracks.value
        val latest = TrackSwitching.onLoad(now.transport, now.item.firstPart, tracks)
        if (plan.audioTranscodeRequired != null) {
            val actual = TrackSwitching.playingAudioId(now.item.firstPart, tracks)
            if (actual != null && latest.audioTranscodeRequired != null) {
                val selection = now.selection.copy(audioStreamId = actual)
                _video.value = now.copy(item = now.item.withSelection(selection))
            }
            onNotice("The selected audio could not play on this device. Select the audio track again to retry. $failure")
        } else {
            onNotice("Subtitles could not be displayed. Select the subtitle track again to retry. $failure")
        }
        latest.overrides.forEach(::perform)
    }

    private fun playerOnly(request: TrackRequest) = when (request) {
        is TrackRequest.Player -> engine.selectTrack(request.option)
        TrackRequest.SubtitlesOff -> engine.disableSubtitles()
        is TrackRequest.Audio, is TrackRequest.Subtitle -> Unit
    }

    private fun perform(action: PlayerTrackAction) = when (action) {
        is PlayerTrackAction.Select -> engine.selectTrack(action.option)
        PlayerTrackAction.DisableSubtitles -> engine.disableSubtitles()
    }
}
