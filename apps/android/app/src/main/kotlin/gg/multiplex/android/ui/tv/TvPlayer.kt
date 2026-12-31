package gg.multiplex.android.ui.tv

import android.os.SystemClock
import android.text.format.DateUtils
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.focusable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.FastForward
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Subtitles
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.MutableState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.GoingOn
import gg.multiplex.android.TogetherState
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.GOES_ON
import gg.multiplex.android.playback.waitMessage
import gg.multiplex.android.ui.KeepAwake
import gg.multiplex.android.ui.LiveView
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.DETAILS
import gg.multiplex.android.ui.primitives.DetailsText
import gg.multiplex.android.ui.primitives.SyncStatusLabel
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.rememberLiveView
import gg.multiplex.android.ui.screens.ImageSubtitles
import gg.multiplex.android.ui.screens.ROOM
import gg.multiplex.android.ui.screens.SettingsPane
import gg.multiplex.android.ui.screens.SubtitleOverlay
import gg.multiplex.android.ui.screens.WATCH_TOGETHER
import gg.multiplex.android.ui.screens.canInviteHere
import gg.multiplex.android.ui.screens.episodeNumber
import gg.multiplex.android.ui.screens.roomSyncStatus
import gg.multiplex.android.ui.screens.seatsHere
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.playback.AutoPlay
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.core.playback.Skip
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeoutOrNull

/** A held arrow repeats about twenty times a second; every eighth one skips. */
private const val LIVE_SKIP_REPEATS = 8
private const val CONTROLS_IDLE_MS = 4_000L

/** How long the player waits for something to start before it gives the page back; the reason is in a notice. */
private const val GIVE_UP_MS = 2_000L

/** This close to its end a stopped video has finished. */
private const val FINISHED_SLACK_MS = 500L

internal const val VIDEO = "video"
internal const val PROMPT = "prompt"
internal const val PLAYER_BUTTONS = "buttons"
internal const val SCRUBBER = "scrubber"
internal const val BELOW = "below"
private const val PLAYER_ERROR = "error"

/** What the floating prompt offers, by its buttons. */
internal fun promptItems(prompt: PlayerPrompt, autoPlay: AutoPlay): List<String> = when {
    autoPlay is AutoPlay.Countdown -> listOf("play", "cancel")
    prompt == PlayerPrompt.None -> emptyList()
    else -> listOf("go")
}

/** The buttons over the scrubber. The room's is right before the settings, or the one that makes a room of what plays. */
internal fun playerButtons(inRoom: Boolean, canInvite: Boolean): List<String> = listOfNotNull("subtitles", if (inRoom) "room" else "together".takeIf { canInvite }, "settings")

/**
 * What can be focused over a video. With the controls hidden only a prompt can, so Skip Intro and
 * Up Next take focus when no control has it, and never take it from one that does.
 */
internal fun playerRows(controls: Boolean, prompt: List<String>, buttons: List<String>, below: List<String>, failed: List<String>): List<FocusRow> = when {
    failed.isNotEmpty() -> listOf(FocusRow(PLAYER_ERROR, failed, start = true))
    controls -> listOf(FocusRow(PROMPT, prompt), FocusRow(PLAYER_BUTTONS, buttons), FocusRow(SCRUBBER, listOf(SCRUBBER), start = true), FocusRow(BELOW, below))
    prompt.isNotEmpty() -> listOf(FocusRow(PROMPT, prompt, start = true))
    else -> listOf(FocusRow(VIDEO, listOf(VIDEO), start = true))
}

internal enum class PlayerBack { CancelScrub, LeaveBelow, HideControls, CancelCountdown, Close }

/** What Back does over a video. A scrub the player has not been told about goes first, so nothing is sent. */
internal fun playerBack(scrub: Scrub?, onBelow: Boolean, canHide: Boolean, countdown: Boolean): PlayerBack = when {
    scrub != null && !scrub.sent -> PlayerBack.CancelScrub
    onBelow -> PlayerBack.LeaveBelow
    canHide -> PlayerBack.HideControls
    countdown -> PlayerBack.CancelCountdown
    else -> PlayerBack.Close
}

/** A chapter of the film, or an episode that comes after it: what is under the player's controls. */
private data class Below(val key: String, val title: String, val line: String?, val image: String?, val onOpen: () -> Unit)

private fun isSelect(event: KeyEvent) = event.key == Key.DirectionCenter || event.key == Key.Enter || event.key == Key.NumPadEnter

/** Full-screen video. It covers the page from the press that opened it, with a spinner until there is a picture. */
@Composable
internal fun TvPlayer(viewModel: AppViewModel, nav: TvNavigator, together: TogetherState, active: Boolean) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    val opening by viewModel.opening.collectAsStateWithLifecycle()
    val gone by viewModel.gone.collectAsStateWithLifecycle()
    val playing = (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.track == MediaTrack.Video }
    val room = (together as? TogetherState.InRoom)?.takeIf { WatchTogether.syncs(it, playing?.nowPlaying?.ratingKey) }
    val focus = remember { TvFocus() }
    val close = {
        nav.playerOpen = false
        nav.clearPanels()
        // The room's video only hides, so its lobby keeps everyone and the way back; solo media stops.
        if (room != null) nav.openLobby() else viewModel.stopPlayback()
    }
    LaunchedEffect(playing == null, opening) {
        if (playing == null && opening == null) {
            delay(GIVE_UP_MS)
            close()
        }
    }
    Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) {
        if (playing == null) {
            BackHandler(enabled = active, onBack = close)
            TvFocusScope(focus, listOf(FocusRow(VIDEO, listOf(VIDEO))), active, Modifier.fillMaxSize()) {
                Box(Modifier.fillMaxSize().focusSpot(VIDEO, VIDEO).focusable().semantics { contentDescription = "Starting the video" }, contentAlignment = Alignment.Center) {
                    Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(Tv.gap)) {
                        BusySpinner(Modifier.size(Tv.action))
                        // Its server is only remembered from last time, so there is no stream to wait for yet.
                        gone.values.firstOrNull { it.failure != null }?.let { Text("${it.title}. ${it.why} $GOES_ON", Modifier.width(Tv.copyWidth), style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary, textAlign = TextAlign.Center) }
                    }
                }
            }
        } else {
            Playing(playing, room, viewModel, nav, focus, active, close)
        }
    }
}

@Composable
private fun Playing(status: PlaybackStatus.Active, room: TogetherState.InRoom?, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean, onClose: () -> Unit) {
    val synced = room != null
    val details by viewModel.playing.collectAsStateWithLifecycle()
    val video by viewModel.videoPlayback.collectAsStateWithLifecycle()
    val autoPlay by viewModel.autoPlay.collectAsStateWithLifecycle()
    val cues by viewModel.engine.cues.collectAsStateWithLifecycle()
    val ratio by viewModel.engine.videoAspectRatio.collectAsStateWithLifecycle()
    val quality by viewModel.quality.collectAsStateWithLifecycle()
    val playing = details?.takeIf { it.item.ratingKey == status.nowPlaying.ratingKey }
    val loaded = video?.takeIf { it.item.ratingKey == status.nowPlaying.ratingKey }
    val server = loaded?.server
    val buttons = playerButtons(synced, canInviteHere(status, loaded, viewModel))
    val live = status.nowPlaying.live
    val liveView = rememberLiveView(status, viewModel)
    val duration = status.durationMs?.takeUnless { live }
    val running = !status.paused && !status.buffering && status.error == null
    var controls by remember(status.nowPlaying.ratingKey) { mutableStateOf(true) }
    var activity by remember { mutableIntStateOf(0) }
    val scrubbing = remember(status.nowPlaying.ratingKey) { mutableStateOf<Scrub?>(null) }
    var scrub by scrubbing
    val latest by rememberUpdatedState(status)

    val goingOn by viewModel.goingOn.collectAsStateWithLifecycle()
    val opening = (goingOn as? GoingOn.Opening)?.next
    val ending = playing?.next?.takeIf { synced && GoingOn.isEnding(status) }?.let(PlayerPrompt::UpNext)
    val prompt = ending ?: playing?.let { PlayerPrompt.at(it.item, status.positionMs, status.durationMs, it.next) } ?: PlayerPrompt.None
    val countdown = autoPlay as? AutoPlay.Countdown
    val prompts = if (opening != null) emptyList() else promptItems(prompt, countdown ?: AutoPlay.Idle)
    val below = belowPlayer(playing?.item, server, synced, viewModel, nav) {
        scrub = null
        focus.go(FocusSpot(SCRUBBER, SCRUBBER))
    }
    val canLower = !live && !status.nowPlaying.local && quality.lower() != null
    val waitsFor = status.waitsFor.takeIf { status.error == null }
    val failed = if (waitsFor != null) listOf("retry") else if (status.error == null) emptyList() else listOfNotNull("retry", "lower".takeIf { canLower }, "details".takeIf { status.errorDetails != null })
    val onBelow = focus.current?.row == BELOW && controls

    KeepAwake(status)
    // Leaving the app stops a video here: nobody is watching it. In a room only this screen pauses. A
    // channel left open would keep a tuner from everyone else.
    LifecycleEventEffect(Lifecycle.Event.ON_STOP) { if (live) onClose() else viewModel.leaveVideo() }
    SettleScrub(scrubbing, status, viewModel::seek)
    // The credits are over and nothing follows: back to the page it came from, rather than a frozen last frame.
    val finished = duration != null && status.paused && status.error == null && status.positionMs >= duration - FINISHED_SLACK_MS && scrub == null && countdown == null && !synced
    LaunchedEffect(finished) {
        if (finished) {
            delay(CONTROLS_IDLE_MS)
            onClose()
        }
    }
    val pinned = !running || scrub != null || !active
    LaunchedEffect(controls, activity, pinned) {
        if (!controls || pinned) return@LaunchedEffect
        delay(CONTROLS_IDLE_MS)
        controls = false
    }
    fun show() {
        controls = true
        activity++
        focus.head(FocusSpot(SCRUBBER, SCRUBBER))
    }
    val togglePause = { viewModel.setPaused(!latest.paused, latest.positionAt(SystemClock.elapsedRealtime())) }
    fun skip(direction: Skip) {
        latest.skipTarget(direction, SystemClock.elapsedRealtime())?.let(viewModel::seek)
        show()
    }
    fun scrubBy(event: KeyEvent, forward: Boolean) {
        val key = event.nativeKeyEvent
        if (live) {
            // A channel has no end to scrub to, so a press skips; held, it goes on at a pace one can follow.
            if (key.repeatCount % LIVE_SKIP_REPEATS == 0) skip(if (forward) Skip.Forward else Skip.Back)
        } else if (duration != null) {
            scrub = Scrub.step(scrub, latest.positionAt(SystemClock.elapsedRealtime()), duration, forward, key.eventTime, repeat = key.repeatCount > 0)
        }
    }

    BackHandler(enabled = active) {
        // On its way to a new place the video is loading, but a Back that came too late to take the jump back is no wish to leave.
        when (playerBack(scrub, onBelow, controls && (running || scrub != null), countdown != null)) {
            PlayerBack.CancelScrub -> scrub = null
            PlayerBack.LeaveBelow -> focus.go(FocusSpot(SCRUBBER, SCRUBBER))
            PlayerBack.HideControls -> controls = false
            PlayerBack.CancelCountdown -> viewModel.cancelAutoPlay()
            PlayerBack.Close -> onClose()
        }
    }
    val rows = playerRows(controls, prompts, buttons, below.map { it.key }, failed)
    TvFocusScope(
        focus,
        rows,
        active,
        Modifier.fillMaxSize(),
        onKey = { event ->
            val down = event.type == KeyEventType.KeyDown
            val first = down && event.nativeKeyEvent.repeatCount == 0
            when (event.key) {
                Key.MediaPlayPause -> { if (first) { togglePause(); show() }; return@TvFocusScope true }
                Key.MediaPlay -> { if (first && latest.paused) togglePause(); return@TvFocusScope true }
                Key.MediaPause -> { if (first && !latest.paused) { togglePause(); show() }; return@TvFocusScope true }
                Key.MediaStop -> { if (first) onClose(); return@TvFocusScope true }
                Key.MediaFastForward, Key.MediaRewind -> {
                    if (first) show()
                    if (down) scrubBy(event, event.key == Key.MediaFastForward)
                    return@TvFocusScope true
                }
                Key.MediaNext -> { if (first) playing?.next?.takeUnless { synced }?.let(viewModel::playNext); return@TvFocusScope true }
                Key.Captions -> { if (first) nav.openPanel(TvPanel.PlayerSetting(SettingsPane.Subtitles)); return@TvFocusScope true }
                Key.Menu -> { if (event.type == KeyEventType.KeyUp) nav.openPanel(TvPanel.PlayerSettings); return@TvFocusScope true }
                Key.Back, Key.VolumeUp, Key.VolumeDown, Key.VolumeMute -> return@TvFocusScope false
            }
            if (down) activity++
            if (!controls && failed.isEmpty()) {
                // A prompt answers to OK. Anything else is asking for the controls.
                if (prompts.isNotEmpty() && (isSelect(event) || (countdown != null && (event.key == Key.DirectionLeft || event.key == Key.DirectionRight)))) return@TvFocusScope false
                if (first) show()
                return@TvFocusScope true
            }
            val sideways = event.key == Key.DirectionLeft || event.key == Key.DirectionRight
            if (sideways && focus.current?.row == SCRUBBER) {
                if (down) scrubBy(event, event.key == Key.DirectionRight)
                return@TvFocusScope true
            }
            false
        },
    ) {
        Box(Modifier.fillMaxSize().focusSpot(VIDEO, VIDEO).focusable(enabled = !controls).semantics { contentDescription = status.nowPlaying.title }) {
            viewModel.engine.VideoSurface(Modifier.fillMaxSize())
            ImageSubtitles(cues, ratio, Modifier.matchParentSize())
        }
        if (status.buffering && status.error == null && waitsFor == null) BusySpinner(Modifier.align(Alignment.Center).size(Tv.action).semantics { contentDescription = "Buffering" })
        Fade(controls, Modifier.align(Alignment.TopStart)) { Heading(playing?.item, status, liveView) }
        if (room != null) Fade(controls || status.paused, Modifier.align(Alignment.TopEnd)) { RoomChip(room, viewModel) }
        Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth(), horizontalAlignment = Alignment.End) {
            SubtitleOverlay(cues, Modifier.align(Alignment.CenterHorizontally).padding(bottom = if (controls) Tv.half else Tv.safeX))
            val corner = Modifier.padding(end = Tv.inset, bottom = if (controls) Tv.half else Tv.inset)
            if (opening != null) OpeningNext(opening, corner) else Prompt(prompt, countdown, prompts, viewModel, corner)
            Fade(controls) {
                Column(
                    Modifier.fillMaxWidth().background(Brush.verticalGradient(listOf(Multiplex.palette.canvas.copy(alpha = 0f), Multiplex.palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity)))).padding(top = Tv.gap, bottom = Tv.safeY),
                    Arrangement.spacedBy(Tv.half),
                ) {
                    if (onBelow) {
                        ShelfTitle(belowTitle(playing?.item), Modifier.padding(start = Tv.inset))
                        TvRow(BELOW, below, key = { it.key }, inset = Tv.inset) { entry ->
                            val width = Tv.still * BELOW_SCALE
                            TvCard(FocusSpot(BELOW, entry.key), entry.title, CardShape.Still, serverImage(server, entry.image, width, width / CardShape.Still.aspect.ratio), onClick = entry.onOpen, width = width, lines = listOfNotNull(entry.line), captioned = true)
                        }
                    } else {
                        PlayerButtons(buttons, viewModel, nav, Modifier.padding(horizontal = Tv.inset))
                        Scrubber(status, liveView, scrub, duration, togglePause, onCommit = {
                            scrub?.takeUnless { it.sent }?.let { viewModel.seek(it.targetMs) }
                            scrub = null
                        }, Modifier.padding(horizontal = Tv.inset))
                        // Says there is more below, and holds its place when there is not.
                        Row(Modifier.align(Alignment.CenterHorizontally).height(Tv.gap), Arrangement.spacedBy(Tv.quarter), Alignment.CenterVertically) {
                            if (below.isNotEmpty()) {
                                Icon(Icons.Default.KeyboardArrowDown, null, Modifier.size(Tv.gap), tint = Multiplex.palette.textSecondary)
                                Text(belowTitle(playing?.item), style = MaterialTheme.typography.labelMedium, color = Multiplex.palette.textSecondary)
                            }
                        }
                    }
                }
            }
        }
        status.error?.let { PlaybackFailed(it.message(inRoom = room != null, canLower), status.errorDetails, canLower, viewModel, Modifier.align(Alignment.Center)) }
        waitsFor?.let { PlaybackFailed(waitMessage(it, server?.name, status.paused, inRoom = room != null), null, canLower = false, viewModel, Modifier.align(Alignment.Center), waits = true) }
    }
}

/** Cards under the player are smaller than a page's, so the picture stays in view above them. */
private const val BELOW_SCALE = 0.62f

private fun belowTitle(item: MediaItem?): String = if (item?.chapters?.isNotEmpty() == true) "Chapters" else "Next Episodes"

/** A film's chapters, or the rest of the season. A room stays on its own video. */
@Composable
private fun belowPlayer(item: MediaItem?, server: VerifiedServer?, synced: Boolean, viewModel: AppViewModel, nav: TvNavigator, onPick: () -> Unit): List<Below> {
    if (item == null) return emptyList()
    if (item.chapters.isNotEmpty()) {
        return item.chapters.mapIndexed { index, chapter ->
            Below("chapter:$index", chapter.label, formatClock(chapter.startTimeOffset), chapter.thumb) {
                viewModel.seek(chapter.startTimeOffset)
                onPick()
            }
        }
    }
    val seasonKey = item.parentRatingKey
    if (item.type != "episode" || seasonKey == null || server == null || synced) return emptyList()
    val season = remember(seasonKey) { MediaItem(seasonKey, "/library/metadata/$seasonKey", "season", item.parentTitle ?: item.title) }
    val details by remember(seasonKey, server) { viewModel.catalog.details(server, season) }.collectAsStateWithLifecycle()
    LaunchedEffect(seasonKey, server) { if (details.children == null) viewModel.loadDetails(server, season) }
    return details.children.orEmpty().filter { it.type == "episode" && (it.index ?: 0) > (item.index ?: 0) }.map { next ->
        Below("episode:${next.ratingKey}", next.title, episodeNumber(next), TvCardModel.still(next)) {
            nav.play(server, next)
            onPick()
        }
    }
}

@Composable
private fun Fade(visible: Boolean, modifier: Modifier = Modifier, content: @Composable () -> Unit) =
    AnimatedVisibility(visible, modifier, enter = fadeIn(Multiplex.fadeSpec()), exit = fadeOut(Multiplex.fadeSpec())) { content() }

@Composable
private fun Heading(item: MediaItem?, status: PlaybackStatus.Active, live: LiveView?) {
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    val stage = if (live != null) live.title to live.detail.orEmpty() else item?.let { MediaFacts.title(it) to listOfNotNull(episodeNumber(it), MediaFacts.secondaryTitle(it)).joinToString(" · ").ifBlank { MediaFacts.facts(it).joinToString(" · ") } }
    Box(Modifier.fillMaxWidth().background(Brush.verticalGradient(listOf(palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity), palette.canvas.copy(alpha = 0f))))) {
        Column(Modifier.padding(start = Tv.inset, top = Tv.safeY * 2, bottom = Tv.gap * 3).widthIn(max = Multiplex.viewport.width / 2)) {
            Text(stage?.first ?: status.nowPlaying.title, style = type.headlineLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            (stage?.second ?: status.nowPlaying.subtitle)?.takeIf(String::isNotBlank)?.let { Text(it, style = type.bodyMedium, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
        }
    }
}

/** Whether this screen is with the room, and how many people are in it. */
@Composable
private fun RoomChip(room: TogetherState.InRoom, viewModel: AppViewModel) {
    val sync = roomSyncStatus(viewModel, room)
    val people = seatsHere(room, viewModel).size
    Row(
        Modifier.padding(top = Tv.safeY * 2, end = Tv.inset).background(Multiplex.palette.surface2, CircleShape).height(Tv.tab).padding(horizontal = Tv.half + Tv.quarter).semantics(mergeDescendants = true) {},
        Arrangement.spacedBy(Tv.half + Tv.quarter),
        Alignment.CenterVertically,
    ) {
        SyncStatusLabel(sync)
        if (people > 0) {
            Row(Modifier.semantics { contentDescription = if (people == 1) "1 person here" else "$people people here" }, Arrangement.spacedBy(Tv.quarter), Alignment.CenterVertically) {
                Icon(Icons.Default.Groups, null, Modifier.size(Tv.gap - Tv.quarter), tint = Multiplex.palette.textPrimary)
                Text(people.toString(), style = MaterialTheme.typography.labelLarge, color = Multiplex.palette.textPrimary)
            }
        }
    }
}

@Composable
private fun PlayerButtons(buttons: List<String>, viewModel: AppViewModel, nav: TvNavigator, modifier: Modifier) {
    Row(modifier.fillMaxWidth(), Arrangement.spacedBy(Tv.half, Alignment.End)) {
        buttons.forEach { button ->
            val spot = FocusSpot(PLAYER_BUTTONS, button)
            when (button) {
                "room" -> TvAction(spot, ROOM, Icons.Default.Groups, { nav.openPanel(TvPanel.PlayerRoom) })
                "together" -> TvAction(spot, WATCH_TOGETHER, Icons.Default.Groups, viewModel::pickFriendsHere)
                "subtitles" -> TvAction(spot, "Subtitles", Icons.Default.Subtitles, { nav.openPanel(TvPanel.PlayerSetting(SettingsPane.Subtitles)) })
                else -> TvAction(spot, "Settings", Icons.Default.Settings, { nav.openPanel(TvPanel.PlayerSettings) })
            }
        }
    }
}

/** The part of the bar not played yet, over any video. */
private const val TRACK_ALPHA = 0.32f

/** Goes to where the keys have moved the bar once they rest, and lets go of it on arrival. */
@Composable
internal fun SettleScrub(scrubbing: MutableState<Scrub?>, status: PlaybackStatus.Active?, onSeek: (Long) -> Unit) {
    val latest by rememberUpdatedState(status)
    val current = scrubbing.value
    LaunchedEffect(current) {
        if (current == null) return@LaunchedEffect
        if (!current.sent) {
            delay(Scrub.SETTLE_MS)
            // Back or another press can come before this effect restarts; only the scrub on screen is sent.
            if (scrubbing.value != current) return@LaunchedEffect
            onSeek(current.targetMs)
            scrubbing.value = current.copy(sent = true)
            return@LaunchedEffect
        }
        // The player loads until it gets there. A press meanwhile goes on from the target.
        withTimeoutOrNull(Scrub.ARRIVE_MS) { snapshotFlow { latest?.takeUnless { it.buffering }?.positionMs }.first { it != null && Scrub.arrived(current.targetMs, it) } }
        if (scrubbing.value == current) scrubbing.value = null
    }
}

/** Progress and times. OK pauses, or goes to where the arrows have moved it. */
@Composable
internal fun Scrubber(status: PlaybackStatus.Active, live: LiveView?, scrub: Scrub?, duration: Long?, onToggle: () -> Unit, onCommit: () -> Unit, modifier: Modifier, showsState: Boolean = true) {
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    val focused = LocalTvFocus.current.current?.row == SCRUBBER
    var pressed by remember { mutableStateOf(false) }
    val at = scrub?.targetMs ?: status.positionMs
    val said = if (duration == null) listOfNotNull(live?.label ?: "Live", live?.left).joinToString() else "${DateUtils.formatElapsedTime(at / 1_000)} of ${DateUtils.formatElapsedTime(duration / 1_000)}"
    Row(
        modifier.fillMaxWidth().height(Tv.railItem)
            .onKeyEvent { event ->
                if (!isSelect(event)) return@onKeyEvent false
                // Only a press that began here counts, not the end of the one that showed the controls.
                if (event.type == KeyEventType.KeyDown) pressed = true else if (pressed) {
                    pressed = false
                    if (scrub != null) onCommit() else onToggle()
                }
                true
            }
            .focusSpot(SCRUBBER, SCRUBBER)
            .focusable()
            .semantics { contentDescription = "${if (status.paused) "Paused" else "Playing"}, $said" },
        Arrangement.spacedBy(Tv.half + Tv.quarter),
        Alignment.CenterVertically,
    ) {
        if (showsState) Icon(if (status.paused) Icons.Default.PlayArrow else Icons.Default.Pause, null, Modifier.size(Tv.gap + Tv.half), tint = palette.textPrimary)
        if (duration == null) {
            val fraction = live?.fraction
            val said = if (status.nowPlaying.live) live?.label ?: "LIVE" else formatClock(at)
            Text(said, style = type.titleSmall, color = if (status.nowPlaying.live) palette.live else palette.textPrimary, maxLines = 1, modifier = if (fraction == null) Modifier.weight(1f) else Modifier)
            if (fraction != null) {
                val bar = Tv.px(MultiplexTokens.Primitive.TransportScrubberHeightPx) * if (focused) 3 else 2
                Box(Modifier.weight(1f).height(bar).background(palette.textPrimary.copy(alpha = TRACK_ALPHA), CircleShape)) {
                    Box(Modifier.fillMaxWidth(fraction.coerceIn(0f, 1f)).height(bar).background(palette.live, CircleShape))
                }
            }
            live?.left?.let { Text(it, style = type.titleSmall, color = palette.textSecondary, maxLines = 1) }
            return@Row
        }
        Text(formatClock(at), style = type.titleSmall, color = palette.textPrimary, maxLines = 1)
        val bar = Tv.px(MultiplexTokens.Primitive.TransportScrubberHeightPx) * if (focused) 3 else 2
        Box(Modifier.weight(1f).height(Tv.gap), contentAlignment = Alignment.CenterStart) {
            Box(Modifier.fillMaxWidth().height(bar).background(palette.textPrimary.copy(alpha = TRACK_ALPHA), CircleShape))
            val fraction = (at.toFloat() / duration).coerceIn(0f, 1f)
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                if (fraction > 0f) Box(Modifier.weight(fraction).height(bar).background(palette.accent, CircleShape))
                if (focused) Box(Modifier.size(Tv.gap - Tv.quarter).background(palette.accent, CircleShape))
                if (fraction < 1f) Box(Modifier.weight(1f - fraction))
            }
        }
        Text("-${formatClock((duration - at).coerceAtLeast(0))}", style = type.titleSmall, color = palette.textSecondary, maxLines = 1)
    }
}

/** The next episode on its way, which can take a moment in a room. Back calls it off, with the player. */
@Composable
private fun OpeningNext(next: MediaItem, modifier: Modifier) {
    Row(modifier.width(Tv.panel).background(Multiplex.palette.surface2, Tv.panelShape).padding(Tv.gap).semantics(mergeDescendants = true) { contentDescription = "Opening the next episode" }, Arrangement.spacedBy(Tv.gap), Alignment.CenterVertically) {
        BusySpinner(Modifier.size(Tv.gap))
        Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
            Text("Up Next", style = MaterialTheme.typography.titleSmall, color = Multiplex.palette.textSecondary)
            Text(listOfNotNull(episodeNumber(next), next.title).joinToString(" · "), style = MaterialTheme.typography.titleMedium, color = Multiplex.palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
        }
    }
}

/** Skip Intro, Skip Credits or Up Next, bottom right. */
@Composable
private fun Prompt(prompt: PlayerPrompt, countdown: AutoPlay.Countdown?, items: List<String>, viewModel: AppViewModel, modifier: Modifier) {
    if (items.isEmpty()) return
    val palette = Multiplex.palette
    if (countdown != null) {
        val next = countdown.next
        Column(modifier.width(Tv.panel).background(palette.surface2, Tv.panelShape).padding(Tv.gap), Arrangement.spacedBy(Tv.half + Tv.quarter)) {
            Text("Up Next in ${countdown.seconds}", style = MaterialTheme.typography.titleSmall, color = palette.textSecondary)
            Text(listOfNotNull(episodeNumber(next), next.title).joinToString(" · "), style = MaterialTheme.typography.titleMedium, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.half)) {
                TvButton(FocusSpot(PROMPT, "play"), "Play Now", { viewModel.playNext(next) }, icon = Icons.Default.PlayArrow)
                TvButton(FocusSpot(PROMPT, "cancel"), "Cancel", viewModel::cancelAutoPlay)
            }
        }
        return
    }
    val spot = FocusSpot(PROMPT, "go")
    when (prompt) {
        PlayerPrompt.None -> Unit
        is PlayerPrompt.SkipIntro -> TvButton(spot, "Skip Intro", { viewModel.seek(prompt.marker.endTimeOffset) }, modifier, Icons.Default.FastForward)
        is PlayerPrompt.SkipCredits -> TvButton(spot, "Skip Credits", { viewModel.seek(prompt.marker.endTimeOffset) }, modifier, Icons.Default.FastForward)
        is PlayerPrompt.UpNext -> TvButton(spot, listOfNotNull("Up Next:", episodeNumber(prompt.next), prompt.next.title).joinToString(" "), { viewModel.playNext(prompt.next) }, modifier.widthIn(max = Multiplex.viewport.width / 2), Icons.Default.PlayArrow)
    }
}

/** Playback stopped: why, and the ways on that the message names. */
@Composable
private fun PlaybackFailed(message: String, details: String?, canLower: Boolean, viewModel: AppViewModel, modifier: Modifier, waits: Boolean = false) {
    var open by remember(details) { mutableStateOf(false) }
    Column(modifier.width(Tv.copyWidth).background(Multiplex.palette.surface2, Tv.panelShape).padding(Tv.gap), Arrangement.spacedBy(Tv.gap)) {
        Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap), verticalAlignment = Alignment.CenterVertically) {
            if (waits) BusySpinner(Modifier.size(Tv.gap).semantics { contentDescription = "Trying again" })
            Text(message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary)
        }
        Row(horizontalArrangement = Arrangement.spacedBy(Tv.half)) {
            TvButton(FocusSpot(PLAYER_ERROR, "retry"), "Try Again", viewModel::retryPlayback)
            if (canLower) TvButton(FocusSpot(PLAYER_ERROR, "lower"), "Lower Quality", viewModel::lowerQuality)
            if (details != null) TvButton(FocusSpot(PLAYER_ERROR, "details"), DETAILS, { open = !open })
        }
        if (details != null && open) DetailsText(details)
    }
}
