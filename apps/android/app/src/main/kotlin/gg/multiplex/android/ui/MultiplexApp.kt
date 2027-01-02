package gg.multiplex.android.ui

import androidx.activity.compose.LocalActivity
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.displayCutoutPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.WifiOff
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.MainActivity
import gg.multiplex.android.Phase
import gg.multiplex.android.Remote
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.primitives.LocalNotice
import gg.multiplex.android.ui.primitives.LocalReturns
import gg.multiplex.android.ui.primitives.MultiplexNotice
import gg.multiplex.android.ui.primitives.Notice
import gg.multiplex.android.ui.primitives.NoticeTimeout
import gg.multiplex.android.ui.screens.ErrorScreen
import gg.multiplex.android.ui.screens.LocalPhotoOrigin
import gg.multiplex.android.ui.screens.ProfileSheet
import gg.multiplex.android.ui.screens.ReachScreen
import gg.multiplex.android.ui.screens.SignInScreen
import gg.multiplex.android.ui.screens.SignOutSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.reach.Reaching
import kotlinx.coroutines.delay

/** What the bottom chrome on screen covers, in px and with system insets, so a notice floats right above it. */
internal class BottomChrome {
    /** The navigation bar and mini-player. */
    var shellPx by mutableIntStateOf(0)

    /** The notice above those that the page's server is gone. */
    var noticePx by mutableIntStateOf(0)

    /** The player's controls; null while no video is on screen. */
    var playerPx by mutableStateOf<Int?>(null)

    /** Whether the screen itself says that the server cannot be reached, and why. */
    var saysUnreachable by mutableStateOf(false)
}

internal val LocalBottomChrome = staticCompositionLocalOf { BottomChrome() }

@Composable
fun MultiplexApp(viewModel: AppViewModel) {
    val message by viewModel.notice.collectAsStateWithLifecycle()
    val notice = remember(message) { message?.let { Notice(it.message, it.details, viewModel::dismissNotice) } }
    val chrome = remember { BottomChrome() }
    val pip = (LocalActivity.current as? MainActivity)?.inPictureInPicture == true
    val online by viewModel.online.collectAsStateWithLifecycle()
    val playback by viewModel.engine.status.collectAsStateWithLifecycle()
    CompositionLocalProvider(LocalNotice provides notice, LocalBottomChrome provides chrome, LocalPhotoOrigin provides viewModel.photoOrigin) {
        Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) {
            PictureScope(viewModel) { Screens(viewModel) }
            // Picture-in-picture has no room for either; a notice waits, unread, for the full app.
            if (!pip) {
                val system = WindowInsets.ime.union(WindowInsets.navigationBars).asPaddingValues().calculateBottomPadding()
                val covered = with(LocalDensity.current) { (chrome.playerPx ?: chrome.shellPx).toDp() }
                val notices = with(LocalDensity.current) { (if (chrome.playerPx == null) chrome.noticePx else 0).toDp() }
                val gap = Multiplex.spacing.half
                Column(
                    Modifier.align(Alignment.BottomCenter).displayCutoutPadding().padding(start = gap, end = gap, bottom = maxOf(system, covered) + notices + gap),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(gap),
                ) {
                    // A downloaded video on screen needs no network, so there is nothing to wait for.
                    val watchingDownload = chrome.playerPx != null && (playback as? PlaybackStatus.Active)?.nowPlaying?.local == true
                    OfflineBanner(visible = !online && !watchingDownload && !chrome.saysUnreachable)
                    if (notice != null) {
                        if (!notice.showsDetails) NoticeTimeout(notice)
                        MultiplexNotice(notice)
                    }
                }
            }
        }
    }
}

/** A quiet pill while the device has no network. Screens keep what they have and requests retry on their own. */
@Composable
private fun OfflineBanner(visible: Boolean, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    AnimatedVisibility(
        visible,
        modifier,
        enter = fadeIn(Multiplex.fadeSpec()) + slideInVertically(Multiplex.slideSpec()) { it },
        exit = fadeOut(Multiplex.fadeSpec()) + slideOutVertically(Multiplex.slideSpec()) { it },
    ) {
        Row(
            Modifier.background(palette.surface3, CircleShape).padding(horizontal = spacing.half + spacing.quarter, vertical = spacing.half)
                .semantics(mergeDescendants = true) { liveRegion = LiveRegionMode.Polite },
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(spacing.half),
        ) {
            Icon(Icons.Default.WifiOff, null, Modifier.size(spacing.gutter), tint = palette.warning)
            Text(OFFLINE, style = MaterialTheme.typography.bodyMedium, color = palette.textPrimary, maxLines = 1)
        }
    }
}

const val OFFLINE = "Offline, waiting to reconnect"

@Composable
private fun Screens(viewModel: AppViewModel) {
    val phase by viewModel.phase.collectAsStateWithLifecycle()
    // Where the viewer gets while the server has not answered.
    val waiting = rememberNavigator(viewModel)
    when (val p = phase) {
        Phase.Starting -> if (isStartSlow()) WaitingShell(viewModel, waiting, "Starting Multiplex")
        is Phase.SignIn -> SignInScreen(
            p.step,
            onStart = viewModel::startLink,
            onReturn = viewModel::signInReturned,
            onCancel = viewModel::cancelLink,
        )
        is Phase.Failed -> ErrorScreen(p.error, onRetry = viewModel::signInAgain)
        is Phase.Reaching -> ReachServer(viewModel, p, waiting)
        // Everything under the shell belongs to one profile and one selected server.
        is Phase.Ready -> key(p.home.scope) { ServerScope(viewModel, p.home.server) { Shell(viewModel, p.home, waiting) } }
    }
}

/** Whether Android's launch screen has gone before anything was there. Until then a skeleton would not be seen, and drawing it only holds up what was kept. */
@Composable
internal fun isStartSlow(): Boolean {
    var isSlow by remember { mutableStateOf(false) }
    LaunchedEffect(Unit) {
        delay(MainActivity.LAUNCH_MS)
        isSlow = true
    }
    return isSlow
}

/** Nothing moves away under a viewer who is [busy] with a list of servers or with a download. */
@Composable
internal fun HoldReaching(viewModel: AppViewModel, busy: Boolean) {
    LaunchedEffect(busy) { viewModel.holdReaching(busy) }
    WhileInFront(viewModel)
}

/** With nobody looking, no server is asked whether it is back. */
@Composable
internal fun WhileInFront(viewModel: AppViewModel) {
    LifecycleEventEffect(Lifecycle.Event.ON_START) { viewModel.cameToFront() }
    LifecycleEventEffect(Lifecycle.Event.ON_STOP) { viewModel.leftFront() }
}

/** What pictures need to know, on every page of the phone and the TV app. */
@Composable
internal fun PictureScope(viewModel: AppViewModel, content: @Composable () -> Unit) {
    val known by viewModel.servers.collectAsStateWithLifecycle()
    val returns by viewModel.returns.collectAsStateWithLifecycle()
    CompositionLocalProvider(LocalKnownServers provides known.servers, LocalReturns provides returns, content = content)
}

@Composable
private fun ReachServer(viewModel: AppViewModel, reaching: Phase.Reaching, waiting: Navigator) {
    val states by viewModel.downloads.collectAsStateWithLifecycle()
    val copies = remember(states, reaching.offlineProfile) { reaching.offlineProfile?.let { DownloadManager.completed(states, it) }.orEmpty() }
    var choosing by rememberSaveable(reaching.offlineProfile) { mutableStateOf(false) }
    var switching by rememberSaveable(reaching.offlineProfile) { mutableStateOf(false) }
    var leaving by rememberSaveable(reaching.offlineProfile) { mutableStateOf(false) }
    val loaded by viewModel.profiles.collectAsStateWithLifecycle()
    val profiles = (loaded as? Remote.Loaded)?.value.orEmpty()
    val hasCard = reaching.state.hasCard
    // The card gives way to the one place that needs no server, and is back behind it.
    val offline = waiting.destination == Destination.Downloads && copies.isNotEmpty()
    // Without its card and its profiles, as after a restart, there is no list to hold anything for.
    val isSwitching = switching && hasCard && profiles.size > 1
    val playback by viewModel.engine.status.collectAsStateWithLifecycle()
    HoldReaching(viewModel, (offline && (hasCard || playback is PlaybackStatus.Active)) || choosing || isSwitching || (leaving && hasCard))
    val chrome = LocalBottomChrome.current
    DisposableEffect(offline) {
        chrome.saysUnreachable = !offline
        onDispose { chrome.saysUnreachable = false }
    }
    if (hasCard && !offline) {
        // It has no player, for what was begun in Downloads.
        LaunchedEffect(Unit) { viewModel.stopPlayback() }
        ReachScreen(
            viewModel,
            reaching.state,
            choosing,
            { choosing = it },
            onProfiles = { switching = true }.takeIf { reaching.state.canSwitchProfile(profiles.size) },
            onOffline = waiting::openDownloads.takeIf { copies.isNotEmpty() },
            onSignOut = { leaving = true },
        )
        if (isSwitching) ProfileSheet(reaching.offlineProfile, viewModel, profiles) { switching = false }
        if (leaving) SignOutSheet(reaching.offlineProfile, viewModel) { leaving = false }
        return
    }
    WaitingShell(viewModel, waiting, reaching.state.connecting, reaching.state.server, reaching.profile, copies)
    if (offline) PlayerSlot(viewModel, together = null, onClose = { viewModel.stopPlayback() }, onMinimize = viewModel::stopPlayback, onLeaveRoom = viewModel::leaveRoom)
}
