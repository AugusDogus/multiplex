package gg.multiplex.android.ui

import android.os.SystemClock
import androidx.activity.compose.LocalActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.PredictiveBackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.displayCutoutPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.QueueMusic
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.FastForward
import androidx.compose.material.icons.filled.Forward10
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PictureInPictureAlt
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Replay10
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.IconButtonDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.GoingOn
import gg.multiplex.android.MainActivity
import gg.multiplex.android.Opening
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.SyncStatus
import gg.multiplex.android.TogetherState
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.playback.GOES_ON
import gg.multiplex.android.playback.waitMessage
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.MultiplexBadge
import gg.multiplex.android.ui.primitives.MultiplexMiniPlayer
import gg.multiplex.android.ui.primitives.MultiplexScrubber
import gg.multiplex.android.ui.primitives.MultiplexSkipFlash
import gg.multiplex.android.ui.primitives.SyncStatusLabel
import gg.multiplex.android.ui.screens.ImageSubtitles
import gg.multiplex.android.ui.screens.InviteSheet
import gg.multiplex.android.ui.screens.PlaybackErrorBanner
import gg.multiplex.android.ui.screens.PlayerSettings
import gg.multiplex.android.ui.screens.PlayerSettingsPanel
import gg.multiplex.android.ui.screens.PromptPill
import gg.multiplex.android.ui.screens.QueuePanel
import gg.multiplex.android.ui.screens.ROOM
import gg.multiplex.android.ui.screens.RoomPanel
import gg.multiplex.android.ui.screens.StartRoomSheet
import gg.multiplex.android.ui.screens.SubtitleOverlay
import gg.multiplex.android.ui.screens.WATCH_TOGETHER
import gg.multiplex.android.ui.screens.canInviteHere
import gg.multiplex.android.ui.screens.episodeNumber
import gg.multiplex.android.ui.screens.kindOf
import gg.multiplex.android.ui.screens.roomSyncStatus
import gg.multiplex.android.ui.screens.seatsHere
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.theme.MultiplexDarkTheme
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.playback.AutoPlay
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.core.playback.Skip
import gg.multiplex.core.playback.SubtitleLoss
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlin.math.ceil

/**
 * Playback status changes several times a second while playing, so it is collected only in these
 * leaf slots; the shell around them does not recompose on every position sample.
 */
@Composable
internal fun MiniPlayerSlot(viewModel: AppViewModel, onOpenMusic: () -> Unit, modifier: Modifier = Modifier, onOpenVideo: (() -> Unit)? = null) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    val active = status as? PlaybackStatus.Active ?: return
    val playPause = { viewModel.setPaused(!active.paused, active.positionMs) }
    if (active.nowPlaying.track == MediaTrack.Audio) {
        MultiplexMiniPlayer(active, playPause, viewModel.engine::skipNext, onOpenMusic, modifier)
        return
    }
    // [onOpenVideo] is null while the player is open. A room's video waits behind its lobby instead.
    val together by viewModel.together.collectAsStateWithLifecycle()
    val inRoom = (together as? TogetherState.InRoom)?.let { WatchTogether.syncs(it, active.nowPlaying.ratingKey) } == true
    if (onOpenVideo == null || inRoom) return
    val duration = active.durationMs
    val opening by viewModel.opening.collectAsStateWithLifecycle()
    val finished = duration != null && active.paused && opening == null && active.error == null && active.positionMs >= duration - FINISHED_SLACK_MS
    LaunchedEffect(finished) {
        // What follows starts by itself well within this.
        if (finished) {
            delay(CHROME_IDLE_MS)
            viewModel.stopPlayback()
        }
    }
    MultiplexMiniPlayer(active, playPause, viewModel.engine::skipNext, onOpenVideo, modifier, onClose = viewModel::stopPlayback)
}

/**
 * A film that was asked for while its server is only remembered from last time. There is no stream to
 * open yet, so the player shows that it waits, instead of coming up out of nowhere later.
 */
@Composable
internal fun WaitingPlayer(viewModel: AppViewModel, onClose: () -> Unit) {
    val opening by viewModel.opening.collectAsStateWithLifecycle()
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    val gone by viewModel.gone.collectAsStateWithLifecycle()
    val why = gone.values.firstOrNull { it.failure != null }
    if (opening !is Opening.Title || why == null || (status as? PlaybackStatus.Active)?.nowPlaying?.track == MediaTrack.Video) return
    BackHandler(onBack = onClose)
    MultiplexDarkTheme {
        Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas).pointerInput(Unit) { detectTapGestures {} }) {
            PlaybackErrorBanner("${why.title}. ${why.why} $GOES_ON", null, canLowerQuality = false, onRetry = viewModel::tryAgain, onLowerQuality = {}, Modifier.align(Alignment.Center).safeDrawingPadding(), waits = true)
            Box(Modifier.align(Alignment.TopEnd).safeDrawingPadding().padding((Multiplex.spacing.gutter - IconMargin).coerceAtLeast(0.dp))) { PlayerIcon(Icons.Default.Close, "Close player", onClose) }
        }
    }
}

@Composable
internal fun PlayerSlot(viewModel: AppViewModel, together: TogetherState?, onClose: (synced: Boolean) -> Unit, onMinimize: () -> Unit, onLeaveRoom: () -> Unit) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.track == MediaTrack.Video }?.let {
        // Only the room's own item is synced; solo media in a room keeps speed and Up Next.
        val room = (together as? TogetherState.InRoom)?.takeIf { room -> WatchTogether.syncs(room, it.nowPlaying.ratingKey) }
        MultiplexDarkTheme { PlayerOverlay(viewModel, it, room, onClose = { onClose(room != null) }, onMinimize, onLeaveRoom) }
    }
}

private const val CHROME_IDLE_MS = 4_000L
/** How far from its end a paused video counts as over. */
private const val FINISHED_SLACK_MS = 500L
private const val SKIP_CONFIRMATION_MS = 1_200L

/** How fast the video plays while it is held down. */
private const val HOLD_RATE = 2.0

/** How far down the screen a swipe goes before letting go leaves the player. */
private const val DISMISS_FRACTION = 0.25f

/** A double-tap skip to confirm on screen; [serial] restarts the confirmation on repeated taps. */
private data class SkipFlash(val skip: Skip, val serial: Int)

/**
 * Full-screen video, sideways on phones. A tap shows the controls: the title over the top, large
 * play and skip buttons in the middle, and the scrubber along the bottom. A double tap skips ten
 * seconds, holding plays at 2x, and swiping down or going back keeps it playing in the mini player.
 * [room] is null for solo playback; in a room SyncPlay owns the rate, so speed and hold are off.
 * Always inside [MultiplexDarkTheme]: letterboxing and controls are dark in light mode too.
 */
@Composable
private fun PlayerOverlay(viewModel: AppViewModel, status: PlaybackStatus.Active, room: TogetherState.InRoom?, onClose: () -> Unit, onMinimize: () -> Unit, onLeaveRoom: () -> Unit) {
    val synced = room != null
    val sync = room?.let { roomSyncStatus(viewModel, it) }
    val canMinimize = !synced && status.error == null
    val onLeave = if (canMinimize) onMinimize else onClose
    val bottomChrome = LocalBottomChrome.current
    DisposableEffect(bottomChrome) { onDispose { bottomChrome.playerPx = null } }
    var backProgress by remember { mutableFloatStateOf(0f) }
    var settingsOpen by remember(synced) { mutableStateOf(false) }
    var queueOpen by remember(synced) { mutableStateOf(false) }
    var roomOpen by remember(synced) { mutableStateOf(false) }
    var inviting by remember(synced) { mutableStateOf(false) }
    val picker by viewModel.friendPicker.collectAsStateWithLifecycle()
    val upNext by viewModel.upNext.collectAsStateWithLifecycle()
    val canOpenQueue = !synced && upNext.isNotEmpty()
    val panelOpen = settingsOpen || roomOpen || (queueOpen && canOpenQueue)
    val closePanels = {
        settingsOpen = false
        queueOpen = false
        roomOpen = false
    }
    val details by viewModel.playing.collectAsStateWithLifecycle()
    val video by viewModel.videoPlayback.collectAsStateWithLifecycle()
    val rawTracks by viewModel.engine.tracks.collectAsStateWithLifecycle()
    val cues by viewModel.engine.cues.collectAsStateWithLifecycle()
    val quality by viewModel.quality.collectAsStateWithLifecycle()
    val autoPlayEnabled by viewModel.autoPlayEnabled.collectAsStateWithLifecycle()
    val autoPlay by viewModel.autoPlay.collectAsStateWithLifecycle()
    var upNextDismissed by remember(status.nowPlaying) { mutableStateOf(false) }
    val playing = details?.takeIf { it.item.ratingKey == status.nowPlaying.ratingKey }
    val loaded = video?.takeIf { it.item.ratingKey == status.nowPlaying.ratingKey }
    val transport = loaded?.transport
    val tracks = remember(rawTracks, playing?.item, transport) { TrackMenu.of(playing?.item?.firstPart, rawTracks, transport) }
    val videoAspectRatio by viewModel.engine.videoAspectRatio.collectAsStateWithLifecycle()
    val live = status.nowPlaying.live
    val liveView = rememberLiveView(status, viewModel)
    val canPickQuality = !live && !status.nowPlaying.local
    val activity = LocalActivity.current as? MainActivity
    val pip = activity?.inPictureInPicture == true
    val running = !status.paused && !status.buffering && status.error == null
    var chrome by remember(status.nowPlaying) { mutableStateOf(true) }
    var scrubbing by remember(status.nowPlaying) { mutableStateOf(false) }
    val pinned = !running || scrubbing || panelOpen
    KeepAwake(status)
    DisposableEffect(activity) {
        activity?.fullscreen(true)
        activity?.landscape(true)
        onDispose {
            activity?.updatePip(false, null)
            activity?.landscape(false)
            activity?.fullscreen(false)
        }
    }
    LaunchedEffect(activity, running, videoAspectRatio) { activity?.updatePip(running, videoAspectRatio) }
    LaunchedEffect(pip) {
        closePanels()
        scrubbing = false
        chrome = true
        if (!pip) activity?.fullscreen(true)
    }
    LaunchedEffect(chrome, pinned, status.nowPlaying, pip) {
        if (pinned) chrome = true
        else if (chrome && !pip) {
            delay(CHROME_IDLE_MS)
            chrome = false
        }
    }
    val goingOn by viewModel.goingOn.collectAsStateWithLifecycle()
    val prompt = playing?.let { PlayerPrompt.at(it.item, status.positionMs, status.durationMs, it.next) } ?: PlayerPrompt.None
    val spacing = Multiplex.spacing
    val canSkip = status.durationMs != null || live
    // The gesture handlers outlive recompositions, so they read the newest state through these.
    val latest by rememberUpdatedState(status)
    val currentPinned by rememberUpdatedState(pinned)
    val currentPanelOpen by rememberUpdatedState(panelOpen)
    val currentOnLeave by rememberUpdatedState(onLeave)
    val canHold by rememberUpdatedState(!synced && !live && running)
    var flash by remember(status.nowPlaying) { mutableStateOf<SkipFlash?>(null) }
    LaunchedEffect(flash) {
        if (flash != null) {
            delay(SKIP_CONFIRMATION_MS)
            flash = null
        }
    }
    // The speed to go back to when the finger lifts; null while nothing is held.
    var heldFrom by remember { mutableStateOf<Double?>(null) }
    val haptics = LocalHapticFeedback.current
    val scope = rememberCoroutineScope()
    val pull = remember { Animatable(0f) }
    val settle = Multiplex.liftSpec<Float>()
    val skip = { direction: Skip -> latest.skipTarget(direction, SystemClock.elapsedRealtime())?.let(viewModel::seek) }

    PredictiveBackHandler { progress ->
        try {
            progress.collect { backProgress = it.progress }
            currentOnLeave()
        } catch (e: CancellationException) {
            backProgress = 0f
            throw e
        }
    }
    Box(
        Modifier.fillMaxSize()
            .graphicsLayer {
                val scale = 1f - backProgress * (1f - 1f / MultiplexTokens.Focus.Scale)
                scaleX = scale
                scaleY = scale
                translationY = pull.value
            }
            .background(Multiplex.palette.canvas),
    ) {
        viewModel.engine.VideoSurface(Modifier.fillMaxSize())
        ImageSubtitles(cues, videoAspectRatio, Modifier.matchParentSize())
        if (!pip) {
            Box(
                Modifier.matchParentSize()
                    .pointerInput(Unit) {
                        detectVerticalDragGestures(
                            onDragEnd = {
                                if (pull.value > size.height * DISMISS_FRACTION) currentOnLeave() else scope.launch { pull.animateTo(0f, settle) }
                            },
                            onDragCancel = { scope.launch { pull.animateTo(0f, settle) } },
                        ) { change, dy ->
                            // A finger that is holding for speed often drifts; that is not a swipe.
                            if (heldFrom != null) return@detectVerticalDragGestures
                            change.consume()
                            scope.launch { pull.snapTo((pull.value + dy).coerceAtLeast(0f)) }
                        }
                    }
                    .pointerInput(canSkip) {
                        detectTapGestures(
                            onPress = {
                                try {
                                    awaitRelease()
                                } finally {
                                    heldFrom?.let { rate ->
                                        viewModel.setSpeed(rate)
                                        heldFrom = null
                                    }
                                }
                            },
                            onLongPress = {
                                if (canHold && heldFrom == null) {
                                    heldFrom = latest.rate.toDouble()
                                    viewModel.setSpeed(HOLD_RATE)
                                    haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                                }
                            },
                            onTap = { if (currentPanelOpen) closePanels() else if (!currentPinned) chrome = !chrome },
                            // Double tap the left half to skip back, the right half to skip forward.
                            onDoubleTap = if (!canSkip) null else { offset ->
                                val direction = Skip.forTap(offset.x, size.width.toFloat())
                                latest.skipTarget(direction, SystemClock.elapsedRealtime())?.let { target ->
                                    viewModel.seek(target)
                                    flash = SkipFlash(direction, (flash?.serial ?: 0) + 1)
                                }
                            },
                        )
                    }
                    // TalkBack gets the buttons in place of the gestures.
                    .semantics { contentDescription = "Video" },
            )
        }
        if (pip) {
            SubtitleOverlay(cues, Modifier.align(Alignment.BottomCenter).padding(bottom = spacing.half))
            return@Box
        }
        flash?.let {
            MultiplexSkipFlash(it.skip, Modifier.align(if (it.skip == Skip.Forward) Alignment.CenterEnd else Alignment.CenterStart).padding(horizontal = spacing.gutter * 2))
        }
        val controls = (chrome || pinned) && heldFrom == null
        Fading(controls, Modifier.align(Alignment.TopCenter)) { TitleBar(playing?.item, status, live = liveView, sync, viewModel) }
        if (heldFrom != null) HoldPill(Modifier.align(Alignment.TopCenter).safeDrawingPadding().padding(top = spacing.half))
        val error = status.error
        val waitsFor = status.waitsFor.takeIf { error == null }
        val canLower = canPickQuality && quality.lower() != null
        val problem = error?.message(inRoom = synced, canLower) ?: waitsFor?.let { waitMessage(it, loaded?.server?.name, status.paused, inRoom = synced) }
        if (problem != null) {
            PlaybackErrorBanner(
                problem,
                status.errorDetails,
                canLowerQuality = canLower && error != null,
                onRetry = viewModel::retryPlayback,
                onLowerQuality = viewModel::lowerQuality,
                modifier = Modifier.align(Alignment.Center).safeDrawingPadding(),
                waits = waitsFor != null,
            )
        } else {
            Fading(controls && !panelOpen, Modifier.align(Alignment.Center)) {
                CenterControls(status, canSkip, onSkip = { skip(it) }, onPlayPause = { viewModel.setPaused(!status.paused, status.positionMs) })
            }
        }
        Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth().onSizeChanged { bottomChrome.playerPx = it.height }, horizontalAlignment = Alignment.End) {
            SubtitleOverlay(cues, Modifier.align(Alignment.CenterHorizontally).padding(bottom = spacing.half))
            // As far from the bottom as from the side.
            val corner = Modifier.displayCutoutPadding().padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.gutter)
            // The countdown runs to the very end, which can be past the credits.
            val isOpening = goingOn is GoingOn.Opening
            val following = (goingOn as? GoingOn.Opening)?.next ?: (prompt as? PlayerPrompt.UpNext)?.next ?: (autoPlay as? AutoPlay.Countdown)?.next ?: playing?.next?.takeIf { synced && GoingOn.isEnding(status) }
            if (following != null) {
                if (!upNextDismissed || isOpening) {
                    val startsItself = (autoPlayEnabled || upNext.isNotEmpty()) && goingOn is GoingOn.Staying
                    UpNextCard(
                        following,
                        isOpening = isOpening,
                        seconds = status.durationMs?.takeIf { startsItself }?.let { ceil((it - status.positionMs).coerceAtLeast(0) / 1_000.0).toInt() },
                        onDismiss = {
                            upNextDismissed = true
                            viewModel.cancelAutoPlay()
                        },
                        onPlay = { viewModel.playNext(following) },
                        modifier = corner,
                    )
                }
            } else {
                PromptPill(prompt, onSkipTo = viewModel::seek, modifier = corner.height(PromptHeight))
            }
            Fading(controls) {
                Box(
                    Modifier.fillMaxWidth()
                        .background(Brush.verticalGradient(listOf(Multiplex.palette.canvas.copy(alpha = 0f), Multiplex.palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity))))
                        .displayCutoutPadding()
                        .padding(start = spacing.gutter, top = spacing.half, end = spacing.gutter, bottom = spacing.gutter),
                ) { MultiplexScrubber(status, liveView, onSeek = viewModel::seek, onScrubbing = { scrubbing = it }) }
            }
        }
        // Over everything, so they stay in reach whatever else is showing.
        Fading(controls, Modifier.align(Alignment.TopEnd)) {
            // The last glyph is as far from the top as from the side, on the same margin as the title.
            Row(Modifier.safeDrawingPadding().padding((spacing.gutter - IconMargin).coerceAtLeast(0.dp))) {
                if (activity?.supportsPip == true) PlayerIcon(Icons.Default.PictureInPictureAlt, "Picture-in-picture") { activity.enterPip(running, videoAspectRatio) }
                if (canOpenQueue) {
                    PlayerIcon(Icons.AutoMirrored.Filled.QueueMusic, "Queue") {
                        settingsOpen = false
                        queueOpen = !queueOpen
                    }
                }
                // Right before the settings, as in every app.
                if (room != null) {
                    PlayerIcon(Icons.Default.Groups, ROOM) {
                        settingsOpen = false
                        roomOpen = !roomOpen
                    }
                } else if (canInviteHere(status, loaded, viewModel)) {
                    PlayerIcon(Icons.Default.Groups, WATCH_TOGETHER) {
                        closePanels()
                        viewModel.pickFriendsHere()
                    }
                }
                PlayerIcon(Icons.Default.Settings, "Playback settings") {
                    queueOpen = false
                    roomOpen = false
                    settingsOpen = !settingsOpen
                }
                if (canMinimize) PlayerIcon(Icons.Default.KeyboardArrowDown, "Minimize player", onMinimize)
                PlayerIcon(Icons.Default.Close, "Close player", onClose)
            }
        }
        val panel = Modifier.align(Alignment.TopEnd).safeDrawingPadding().padding(top = IconTarget + spacing.half, end = spacing.half, bottom = spacing.half)
        if (queueOpen && canOpenQueue) QueuePanel(viewModel, onDismiss = closePanels, modifier = panel)
        if (roomOpen && room != null) {
            val snapshot by room.session.state.collectAsStateWithLifecycle()
            RoomPanel(
                seatsHere(room, viewModel),
                onInvite = {
                    roomOpen = false
                    inviting = true
                }.takeIf { room.hosting },
                onReconnect = viewModel::reconnectRoom.takeIf { snapshot.link == LinkState.Closed },
                onLeave = onLeaveRoom,
                onDismiss = closePanels,
                modifier = panel,
            )
        }
        if (inviting && room != null) InviteSheet(room.room, viewModel, onDismiss = { inviting = false })
        picker?.takeIf { it.goesOn }?.let { StartRoomSheet(it, viewModel) }
        if (settingsOpen) {
            PlayerSettingsPanel(
                PlayerSettings(
                    quality = quality.takeIf { canPickQuality },
                    speed = status.rate.toDouble().takeIf { !synced && !live },
                    tracks = tracks,
                    autoPlay = autoPlayEnabled.takeIf { !live && (!synced || playing?.item?.type == "episode") },
                    subtitleLoss = loaded?.let { SubtitleLoss.of(it.entry.intent, it.item, LocalConfiguration.current.isScreenHdr) },
                ),
                onQuality = viewModel::setQuality,
                onSpeed = viewModel::setSpeed,
                onTrack = viewModel::selectTrack,
                onSubtitlesOff = viewModel::disableSubtitles,
                onAutoPlay = viewModel::setAutoPlay,
                onDismiss = { settingsOpen = false },
                modifier = panel,
            )
        }
    }
}

private val IconTarget = 48.dp

/** Between the edge of a button and the glyph in it. */
private val IconMargin = 12.dp

/** A full touch target, so no invisible margin is added below it and the gaps stay even. */
private val PromptHeight = 48.dp

@Composable
private fun Fading(visible: Boolean, modifier: Modifier = Modifier, content: @Composable () -> Unit) =
    AnimatedVisibility(visible, modifier, enter = fadeIn(Multiplex.fadeSpec()), exit = fadeOut(Multiplex.fadeSpec())) { content() }

@Composable
private fun PlayerIcon(icon: ImageVector, label: String, onClick: () -> Unit) = IconButton(onClick) { Icon(icon, label, tint = Multiplex.palette.textPrimary) }

/** What is playing, large, over a fade of the video: its title, episode, then year, rating, runtime and library. */
@Composable
private fun TitleBar(item: MediaItem?, status: PlaybackStatus.Active, live: LiveView?, sync: SyncStatus?, viewModel: AppViewModel) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    Box(
        Modifier.fillMaxWidth()
            .background(Brush.verticalGradient(listOf(palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity), palette.canvas.copy(alpha = 0f))))
            .safeDrawingPadding()
            .padding(start = spacing.gutter, top = spacing.gutter, end = spacing.gutter, bottom = spacing.gutter * 2),
    ) {
        val detail = if (live != null) live.detail else item?.let { listOfNotNull(episodeNumber(it), MediaFacts.secondaryTitle(it)) }?.joinToString(" · ")
        Column(Modifier.fillMaxWidth(TITLE_FRACTION), verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
            Text(
                live?.title ?: item?.let(MediaFacts::title) ?: status.nowPlaying.title,
                style = type.displaySmall,
                color = palette.textPrimary,
                // On a small phone two large lines would push the episode's behind the buttons in the middle.
                maxLines = if (Multiplex.largeText && Multiplex.viewport.isSmallPhone && !detail.isNullOrEmpty()) 1 else 2,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.semantics { heading() },
            )
            detail?.takeIf(String::isNotEmpty)?.let {
                Text(it, style = type.bodyLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            if (item != null && live == null) PlayingFacts(item, viewModel)
            if (sync != null) SyncStatusLabel(sync)
        }
    }
}

/** The title's share of the width, clear of the buttons beside it. */
private const val TITLE_FRACTION = 0.7f

@Composable
private fun PlayingFacts(item: MediaItem, viewModel: AppViewModel) {
    val palette = Multiplex.palette
    val style = MaterialTheme.typography.bodyMedium
    val shelves by viewModel.shelves.collectAsStateWithLifecycle()
    // Rooms and offline copies may not say which library the title is in.
    val library = item.librarySectionTitle ?: kindOf(item)?.let { kind -> ServerShelf.libraries(shelves).firstOrNull { it.kind == kind }?.title }
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half)) {
        item.year?.let { Text(it.toString(), style = style, color = palette.textSecondary) }
        item.contentRating?.let { MultiplexBadge(it, filled = false) }
        item.duration?.takeIf { it > 0 }?.let { Text(MediaFormat.duration(it), style = style, color = palette.textSecondary) }
        library?.let { Text(it, style = style, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
    }
}

private val SkipDisc = 56.dp
private val PlayDisc = 80.dp
private const val DISC_ALPHA = 0.5f
private const val DISC_EDGE_ALPHA = 0.2f

/** Back ten seconds, play or pause, forward ten seconds, on discs dark enough for any frame. */
@Composable
private fun CenterControls(status: PlaybackStatus.Active, canSkip: Boolean, onSkip: (Skip) -> Unit, onPlayPause: () -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter + Multiplex.spacing.half)) {
        val now = SystemClock.elapsedRealtime()
        val goes = { skip: Skip -> !status.nowPlaying.live || status.skipTarget(skip, now) != null }
        if (canSkip) Disc(Icons.Default.Replay10, "Back 10 seconds", SkipDisc, enabled = goes(Skip.Back)) { onSkip(Skip.Back) }
        Box(contentAlignment = Alignment.Center) {
            Disc(if (status.paused) Icons.Default.PlayArrow else Icons.Default.Pause, if (status.paused) "Play" else "Pause", PlayDisc, onClick = onPlayPause)
            if (status.buffering) CircularProgressIndicator(Modifier.size(PlayDisc).semantics { contentDescription = "Buffering" }, color = Multiplex.palette.textPrimary)
        }
        if (canSkip) Disc(Icons.Default.Forward10, "Forward 10 seconds", SkipDisc, enabled = goes(Skip.Forward)) { onSkip(Skip.Forward) }
    }
}

@Composable
private fun Disc(icon: ImageVector, label: String, size: Dp, enabled: Boolean = true, onClick: () -> Unit) {
    val palette = Multiplex.palette
    IconButton(
        onClick,
        enabled = enabled,
        modifier = Modifier.size(size).border(1.dp, palette.textPrimary.copy(alpha = DISC_EDGE_ALPHA), CircleShape),
        colors = IconButtonDefaults.iconButtonColors(containerColor = palette.canvas.copy(alpha = DISC_ALPHA), contentColor = palette.textPrimary, disabledContainerColor = palette.canvas.copy(alpha = DISC_ALPHA)),
        shape = CircleShape,
    ) { Icon(icon, label, Modifier.size(size / 2)) }
}

/** Shown while the video is held at double speed. */
@Composable
private fun HoldPill(modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        modifier.background(palette.canvas.copy(alpha = MultiplexTokens.Primitive.SheetScrimOpacity), CircleShape).padding(horizontal = spacing.half + spacing.quarter, vertical = spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        Text("2x", style = MaterialTheme.typography.titleSmall, color = palette.textPrimary)
        Icon(Icons.Default.FastForward, "Playing at double speed", Modifier.size(spacing.gutter), tint = palette.textPrimary)
    }
}

private val UpNextWidth = 300.dp

/** The next episode, over the credits: when it starts by itself, if it does, and a way out of it. In a room it can take a moment to open. */
@Composable
internal fun UpNextCard(next: MediaItem, seconds: Int?, onDismiss: () -> Unit, onPlay: () -> Unit, modifier: Modifier = Modifier, isOpening: Boolean = false) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    Column(modifier.widthIn(max = UpNextWidth).clip(Multiplex.sheetShape).background(palette.surface2).padding(spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        Column {
            Text("Up Next", style = type.labelLarge, color = palette.textSecondary)
            Text(listOfNotNull(episodeNumber(next), next.title).joinToString(" · "), style = type.titleMedium, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
            if (seconds != null) Text("Playing in ${seconds}s", style = type.bodySmall, color = palette.textSecondary)
        }
        Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            Button(onClick = onPlay, enabled = !isOpening, modifier = Modifier.weight(1f)) {
                if (isOpening) BusySpinner(Modifier.size(ButtonDefaults.IconSize).semantics { contentDescription = "Opening the next episode" }) else Text("Play Now")
            }
            if (!isOpening) OutlinedButton(onClick = onDismiss, modifier = Modifier.weight(1f)) { Text("Dismiss") }
        }
    }
}
