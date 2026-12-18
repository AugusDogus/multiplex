package gg.multiplex.android.ui

import androidx.activity.compose.BackHandler
import androidx.activity.compose.PredictiveBackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.LiveTv
import androidx.compose.material.icons.filled.Movie
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.PhotoLibrary
import androidx.compose.material.icons.filled.Tv
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.Icon
import androidx.compose.material3.ShortNavigationBar
import androidx.compose.material3.ShortNavigationBarDefaults
import androidx.compose.material3.ShortNavigationBarItem
import androidx.compose.material3.Snackbar
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.WideNavigationRail
import androidx.compose.material3.WideNavigationRailItem
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.chrisbanes.haze.hazeSource
import dev.chrisbanes.haze.rememberHazeState
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Phase
import gg.multiplex.android.TogetherState
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.primitives.ImageResolver
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.MultiplexMiniPlayer
import gg.multiplex.android.ui.primitives.MultiplexTransport
import gg.multiplex.android.ui.screens.ErrorScreen
import gg.multiplex.android.ui.screens.LibraryScreen
import gg.multiplex.android.ui.screens.LightboxOverlay
import gg.multiplex.android.ui.screens.LiveTvScreen
import gg.multiplex.android.ui.screens.LoadingScreen
import gg.multiplex.android.ui.screens.SignInScreen
import gg.multiplex.android.ui.screens.TogetherScreen
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.theme.multiplexGlass
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.CancellationException

enum class Destination(val label: String, val icon: ImageVector, val kind: MediaKind?) {
    Movies("Movies", Icons.Default.Movie, MediaKind.Movies),
    Tv("TV", Icons.Default.Tv, MediaKind.Tv),
    Live("Live", Icons.Default.LiveTv, MediaKind.LiveTv),
    Music("Music", Icons.Default.MusicNote, MediaKind.Music),
    Photos("Photos", Icons.Default.PhotoLibrary, MediaKind.Photos),
    Together("Together", Icons.Default.Groups, null),
}

@Composable
fun MultiplexApp(viewModel: AppViewModel) {
    val phase by viewModel.phase.collectAsStateWithLifecycle()
    Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) {
        when (val p = phase) {
            Phase.Starting -> LoadingScreen("Starting Multiplex")
            is Phase.Connecting -> LoadingScreen(p.message)
            is Phase.SignIn -> SignInScreen(p.step, onStart = viewModel::startLink)
            is Phase.Failed -> ErrorScreen(p.error.message, onRetry = { viewModel.retry(p.retry) }, onSignOut = viewModel::signOut)
            is Phase.Ready -> Shell(viewModel, p.home)
        }
    }
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun Shell(viewModel: AppViewModel, home: Home) {
    var destination by rememberSaveable { mutableStateOf(Destination.Movies) }
    var playerOpen by remember { mutableStateOf(false) }
    val haze = rememberHazeState()
    val notice by viewModel.notice.collectAsStateWithLifecycle()
    val lightbox by viewModel.lightbox.collectAsStateWithLifecycle()
    val together by viewModel.together.collectAsStateWithLifecycle()
    val spacing = Multiplex.spacing
    val images = remember(viewModel) { ImageResolver(viewModel::imageUrl) }

    BackHandler(enabled = destination != Destination.Movies) { destination = Destination.Movies }

    // Starting or joining a room opens its video; the room tab keeps chat and seats one tap away.
    val roomId = (together as? TogetherState.InRoom)?.room?.id
    LaunchedEffect(roomId) {
        if (roomId != null) {
            destination = Destination.Together
            playerOpen = true
        }
    }

    CompositionLocalProvider(LocalImages provides images) {
    Box(Modifier.fillMaxSize()) {
        val content: @Composable (Modifier) -> Unit = { modifier ->
            Box(modifier) {
                when (destination) {
                    Destination.Live -> LiveTvScreen(home.liveTv, onTune = { airing, channel -> viewModel.tune(airing, channel); playerOpen = true })
                    Destination.Together -> TogetherScreen(viewModel, home, onWatch = { playerOpen = true })
                    else -> LibraryScreen(
                        kind = destination.kind ?: MediaKind.Movies,
                        libraries = home.libraries,
                        viewModel = viewModel,
                        onPlay = { playerOpen = true },
                    )
                }
            }
        }

        if (Multiplex.viewport.isExpanded) {
            Row(Modifier.fillMaxSize()) {
                WideNavigationRail(
                    modifier = Modifier.safeDrawingPadding(),
                    header = { MultiplexLogo(size = spacing.gutter, tint = Multiplex.palette.textPrimary) },
                ) {
                    Destination.entries.forEach { d ->
                        WideNavigationRailItem(
                            selected = destination == d,
                            onClick = { destination = d },
                            icon = { Icon(d.icon, contentDescription = null) },
                            label = { Text(d.label) },
                            railExpanded = false,
                        )
                    }
                }
                Box(Modifier.weight(1f).fillMaxSize()) {
                    content(Modifier.fillMaxSize())
                    MiniPlayerSlot(viewModel, onOpen = { playerOpen = true }, Modifier.align(Alignment.BottomCenter).navigationBarsPadding().padding(spacing.half))
                }
            }
        } else {
            Box(Modifier.fillMaxSize()) {
                content(Modifier.fillMaxSize().hazeSource(haze))
                Column(
                    Modifier.align(Alignment.BottomCenter).navigationBarsPadding().padding(horizontal = spacing.half, vertical = spacing.quarter),
                    verticalArrangement = Arrangement.spacedBy(spacing.quarter),
                ) {
                    MiniPlayerSlot(viewModel, onOpen = { playerOpen = true })
                    // Material 3 Expressive floating short navigation bar over Haze glass.
                    ShortNavigationBar(
                        modifier = Modifier.fillMaxWidth().clip(Multiplex.sheetShape).multiplexGlass(haze),
                        containerColor = Color.Transparent,
                        windowInsets = WindowInsets(0),
                        arrangement = ShortNavigationBarDefaults.arrangement,
                    ) {
                        Destination.entries.forEach { d ->
                            ShortNavigationBarItem(
                                selected = destination == d,
                                onClick = { destination = d },
                                icon = { Icon(d.icon, contentDescription = null) },
                                label = { Text(d.label) },
                            )
                        }
                    }
                }
            }
        }

        if (playerOpen) {
            val synced = together is TogetherState.InRoom
            PlayerSlot(viewModel, synced = synced, onClose = {
                playerOpen = false
                // In a room, closing only hides the video so Start watching can bring it back.
                if (!synced) viewModel.stopPlayback()
            })
        }

        lightbox?.let { LightboxOverlay(it, viewModel) }

        notice?.let { message ->
            Snackbar(
                modifier = Modifier.align(Alignment.TopCenter).safeDrawingPadding().padding(spacing.half),
                action = { TextButton(onClick = viewModel::dismissNotice) { Text("Dismiss") } },
            ) { Text(message) }
        }
    }
    }
}

/**
 * Playback status changes several times a second while playing, so it is collected only in these
 * leaf slots; the shell around them does not recompose on every position sample.
 */
@Composable
private fun MiniPlayerSlot(viewModel: AppViewModel, onOpen: () -> Unit, modifier: Modifier = Modifier) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.track == MediaTrack.Audio }?.let {
        MultiplexMiniPlayer(it, { viewModel.setPaused(!it.paused, it.positionMs) }, viewModel.engine::skipNext, onOpen, modifier)
    }
}

@Composable
private fun PlayerSlot(viewModel: AppViewModel, synced: Boolean, onClose: () -> Unit) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.track == MediaTrack.Video }?.let {
        PlayerOverlay(viewModel, it, synced, onClose)
    }
}

/** Full-screen video with the shared transport; predictive back shrinks the surface as you swipe. */
@Composable
private fun PlayerOverlay(viewModel: AppViewModel, status: PlaybackStatus.Active, synced: Boolean, onClose: () -> Unit) {
    var backProgress by remember { mutableFloatStateOf(0f) }
    PredictiveBackHandler { progress ->
        try {
            progress.collect { backProgress = it.progress }
            onClose()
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
            }
            .background(Multiplex.palette.canvas),
    ) {
        viewModel.engine.VideoSurface(Modifier.fillMaxSize())
        MultiplexTransport(
            status = status,
            synced = synced,
            onPlayPause = { viewModel.setPaused(!status.paused, status.positionMs) },
            onSeek = viewModel::seek,
            onClose = onClose,
            modifier = Modifier.align(Alignment.BottomCenter).navigationBarsPadding(),
        )
    }
}
