package gg.multiplex.android.ui

import android.os.SystemClock
import androidx.activity.compose.BackHandler
import androidx.activity.compose.LocalActivity
import androidx.activity.compose.PredictiveBackHandler
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.AccountCircle
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.HighQuality
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Movie
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.PictureInPictureAlt
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Subtitles
import androidx.compose.material.icons.filled.Tv
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LocalMinimumInteractiveComponentSize
import androidx.compose.material3.MaterialTheme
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
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.key
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import dev.chrisbanes.haze.hazeSource
import dev.chrisbanes.haze.rememberHazeState
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.MainActivity
import gg.multiplex.android.Phase
import gg.multiplex.android.TogetherState
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.ui.primitives.ImageResolver
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.MultiplexMiniPlayer
import gg.multiplex.android.ui.primitives.MultiplexSkipFlash
import gg.multiplex.android.ui.primitives.MultiplexTransport
import gg.multiplex.android.ui.screens.DetailsSheet
import gg.multiplex.android.ui.screens.ErrorScreen
import gg.multiplex.android.ui.screens.HomeScreen
import gg.multiplex.android.ui.screens.LibraryScreen
import gg.multiplex.android.ui.screens.LightboxOverlay
import gg.multiplex.android.ui.screens.LiveTvScreen
import gg.multiplex.android.ui.screens.LoadingScreen
import gg.multiplex.android.ui.screens.OfflineLibrary
import gg.multiplex.android.ui.screens.PlaybackErrorBanner
import gg.multiplex.android.ui.screens.ProfileSheet
import gg.multiplex.android.ui.screens.PromptPill
import gg.multiplex.android.ui.screens.QualitySheet
import gg.multiplex.android.ui.screens.RoomChatSheet
import gg.multiplex.android.ui.screens.SearchScreen
import gg.multiplex.android.ui.screens.ServerSheet
import gg.multiplex.android.ui.screens.ShowScreen
import gg.multiplex.android.ui.screens.SignInScreen
import gg.multiplex.android.ui.screens.SpeedSheet
import gg.multiplex.android.ui.screens.SubtitleOverlay
import gg.multiplex.android.ui.screens.ImageSubtitles
import gg.multiplex.android.ui.screens.TogetherScreen
import gg.multiplex.android.ui.screens.TrackSheet
import gg.multiplex.android.ui.screens.qualityLabel
import gg.multiplex.android.ui.screens.speedLabel
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.theme.multiplexGlass
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.core.playback.Skip
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.delay

/**
 * Five top-level tabs, short enough that no label clips on a phone. Live TV and Photos open as
 * full-screen pages from Home, so every media kind stays one tap away.
 */
enum class Destination(val label: String, val icon: ImageVector) {
    Home("Home", Icons.Default.Home),
    Movies("Movies", Icons.Default.Movie),
    Tv("TV", Icons.Default.Tv),
    Music("Music", Icons.Default.MusicNote),
    Together("Rooms", Icons.Default.Groups),
}

/** Full-screen pages layered over the tabs. */
private sealed interface Page {
    data class Show(val show: MediaItem) : Page
    data object LiveTv : Page
    data object Photos : Page
}

@Composable
fun MultiplexApp(viewModel: AppViewModel) {
    val phase by viewModel.phase.collectAsStateWithLifecycle()
    Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) {
        when (val p = phase) {
            Phase.Starting -> LoadingScreen("Starting Multiplex")
            is Phase.Connecting -> LoadingScreen(p.message)
            is Phase.SignIn -> SignInScreen(p.step, onStart = viewModel::startLink)
            is Phase.Failed -> FailedConnection(viewModel, p)
            is Phase.Ready -> key(p.home.scope) {
                val states by viewModel.downloads.collectAsStateWithLifecycle()
                val scoped = remember(states, p.home.scope) { DownloadManager.scoped(states, p.home.scope) }
                CompositionLocalProvider(LocalDownloads provides scoped) { Shell(viewModel, p.home) }
            }
        }
        val notice by viewModel.notice.collectAsStateWithLifecycle()
        if ((LocalActivity.current as? MainActivity)?.inPictureInPicture != true) {
            notice?.let { message ->
                Snackbar(
                    modifier = Modifier.align(Alignment.TopCenter).safeDrawingPadding().padding(Multiplex.spacing.half),
                    action = { TextButton(onClick = viewModel::dismissNotice) { Text("Dismiss") } },
                ) { Text(message) }
            }
        }
    }
}

/** The shell and all of its sheets see exactly one profile and server. */
internal val LocalDownloads = compositionLocalOf<Map<String, DownloadState>> { emptyMap() }

@Composable
private fun FailedConnection(viewModel: AppViewModel, failure: Phase.Failed) {
    val states by viewModel.downloads.collectAsStateWithLifecycle()
    val copies = remember(states, failure) { failure.offlineProfile?.let { DownloadManager.completed(states, it) }.orEmpty() }
    var browsing by rememberSaveable(failure.offlineProfile) { mutableStateOf(false) }
    if (!browsing || copies.isEmpty()) {
        ErrorScreen(
            failure.error.message,
            onRetry = { viewModel.retry(failure.retry) },
            onSignOut = viewModel::signOut,
            onOffline = if (copies.isEmpty()) null else ({ browsing = true }),
        )
        return
    }
    val back = { viewModel.stopPlayback(); browsing = false }
    BackHandler(onBack = back)
    OfflineLibrary(viewModel, copies, back) {
        MiniPlayerSlot(viewModel, onOpen = viewModel::stopPlayback)
    }
    PlayerSlot(viewModel, serverName = "", synced = false, onClose = viewModel::stopPlayback)
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun Shell(viewModel: AppViewModel, home: Home) {
    var destination by rememberSaveable { mutableStateOf(Destination.Home) }
    var playerOpen by remember { mutableStateOf(false) }
    var page by remember { mutableStateOf<Page?>(null) }
    var details by remember { mutableStateOf<MediaItem?>(null) }
    var searching by rememberSaveable { mutableStateOf(false) }
    var serversOpen by remember { mutableStateOf(false) }
    var profilesOpen by remember { mutableStateOf(false) }
    var topChromePx by remember { mutableIntStateOf(0) }
    var bottomChromePx by remember { mutableIntStateOf(0) }
    val haze = rememberHazeState()
    val lightbox by viewModel.lightbox.collectAsStateWithLifecycle()
    val together by viewModel.together.collectAsStateWithLifecycle()
    val spacing = Multiplex.spacing
    val density = LocalDensity.current
    val images = remember(viewModel) { ImageResolver(viewModel::imageUrl) }
    val openItem: (MediaItem) -> Unit = { item -> if (item.type == "show") page = Page.Show(item) else details = item }
    val openPlayer: () -> Unit = { playerOpen = true }

    BackHandler(enabled = destination != Destination.Home) { destination = Destination.Home }

    // Starting or joining a room opens its video; the room tab keeps chat and seats one tap away.
    val roomId = (together as? TogetherState.InRoom)?.room?.id
    LaunchedEffect(roomId) {
        if (roomId != null) {
            page = null
            details = null
            searching = false
            destination = Destination.Together
            playerOpen = true
        }
    }

    // Measured floating chrome, so scrolling content clears it exactly on every device and font scale.
    val chrome = with(density) { PaddingValues(top = topChromePx.toDp() + spacing.quarter, bottom = bottomChromePx.toDp()) }

    CompositionLocalProvider(LocalImages provides images) {
    Box(Modifier.fillMaxSize()) {
        val content: @Composable (Modifier) -> Unit = { modifier ->
            Box(modifier) {
                CompositionLocalProvider(LocalChromePadding provides chrome) {
                    val library: @Composable (MediaKind) -> Unit = { kind ->
                        LibraryScreen(kind, home.libraries, home.continueWatching, viewModel, onPlay = openPlayer, onOpen = openItem)
                    }
                    when (destination) {
                        Destination.Home -> HomeScreen(
                            home,
                            viewModel,
                            onPlay = openPlayer,
                            onOpen = openItem,
                            onLiveTv = { page = Page.LiveTv },
                            onPhotos = { page = Page.Photos },
                            onOpenKind = { kind ->
                                when (kind) {
                                    MediaKind.Movies -> destination = Destination.Movies
                                    MediaKind.Tv -> destination = Destination.Tv
                                    MediaKind.Music -> destination = Destination.Music
                                    MediaKind.LiveTv -> page = Page.LiveTv
                                    MediaKind.Photos -> page = Page.Photos
                                }
                            },
                        )
                        Destination.Movies -> library(MediaKind.Movies)
                        Destination.Tv -> library(MediaKind.Tv)
                        Destination.Music -> library(MediaKind.Music)
                        Destination.Together -> TogetherScreen(viewModel, home, onWatch = openPlayer)
                    }
                }
                TopChrome(
                    home = home,
                    solid = !Multiplex.viewport.isExpanded && destination == Destination.Home,
                    onServers = { serversOpen = true },
                    onSearch = { searching = true },
                    onProfiles = { profilesOpen = true },
                    modifier = Modifier.align(Alignment.TopCenter).onSizeChanged { topChromePx = it.height },
                )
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
                    Box(Modifier.align(Alignment.BottomCenter).onSizeChanged { bottomChromePx = it.height }.navigationBarsPadding().padding(spacing.half)) {
                        MiniPlayerSlot(viewModel, onOpen = openPlayer)
                    }
                }
            }
        } else {
            Box(Modifier.fillMaxSize()) {
                content(Modifier.fillMaxSize().hazeSource(haze))
                Column(
                    Modifier
                        .align(Alignment.BottomCenter)
                        .fillMaxWidth()
                        .onSizeChanged { bottomChromePx = it.height },
                    verticalArrangement = Arrangement.spacedBy(spacing.quarter),
                ) {
                    Box(Modifier.padding(horizontal = spacing.half)) {
                        MiniPlayerSlot(viewModel, onOpen = openPlayer)
                    }
                    // Grounded full-width edge-to-edge Material 3 navigation bar: zero bottom gap or poster bleed.
                    HorizontalDivider(color = Multiplex.palette.surface3)
                    NavigationBar(
                        modifier = Modifier.fillMaxWidth(),
                        containerColor = Multiplex.palette.surface1,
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
                                icon = { Icon(d.icon, contentDescription = null) },
                                label = { Text(d.label, maxLines = 1, softWrap = false) },
                                colors = navColors,
                            )
                        }
                    }
                }
            }
        }

        when (val p = page) {
            is Page.Show -> ShowScreen(p.show, viewModel, onBack = { page = null }, onPlay = openPlayer)
            Page.LiveTv -> FullPage(onBack = { page = null }) {
                LiveTvScreen(home.liveTv, onTune = { airing, channel -> viewModel.tune(airing, channel); playerOpen = true })
            }
            Page.Photos -> FullPage(onBack = { page = null }) {
                LibraryScreen(MediaKind.Photos, home.libraries, home.continueWatching, viewModel, onPlay = openPlayer, onOpen = openItem)
            }
            null -> Unit
        }

        if (searching) {
            SearchScreen(viewModel, onClose = { searching = false }, onOpen = openItem)
        }

        if (playerOpen) {
            val synced = together is TogetherState.InRoom
            PlayerSlot(viewModel, serverName = home.server.name, synced = synced, onClose = {
                playerOpen = false
                // In a room, closing only hides the video so Start watching can bring it back.
                if (!synced) viewModel.stopPlayback()
            })
        }

        lightbox?.let { LightboxOverlay(it, viewModel) }

        details?.let { item ->
            DetailsSheet(
                item,
                viewModel,
                onDismiss = { details = null },
                onPlay = {
                    details = null
                    playerOpen = true
                },
                onOpenShow = {
                    details = null
                    page = Page.Show(it)
                },
            )
        }

        if (serversOpen) {
            ServerSheet(
                home,
                onPick = {
                    serversOpen = false
                    page = null
                    details = null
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

        if (profilesOpen) {
            ProfileSheet(
                home,
                viewModel,
                onSignOut = {
                    profilesOpen = false
                    viewModel.signOut()
                },
                onDismiss = { profilesOpen = false },
            )
        }
    }
    }
}

/**
 * A full-screen page over the tabs (Live TV guide, Photos) with its own back button; its content
 * clears the status bar, the back button and the system navigation bar.
 */
@Composable
private fun FullPage(onBack: () -> Unit, content: @Composable () -> Unit) {
    BackHandler(onBack = onBack)
    val spacing = Multiplex.spacing
    val top = WindowInsets.statusBars.asPaddingValues().calculateTopPadding() + LocalMinimumInteractiveComponentSize.current + spacing.half
    val bottom = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + spacing.gutter
    Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) {
        CompositionLocalProvider(LocalChromePadding provides PaddingValues(top = top, bottom = bottom)) { content() }
        FilledTonalIconButton(onClick = onBack, modifier = Modifier.statusBarsPadding().padding(spacing.half)) {
            Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back")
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
private fun PlayerSlot(viewModel: AppViewModel, serverName: String, synced: Boolean, onClose: () -> Unit) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.track == MediaTrack.Video }?.let {
        PlayerOverlay(viewModel, it, serverName, synced, onClose)
    }
}

/** Clean wordmark + quiet icon actions on Home; floating server pill + icons over hero tabs. */
@Composable
private fun TopChrome(
    home: Home,
    solid: Boolean,
    onServers: () -> Unit,
    onSearch: () -> Unit,
    onProfiles: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val spacing = Multiplex.spacing
    val barModifier = modifier
        .fillMaxWidth()
        .then(if (solid) Modifier.background(Multiplex.palette.canvas.copy(alpha = 0.96f)) else Modifier)
        .statusBarsPadding()
        .padding(horizontal = spacing.gutter, vertical = spacing.quarter)

    Row(
        barModifier,
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (solid) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(spacing.half),
            ) {
                MultiplexLogo(size = spacing.gutter + spacing.quarter, tint = Multiplex.palette.textPrimary)
                Text(
                    "Multiplex",
                    style = MaterialTheme.typography.titleLarge,
                    color = Multiplex.palette.textPrimary,
                )
            }
        } else {
            FilledTonalButton(onClick = onServers) {
                Icon(Icons.Default.Dns, null)
                Text(home.server.name, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
        Row(
            horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            if (solid) {
                IconButton(onClick = onSearch) {
                    Icon(Icons.Default.Search, "Search", tint = Multiplex.palette.textPrimary)
                }
                IconButton(onClick = onServers) {
                    Icon(Icons.Default.Dns, "Servers (${home.server.name})", tint = Multiplex.palette.textPrimary)
                }
            } else {
                FilledTonalIconButton(onClick = onSearch) { Icon(Icons.Default.Search, "Search") }
            }
            IconButton(onClick = onProfiles) {
                val thumb = home.session.user.thumb
                if (thumb != null) {
                    AsyncImage(
                        model = thumb,
                        contentDescription = "Profiles (${home.session.user.title})",
                        contentScale = ContentScale.Crop,
                        modifier = Modifier.size(spacing.gutter + spacing.half).clip(CircleShape),
                    )
                } else {
                    Icon(
                        Icons.Default.AccountCircle,
                        "Profiles (${home.session.user.title})",
                        tint = Multiplex.palette.textPrimary,
                    )
                }
            }
        }
    }
}

private enum class PlayerSheet { Tracks, Speed, Quality, Room }
private const val CHROME_IDLE_MS = 4_000L

/** A double-tap skip to confirm on screen; [serial] restarts the confirmation on repeated taps. */
private data class SkipFlash(val skip: Skip, val serial: Int)

/**
 * Full-screen video with the shared transport; predictive back shrinks the surface as you swipe.
 * Adds on-screen subtitles, Skip Intro / Credits and Up Next prompts from Plex markers, an audio
 * and subtitle picker, a quality picker wired to the PMS transcoder, a speed picker that is
 * hidden in Watch Together (SyncPlay owns the rate), and error recovery.
 */
@Composable
private fun PlayerOverlay(viewModel: AppViewModel, status: PlaybackStatus.Active, serverName: String, synced: Boolean, onClose: () -> Unit) {
    var backProgress by remember { mutableFloatStateOf(0f) }
    var sheet by remember { mutableStateOf<PlayerSheet?>(null) }
    val details by viewModel.playing.collectAsStateWithLifecycle()
    val video by viewModel.videoPlayback.collectAsStateWithLifecycle()
    val rawTracks by viewModel.engine.tracks.collectAsStateWithLifecycle()
    val cues by viewModel.engine.cues.collectAsStateWithLifecycle()
    val quality by viewModel.quality.collectAsStateWithLifecycle()
    val playing = details?.takeIf { it.item.ratingKey == status.nowPlaying.ratingKey }
    val transport = video?.takeIf { it.item.ratingKey == status.nowPlaying.ratingKey }?.transport
    val tracks = remember(rawTracks, playing?.item, transport) { TrackMenu.of(playing?.item?.firstPart, rawTracks, transport) }
    val videoAspectRatio by viewModel.engine.videoAspectRatio.collectAsStateWithLifecycle()
    val canPickQuality = !status.nowPlaying.live && !status.nowPlaying.local
    val activity = LocalActivity.current as? MainActivity
    val pip = activity?.inPictureInPicture == true
    val running = !status.paused && !status.buffering && status.error == null
    var chrome by remember(status.nowPlaying) { mutableStateOf(true) }
    var scrubbing by remember(status.nowPlaying) { mutableStateOf(false) }
    val pinned = !running || scrubbing || sheet != null
    DisposableEffect(activity) {
        activity?.fullscreen(true)
        onDispose {
            activity?.updatePip(false)
            activity?.fullscreen(false)
        }
    }
    LaunchedEffect(activity, running) { activity?.updatePip(running) }
    LaunchedEffect(pip) {
        sheet = null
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
    // In a room everyone plays the room's item; personal Up Next would desync the group.
    val prompt = playing?.let { PlayerPrompt.at(it.item, status.positionMs, status.durationMs, it.next.takeUnless { synced }) } ?: PlayerPrompt.None
    val spacing = Multiplex.spacing
    val canSkip = status.durationMs != null && !status.nowPlaying.live
    // The gesture handler outlives recompositions, so it reads the newest playhead through this.
    val latest by rememberUpdatedState(status)
    var flash by remember(status.nowPlaying) { mutableStateOf<SkipFlash?>(null) }
    LaunchedEffect(flash) {
        if (flash != null) {
            delay(MultiplexTokens.Primitive.ReactionDurationMs.toLong())
            flash = null
        }
    }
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
        ImageSubtitles(cues, videoAspectRatio, Modifier.matchParentSize())
        if (!pip) Box(Modifier.matchParentSize().pointerInput(pinned, canSkip) {
            detectTapGestures(
                onTap = { if (!pinned) chrome = !chrome },
                // Double tap the left half to skip back, the right half to skip forward.
                onDoubleTap = if (!canSkip) null else { offset ->
                    val skip = Skip.forTap(offset.x, size.width.toFloat())
                    latest.skipTarget(skip, SystemClock.elapsedRealtime())?.let { target ->
                        viewModel.seek(target)
                        flash = SkipFlash(skip, (flash?.serial ?: 0) + 1)
                    }
                },
            )
        })
        if (!pip) flash?.let {
            MultiplexSkipFlash(
                it.skip,
                Modifier.align(if (it.skip == Skip.Forward) Alignment.CenterEnd else Alignment.CenterStart).padding(horizontal = spacing.gutter),
            )
        }
        if (!pip) status.error?.let { message ->
            PlaybackErrorBanner(
                message,
                canLowerQuality = canPickQuality && quality.lower() != null,
                onRetry = viewModel::retryPlayback,
                onLowerQuality = viewModel::lowerQuality,
                modifier = Modifier.align(Alignment.Center).safeDrawingPadding(),
            )
        }
        Column(Modifier.align(Alignment.BottomCenter).navigationBarsPadding(), horizontalAlignment = Alignment.End) {
            SubtitleOverlay(cues, Modifier.align(Alignment.CenterHorizontally).padding(bottom = spacing.half))
            if (pip || (!chrome && !pinned)) return@Column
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
                onScrubbing = { scrubbing = it },
            ) {
                if (activity?.supportsPip == true) {
                    IconButton(onClick = { activity.enterPip(running) }) {
                        Icon(Icons.Default.PictureInPictureAlt, "Picture-in-picture", tint = Multiplex.palette.textPrimary)
                    }
                }
                if (tracks.hasChoices) {
                    IconButton(onClick = { sheet = PlayerSheet.Tracks }) { Icon(Icons.Default.Subtitles, "Audio and subtitles", tint = Multiplex.palette.textPrimary) }
                }
                if (canPickQuality) {
                    IconButton(onClick = { sheet = PlayerSheet.Quality }) {
                        Icon(Icons.Default.HighQuality, "Quality: ${qualityLabel(quality)}", tint = Multiplex.palette.textPrimary)
                    }
                }
                if (!synced && !status.nowPlaying.live) {
                    TextButton(onClick = { sheet = PlayerSheet.Speed }) {
                        Icon(Icons.Default.Speed, null)
                        Text(speedLabel(status.rate.toDouble()), maxLines = 1, softWrap = false)
                    }
                }
                if (synced) {
                    IconButton(onClick = { sheet = PlayerSheet.Room }) {
                        Icon(Icons.Default.Groups, "Room chat and reactions", tint = Multiplex.palette.textPrimary)
                    }
                }
            }
        }
    }
    if (pip) return
    when (sheet) {
        PlayerSheet.Room -> if (synced) RoomChatSheet(viewModel, onDismiss = { sheet = null })
        PlayerSheet.Tracks -> TrackSheet(tracks, onSelect = viewModel::selectTrack, onSubtitlesOff = viewModel::disableSubtitles, onDismiss = { sheet = null })
        PlayerSheet.Speed -> if (!synced) SpeedSheet(status.rate, onPick = viewModel::setSpeed, onDismiss = { sheet = null })
        PlayerSheet.Quality -> QualitySheet(quality, serverName, onPick = viewModel::setQuality, onDismiss = { sheet = null })
        null -> Unit
    }
}
