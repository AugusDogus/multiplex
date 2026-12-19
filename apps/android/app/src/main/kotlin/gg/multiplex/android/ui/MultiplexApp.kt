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
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.NavigationBarItemDefaults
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
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Subtitles
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.IconButton
import androidx.compose.ui.text.style.TextOverflow
import gg.multiplex.android.playback.TrackLabels
import gg.multiplex.android.ui.screens.DetailsSheet
import gg.multiplex.android.ui.screens.PromptPill
import gg.multiplex.android.ui.screens.SearchScreen
import gg.multiplex.android.ui.screens.ServerSheet
import gg.multiplex.android.ui.screens.ShowScreen
import gg.multiplex.android.ui.screens.SpeedSheet
import gg.multiplex.android.ui.screens.TrackSheet
import gg.multiplex.android.ui.screens.speedLabel
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.playback.PlayerPrompt

enum class Destination(val label: String, val icon: ImageVector, val kind: MediaKind?) {
    Movies("Movies", Icons.Default.Movie, MediaKind.Movies),
    Tv("TV", Icons.Default.Tv, MediaKind.Tv),
    Live("Live", Icons.Default.LiveTv, MediaKind.LiveTv),
    Music("Music", Icons.Default.MusicNote, MediaKind.Music),
    Photos("Photos", Icons.Default.PhotoLibrary, MediaKind.Photos),
    Together("Rooms", Icons.Default.Groups, null),
}

/** Full-screen browsing layered over the tabs: a show's seasons, or any other item's details sheet. */
private sealed interface Browse {
    data class Show(val show: MediaItem) : Browse
    data class Details(val item: MediaItem) : Browse

    companion object {
        fun of(item: MediaItem): Browse = if (item.type == "show") Show(item) else Details(item)
    }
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
    var browse by remember { mutableStateOf<Browse?>(null) }
    var searching by rememberSaveable { mutableStateOf(false) }
    var serversOpen by remember { mutableStateOf(false) }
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
            browse = null
            searching = false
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
                        continueWatching = home.continueWatching,
                        viewModel = viewModel,
                        onPlay = { playerOpen = true },
                        onOpen = { browse = Browse.of(it) },
                    )
                }
                if (destination.kind != null && destination != Destination.Live) {
                    TopChrome(
                        serverName = home.server.name,
                        onServers = { serversOpen = true },
                        onSearch = { searching = true },
                        modifier = Modifier.align(Alignment.TopEnd).statusBarsPadding().padding(spacing.half),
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
                    // Floating monochrome navigation bar over Haze glass with all 6 destinations visible.
                    NavigationBar(
                        modifier = Modifier.fillMaxWidth().clip(Multiplex.sheetShape).multiplexGlass(haze),
                        containerColor = Color.Transparent,
                        windowInsets = WindowInsets(0),
                    ) {
                        val navColors = NavigationBarItemDefaults.colors(
                            selectedIconColor = Multiplex.palette.textPrimary,
                            selectedTextColor = Multiplex.palette.textPrimary,
                            indicatorColor = Multiplex.palette.surface3,
                            unselectedIconColor = Multiplex.palette.textSecondary,
                            unselectedTextColor = Multiplex.palette.textSecondary,
                        )
                        Destination.entries.forEach { d ->
                            NavigationBarItem(
                                selected = destination == d,
                                onClick = { destination = d },
                                icon = { Icon(d.icon, contentDescription = d.label) },
                                label = { Text(d.label, maxLines = 1, softWrap = false, overflow = TextOverflow.Clip) },
                                colors = navColors,
                            )
                        }
                    }
                }
            }
        }

        (browse as? Browse.Show)?.let { b ->
            ShowScreen(b.show, viewModel, onBack = { browse = null }, onPlay = { playerOpen = true })
        }

        if (searching) {
            SearchScreen(viewModel, onClose = { searching = false }, onOpen = { browse = Browse.of(it) })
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

        (browse as? Browse.Details)?.let { b ->
            DetailsSheet(
                b.item,
                viewModel,
                onDismiss = { browse = null },
                onPlay = {
                    browse = null
                    playerOpen = true
                },
                onOpenShow = { browse = Browse.Show(it) },
            )
        }

        if (serversOpen) {
            ServerSheet(
                home,
                onPick = {
                    serversOpen = false
                    browse = null
                    playerOpen = false
                    viewModel.switchServer(it)
                },
                onSignOut = {
                    serversOpen = false
                    viewModel.signOut()
                },
                onDismiss = { serversOpen = false },
            )
        }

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

/** Server switcher and search, floating over library screens. */
@Composable
private fun TopChrome(serverName: String, onServers: () -> Unit, onSearch: () -> Unit, modifier: Modifier = Modifier) {
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter), verticalAlignment = Alignment.CenterVertically) {
        FilledTonalButton(onClick = onServers) {
            Icon(Icons.Default.Dns, null)
            Text(serverName, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        FilledTonalIconButton(onClick = onSearch) { Icon(Icons.Default.Search, "Search") }
    }
}

private enum class PlayerSheet { Tracks, Speed }

/**
 * Full-screen video with the shared transport; predictive back shrinks the surface as you swipe.
 * Adds Skip Intro / Credits and Up Next prompts from Plex markers, an audio and subtitle picker,
 * and a speed picker that is hidden in Watch Together, where SyncPlay owns the rate.
 */
@Composable
private fun PlayerOverlay(viewModel: AppViewModel, status: PlaybackStatus.Active, synced: Boolean, onClose: () -> Unit) {
    var backProgress by remember { mutableFloatStateOf(0f) }
    var sheet by remember { mutableStateOf<PlayerSheet?>(null) }
    val details by viewModel.playing.collectAsStateWithLifecycle()
    val rawTracks by viewModel.engine.tracks.collectAsStateWithLifecycle()
    val playing = details?.takeIf { it.item.ratingKey == status.nowPlaying.ratingKey }
    val tracks = TrackLabels.withPlex(rawTracks, playing?.item?.firstPart)
    // In a room everyone plays the room's item; personal Up Next would desync the group.
    val prompt = playing?.let { PlayerPrompt.at(it.item, status.positionMs, status.durationMs, it.next.takeUnless { synced }) } ?: PlayerPrompt.None
    val spacing = Multiplex.spacing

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
        Column(Modifier.align(Alignment.BottomCenter).navigationBarsPadding(), horizontalAlignment = Alignment.End) {
            PromptPill(
                prompt,
                onSkipTo = viewModel::seek,
                onPlayNext = { viewModel.open(it) },
                modifier = Modifier.padding(horizontal = spacing.gutter),
            )
            MultiplexTransport(
                status = status,
                synced = synced,
                onPlayPause = { viewModel.setPaused(!status.paused, status.positionMs) },
                onSeek = viewModel::seek,
                onClose = onClose,
            ) {
                if (tracks.audio.size > 1 || tracks.subtitles.isNotEmpty()) {
                    IconButton(onClick = { sheet = PlayerSheet.Tracks }) { Icon(Icons.Default.Subtitles, "Audio and subtitles", tint = Multiplex.palette.textPrimary) }
                }
                if (!synced && !status.nowPlaying.live) {
                    TextButton(onClick = { sheet = PlayerSheet.Speed }) {
                        Icon(Icons.Default.Speed, null)
                        Text(speedLabel(status.rate.toDouble()))
                    }
                }
            }
        }
    }
    when (sheet) {
        PlayerSheet.Tracks -> TrackSheet(tracks, onSelect = viewModel::selectTrack, onSubtitlesOff = viewModel::disableSubtitles, onDismiss = { sheet = null })
        PlayerSheet.Speed -> if (!synced) SpeedSheet(status.rate, onPick = viewModel::setSpeed, onDismiss = { sheet = null })
        null -> Unit
    }
}
