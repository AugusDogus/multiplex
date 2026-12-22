package gg.multiplex.android.ui

import android.os.SystemClock
import androidx.activity.compose.BackHandler
import androidx.activity.compose.LocalActivity
import androidx.activity.compose.PredictiveBackHandler
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.displayCutoutPadding
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Dns
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.HighQuality
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.Person
import androidx.compose.material.icons.filled.PictureInPictureAlt
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Subtitles
import androidx.compose.material.icons.filled.VideoLibrary
import androidx.compose.material.icons.outlined.Home
import androidx.compose.material.icons.outlined.VideoLibrary
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.WideNavigationRail
import androidx.compose.material3.WideNavigationRailItem
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import dev.chrisbanes.haze.hazeSource
import dev.chrisbanes.haze.rememberHazeState
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.MainActivity
import gg.multiplex.android.Phase
import gg.multiplex.android.RoomEntry
import gg.multiplex.android.SyncStatus
import gg.multiplex.android.TogetherState
import gg.multiplex.android.WatchTogether
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.ui.primitives.ImageResolver
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.LocalNotice
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.MultiplexMiniPlayer
import gg.multiplex.android.ui.primitives.MultiplexNotice
import gg.multiplex.android.ui.primitives.MultiplexPlayerHeader
import gg.multiplex.android.ui.primitives.MultiplexSkipFlash
import gg.multiplex.android.ui.primitives.MultiplexTransport
import gg.multiplex.android.ui.primitives.Notice
import gg.multiplex.android.ui.primitives.NoticeTimeout
import gg.multiplex.android.ui.primitives.heroHeight
import gg.multiplex.android.ui.screens.AccountSheet
import gg.multiplex.android.ui.screens.DetailsSheet
import gg.multiplex.android.ui.screens.ErrorScreen
import gg.multiplex.android.ui.screens.HomeScreen
import gg.multiplex.android.ui.screens.ImageSubtitles
import gg.multiplex.android.ui.screens.LibrariesScreen
import gg.multiplex.android.ui.screens.LibraryTab
import gg.multiplex.android.ui.screens.LibraryTabs
import gg.multiplex.android.ui.screens.LightboxOverlay
import gg.multiplex.android.ui.screens.LoadingScreen
import gg.multiplex.android.ui.screens.OfflineLibrary
import gg.multiplex.android.ui.screens.PlaybackErrorBanner
import gg.multiplex.android.ui.screens.ProfileSheet
import gg.multiplex.android.ui.screens.PromptPill
import gg.multiplex.android.ui.screens.QualitySheet
import gg.multiplex.android.ui.screens.RoomSheet
import gg.multiplex.android.ui.screens.SearchScreen
import gg.multiplex.android.ui.screens.ServerSheet
import gg.multiplex.android.ui.screens.ShowScreen
import gg.multiplex.android.ui.screens.SignInScreen
import gg.multiplex.android.ui.screens.SpeedSheet
import gg.multiplex.android.ui.screens.StartRoomSheet
import gg.multiplex.android.ui.screens.SubtitleOverlay
import gg.multiplex.android.ui.screens.TrackSheet
import gg.multiplex.android.ui.screens.featuredItem
import gg.multiplex.android.ui.screens.hasDownloads
import gg.multiplex.android.ui.screens.qualityLabel
import gg.multiplex.android.ui.screens.roomSyncStatus
import gg.multiplex.android.ui.screens.speedLabel
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.ui.theme.MultiplexDarkTheme
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Section
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.core.playback.Skip
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.delay

/**
 * Two top-level destinations: Home (with Watch Together rooms surfaced at the top when active)
 * and every library (Movies, TV, Music, Live TV, Photos, Downloads) behind one tab strip.
 * Inactive items use outlined glyphs so the filled active glyph reads at a glance.
 */
enum class Destination(val label: String, val icon: ImageVector, val selectedIcon: ImageVector) {
    Home("Home", Icons.Outlined.Home, Icons.Filled.Home),
    Library("Library", Icons.Outlined.VideoLibrary, Icons.Filled.VideoLibrary),
}

/** Full-screen pages layered over the tabs. */
private sealed interface Page {
    data class Show(val show: MediaItem) : Page
}

/** What the bottom chrome on screen covers, in px and with system insets, so a notice floats right above it. */
private class BottomChrome {
    /** The navigation bar and mini-player. */
    var shellPx by mutableIntStateOf(0)

    /** The player's controls; null while no video is on screen. */
    var playerPx by mutableStateOf<Int?>(null)
}

private val LocalBottomChrome = staticCompositionLocalOf { BottomChrome() }

@Composable
fun MultiplexApp(viewModel: AppViewModel) {
    val message by viewModel.notice.collectAsStateWithLifecycle()
    val notice = remember(message) { message?.let { Notice(it, viewModel::dismissNotice) } }
    val chrome = remember { BottomChrome() }
    CompositionLocalProvider(LocalNotice provides notice, LocalBottomChrome provides chrome) {
        Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) {
            Screens(viewModel)
            // Picture-in-picture has no room for a notice; it waits, unread, for the full app.
            if (notice != null && (LocalActivity.current as? MainActivity)?.inPictureInPicture != true) {
                val system = WindowInsets.ime.union(WindowInsets.navigationBars).asPaddingValues().calculateBottomPadding()
                val covered = with(LocalDensity.current) { (chrome.playerPx ?: chrome.shellPx).toDp() }
                NoticeTimeout(notice)
                MultiplexNotice(
                    notice,
                    Modifier
                        .align(Alignment.BottomCenter)
                        .displayCutoutPadding()
                        .padding(start = Multiplex.spacing.half, end = Multiplex.spacing.half, bottom = maxOf(system, covered) + Multiplex.spacing.half),
                )
            }
        }
    }
}

@Composable
private fun Screens(viewModel: AppViewModel) {
    val phase by viewModel.phase.collectAsStateWithLifecycle()
    when (val p = phase) {
        Phase.Starting -> LoadingScreen("Starting Multiplex")
        is Phase.Connecting -> LoadingScreen(p.message)
        is Phase.SignIn -> SignInScreen(p.step, onStart = viewModel::startLink, onCancel = viewModel::cancelLink)
        is Phase.Failed -> FailedConnection(viewModel, p)
        is Phase.Ready -> key(p.home.scope) {
            val states by viewModel.downloads.collectAsStateWithLifecycle()
            val scoped = remember(states, p.home.scope) { DownloadManager.scoped(states, p.home.scope) }
            CompositionLocalProvider(LocalDownloads provides scoped) { Shell(viewModel, p.home) }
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
    PlayerSlot(viewModel, serverName = "", together = null, onClose = { viewModel.stopPlayback() })
}

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun Shell(viewModel: AppViewModel, home: Home) {
    var destination by rememberSaveable { mutableStateOf(Destination.Home) }
    var libraryTabId by rememberSaveable { mutableStateOf<String?>(null) }
    // Saved, so a recreated activity comes back to the same place instead of re-entering its room.
    var playerOpen by rememberSaveable { mutableStateOf(false) }
    var roomSheetOpen by rememberSaveable { mutableStateOf(false) }
    var lastAutoOpenedRoomId by rememberSaveable { mutableStateOf<String?>(null) }
    var page by remember { mutableStateOf<Page?>(null) }
    var details by remember { mutableStateOf<MediaItem?>(null) }
    var searching by rememberSaveable { mutableStateOf(false) }
    var serversOpen by remember { mutableStateOf(false) }
    var profilesOpen by remember { mutableStateOf(false) }
    var accountOpen by remember { mutableStateOf(false) }
    var topChromePx by remember { mutableIntStateOf(0) }
    val bottomChrome = LocalBottomChrome.current
    DisposableEffect(bottomChrome) { onDispose { bottomChrome.shellPx = 0 } }
    val haze = rememberHazeState()
    val lightbox by viewModel.lightbox.collectAsStateWithLifecycle()
    val friendPicker by viewModel.friendPicker.collectAsStateWithLifecycle()
    val together by viewModel.together.collectAsStateWithLifecycle()
    val spacing = Multiplex.spacing
    val density = LocalDensity.current
    val images = remember(viewModel) { ImageResolver(viewModel::imageUrl) }
    val openItem: (MediaItem) -> Unit = { item -> if (item.type == "show") page = Page.Show(item) else details = item }
    val openPlayer: () -> Unit = { playerOpen = true }
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val pinSources = pins.sources
    val libraryTabs = LibraryTab.available(home, pinSources, hasDownloads())
    val pinnedOnServer = remember(home, pinSources) {
        LibraryTab.pinnedLibraries(home.libraries.filter { it.items.isNotEmpty() }, home.server.machineIdentifier, pinSources)
    }
    // A remembered tab the current server cannot fill falls back to its first library.
    val currentTab = libraryTabs.firstOrNull { it.id == libraryTabId } ?: libraryTabs.firstOrNull()
    val openLibrary: (LibraryTab) -> Unit = { tab ->
        libraryTabId = tab.id
        destination = Destination.Library
    }
    val openSection: (Section) -> Unit = { section -> libraryTabs.firstOrNull { it is LibraryTab.Section && it.section.key == section.key }?.let(openLibrary) }
    val compact = !Multiplex.viewport.isExpanded
    val closeSearch = {
        viewModel.clearSearch()
        searching = false
    }

    // Home's scroll lives here so the top bar can frost once the hero scrolls away, and so the
    // position survives switching tabs and opening search.
    val homeList = rememberLazyListState()
    val hasHero = remember(home) { featuredItem(home) != null }
    val heroThresholdPx = with(density) { heroHeight().toPx() } * HERO_FROST_FRACTION
    val pastHero by remember(hasHero, heroThresholdPx) {
        derivedStateOf { !hasHero || homeList.firstVisibleItemIndex > 0 || homeList.firstVisibleItemScrollOffset > heroThresholdPx }
    }
    val topGlass by animateFloatAsState(if (destination != Destination.Home || pastHero) 1f else 0f, Multiplex.liftSpec(), label = "topGlass")

    BackHandler(enabled = destination != Destination.Home) { destination = Destination.Home }

    // Joining a room, from a card or a link, plays its video; a room you start, or one whose video is
    // unavailable, opens its lobby. Home waits underneath, with the room's card in view to come back to.
    val activeRoom = together as? TogetherState.InRoom
    val roomId = activeRoom?.room?.id
    LaunchedEffect(roomId) {
        if (roomId == null) {
            lastAutoOpenedRoomId = null
            roomSheetOpen = false
            return@LaunchedEffect
        }
        val entry = WatchTogether.entry(activeRoom, lastAutoOpenedRoomId) ?: return@LaunchedEffect
        lastAutoOpenedRoomId = roomId
        page = null
        details = null
        closeSearch()
        destination = Destination.Home
        playerOpen = entry == RoomEntry.Player
        roomSheetOpen = entry == RoomEntry.Lobby
        homeList.scrollToItem(0)
    }

    // Measured floating chrome, so scrolling content clears it exactly on every device and font scale.
    val chrome = with(density) { PaddingValues(top = topChromePx.toDp() + spacing.quarter, bottom = bottomChrome.shellPx.toDp()) }

    CompositionLocalProvider(LocalImages provides images) {
    Box(Modifier.fillMaxSize()) {
        val screen: @Composable () -> Unit = {
            CompositionLocalProvider(LocalChromePadding provides chrome) {
                when (destination) {
                    Destination.Home -> HomeScreen(
                        home,
                        viewModel,
                        onPlay = openPlayer,
                        onOpen = openItem,
                        onLiveTv = { openLibrary(LibraryTab.LiveTv) },
                        onPhotos = { libraryTabs.firstOrNull { it is LibraryTab.Section && it.kind == MediaKind.Photos }?.let(openLibrary) },
                        onOpenLibrary = openSection,
                        onOpenRoom = { roomSheetOpen = true },
                        pinned = pinnedOnServer,
                        listState = homeList,
                    )
                    Destination.Library -> LibrariesScreen(
                        currentTab,
                        home,
                        viewModel,
                        onPlay = openPlayer,
                        onOpen = openItem,
                        onTune = { airing, channel -> viewModel.tune(airing, channel); playerOpen = true },
                    )
                }
            }
        }
        val libraryStrip: @Composable () -> Unit = {
            if (destination == Destination.Library && libraryTabs.size > 1) {
                LibraryTabs(libraryTabs, currentTab, onSelect = { libraryTabId = it.id })
            }
        }

        if (!compact) {
            Row(Modifier.fillMaxSize()) {
                WideNavigationRail(
                    modifier = Modifier.safeDrawingPadding(),
                    header = { MultiplexLogo(size = spacing.gutter, tint = Multiplex.palette.textPrimary) },
                ) {
                    Destination.entries.forEach { d ->
                        WideNavigationRailItem(
                            selected = destination == d,
                            onClick = { destination = d },
                            icon = { Icon(if (destination == d) d.selectedIcon else d.icon, contentDescription = null) },
                            label = { Text(d.label) },
                            railExpanded = false,
                        )
                    }
                }
                Box(Modifier.weight(1f).fillMaxSize()) {
                    screen()
                    WideTopChrome(
                        home = home,
                        onServers = { serversOpen = true },
                        onSearch = { searching = true },
                        onProfiles = { profilesOpen = true },
                        modifier = Modifier.align(Alignment.TopCenter).onSizeChanged { topChromePx = it.height },
                        below = libraryStrip,
                    )
                    Box(Modifier.align(Alignment.BottomCenter).onSizeChanged { bottomChrome.shellPx = it.height }.navigationBarsPadding().padding(spacing.half)) {
                        MiniPlayerSlot(viewModel, onOpen = openPlayer)
                    }
                }
            }
        } else {
            Box(Modifier.fillMaxSize()) {
                Box(Modifier.fillMaxSize().hazeSource(haze)) {
                    screen()
                    // Search sits under the floating capsule, so its circle stays in reach to close it.
                    if (searching) {
                        CompositionLocalProvider(LocalChromePadding provides chrome) {
                            SearchScreen(viewModel, onClose = { searching = false }, onOpen = openItem)
                        }
                    }
                }
                if (!searching) {
                    PhoneTopChrome(
                        destination = destination,
                        serverName = home.server.name,
                        haze = haze,
                        glassAlpha = { topGlass },
                        onAccount = { accountOpen = true },
                        modifier = Modifier.align(Alignment.TopCenter).onSizeChanged { topChromePx = it.height },
                        below = { libraryStrip() },
                    )
                }
                // Under the capsule, over the content: scrolling titles fade out before they reach the
                // capsule and are fully hidden below it, so nothing shows beside the system gesture pill.
                // The capsule frosts the content itself, so its blur still carries poster color.
                BottomProtection(
                    height = with(density) { bottomChrome.shellPx.toDp() } + spacing.gutter,
                    solid = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + FloatingNavBarLift,
                    modifier = Modifier.align(Alignment.BottomCenter),
                )
                Column(
                    Modifier
                        .align(Alignment.BottomCenter)
                        .fillMaxWidth()
                        .onSizeChanged { bottomChrome.shellPx = it.height },
                ) {
                    MiniPlayerSlot(
                        viewModel,
                        onOpen = openPlayer,
                        modifier = Modifier.padding(start = FloatingNavBarMargin, end = FloatingNavBarMargin, bottom = FloatingNavBarGap),
                    )
                    FloatingNavBar(
                        haze,
                        destination,
                        onSelect = {
                            if (searching) closeSearch()
                            destination = it
                        },
                        searching = searching,
                        onSearch = { if (searching) closeSearch() else searching = true },
                    )
                }
            }
        }

        when (val p = page) {
            is Page.Show -> ShowScreen(p.show, viewModel, onBack = { page = null }, onPlay = openPlayer)
            null -> Unit
        }

        if (searching && !compact) {
            SearchScreen(viewModel, onClose = { searching = false }, onOpen = openItem)
        }

        if (playerOpen) {
            PlayerSlot(viewModel, serverName = home.server.name, together = together, onClose = { synced ->
                playerOpen = false
                // The room's video only hides, so the room sheet keeps seats, invites and Open player one tap away; solo media stops.
                if (synced) roomSheetOpen = true else viewModel.stopPlayback()
            })
        }

        if (roomSheetOpen && activeRoom != null) {
            RoomSheet(
                viewModel,
                onWatch = {
                    viewModel.reopenRoomVideo()
                    roomSheetOpen = false
                    playerOpen = true
                },
                onDismiss = { roomSheetOpen = false },
            )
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

        friendPicker?.let { StartRoomSheet(it, viewModel) }

        if (serversOpen) {
            ServerSheet(
                home,
                onPick = {
                    serversOpen = false
                    page = null
                    details = null
                    playerOpen = false
                    roomSheetOpen = false
                    viewModel.switchServer(it)
                },
                onSignOut = {
                    serversOpen = false
                    viewModel.signOut()
                },
                onDismiss = { serversOpen = false },
            )
        }

        if (accountOpen) {
            AccountSheet(
                home,
                viewModel,
                onPickServer = {
                    accountOpen = false
                    page = null
                    details = null
                    playerOpen = false
                    roomSheetOpen = false
                    viewModel.switchServer(it)
                },
                onSignOut = {
                    accountOpen = false
                    viewModel.signOut()
                },
                onDismiss = { accountOpen = false },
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
private fun PlayerSlot(viewModel: AppViewModel, serverName: String, together: TogetherState?, onClose: (synced: Boolean) -> Unit) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.track == MediaTrack.Video }?.let {
        // Only the room's own item is synced; solo media in a room keeps speed and Up Next.
        val room = (together as? TogetherState.InRoom)?.takeIf { room -> WatchTogether.syncs(room, it.nowPlaying.ratingKey) }
        val sync = if (room == null) null else roomSyncStatus(viewModel, room)
        MultiplexDarkTheme { PlayerOverlay(viewModel, it, serverName, sync, onClose = { onClose(sync != null) }) }
    }
}

/**
 * Wide screens: a floating server pill, search and profile over the hero (phones use
 * [PhoneTopChrome]). [below] hosts a strip under the bar (the Library tabs).
 */
@Composable
private fun WideTopChrome(
    home: Home,
    onServers: () -> Unit,
    onSearch: () -> Unit,
    onProfiles: () -> Unit,
    modifier: Modifier = Modifier,
    below: @Composable () -> Unit = {},
) {
    val spacing = Multiplex.spacing
    Column(modifier.fillMaxWidth().statusBarsPadding()) {
        Row(
            // Icon buttons carry their own touch padding; the end inset aligns the avatar to the gutter.
            Modifier.fillMaxWidth().padding(start = spacing.gutter, end = spacing.half, top = spacing.quarter, bottom = spacing.quarter),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            FilledTonalButton(onClick = onServers) {
                Icon(Icons.Default.Dns, null)
                Text(home.server.name, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            Row(verticalAlignment = Alignment.CenterVertically) {
                FilledTonalIconButton(onClick = onSearch) { Icon(Icons.Default.Search, "Search") }
                IconButton(onClick = onProfiles) {
                    ProfileAvatar(home.session.user.title, home.session.user.thumb)
                }
            }
        }
        below()
    }
}

/**
 * The signed-in profile: their plex.tv photo over an initial disc, so a missing, loading or
 * broken thumb still shows who is signed in instead of an empty or generic glyph.
 */
@Composable
private fun ProfileAvatar(title: String, thumb: String?) {
    val spacing = Multiplex.spacing
    val palette = Multiplex.palette
    val initial = title.trim().firstOrNull()?.uppercaseChar()
    Box(
        Modifier
            .size(spacing.gutter + spacing.half)
            .clip(CircleShape)
            .background(palette.surface3)
            .clearAndSetSemantics { contentDescription = "Profiles ($title)" },
        contentAlignment = Alignment.Center,
    ) {
        if (initial != null) {
            Text(initial.toString(), style = MaterialTheme.typography.titleSmall, color = palette.textPrimary)
        } else {
            Icon(Icons.Default.Person, null, tint = palette.textSecondary)
        }
        if (thumb != null) {
            AsyncImage(model = thumb, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize())
        }
        Box(Modifier.matchParentSize().border(Dp.Hairline, palette.textPrimary.copy(alpha = Multiplex.HAIRLINE_ALPHA), CircleShape))
    }
}

/**
 * Non-interactive canvas fade at the bottom edge of phone screens, [height] tall: clear at the
 * top, [BOTTOM_PROTECTION_CAPSULE_ALPHA] at the floating capsule's middle, and solid canvas over
 * the bottom [solid] (the gesture inset and the strip under the capsule). It draws only, so taps
 * fall through to the content below.
 */
@Composable
private fun BottomProtection(height: Dp, solid: Dp, modifier: Modifier = Modifier) {
    val canvas = Multiplex.palette.canvas
    val solidStop = (1f - solid / height).coerceIn(0f, 1f)
    val capsuleStop = (1f - (solid + FloatingNavBarHeight / 2) / height).coerceIn(0f, solidStop)
    Box(
        modifier.fillMaxWidth().height(height).background(
            Brush.verticalGradient(
                0f to canvas.copy(alpha = 0f),
                capsuleStop to canvas.copy(alpha = BOTTOM_PROTECTION_CAPSULE_ALPHA),
                solidStop to canvas,
                1f to canvas,
            ),
        ),
    )
}

private const val BOTTOM_PROTECTION_CAPSULE_ALPHA = 0.78f

/** Share of the hero scrolled away before Home's top bar frosts, as on iOS. */
private const val HERO_FROST_FRACTION = 0.62f

private enum class PlayerSheet { Tracks, Speed, Quality, Room }
private const val CHROME_IDLE_MS = 4_000L
private const val SKIP_CONFIRMATION_MS = 1_200L

/** A double-tap skip to confirm on screen; [serial] restarts the confirmation on repeated taps. */
private data class SkipFlash(val skip: Skip, val serial: Int)

/**
 * Full-screen video with the shared transport; predictive back shrinks the surface as you swipe.
 * Adds on-screen subtitles, Skip Intro / Credits and Up Next prompts from Plex markers, an audio
 * and subtitle picker, a quality picker wired to the PMS transcoder, a speed picker that is
 * hidden in Watch Together (SyncPlay owns the rate), and error recovery. [sync] is null for solo
 * playback. Always inside [MultiplexDarkTheme]: letterboxing and chrome are dark in light mode too.
 */
@Composable
private fun PlayerOverlay(viewModel: AppViewModel, status: PlaybackStatus.Active, serverName: String, sync: SyncStatus?, onClose: () -> Unit) {
    val synced = sync != null
    val bottomChrome = LocalBottomChrome.current
    DisposableEffect(bottomChrome) { onDispose { bottomChrome.playerPx = null } }
    var backProgress by remember { mutableFloatStateOf(0f) }
    var sheet by remember(synced) { mutableStateOf<PlayerSheet?>(null) }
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
            delay(SKIP_CONFIRMATION_MS)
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
        if (!pip && (chrome || pinned)) MultiplexPlayerHeader(status.nowPlaying.title, sync, onClose, Modifier.align(Alignment.TopCenter))
        Column(
            Modifier.align(Alignment.BottomCenter).onSizeChanged { bottomChrome.playerPx = it.height }.navigationBarsPadding(),
            horizontalAlignment = Alignment.End,
        ) {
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
                onPlayPause = { viewModel.setPaused(!status.paused, status.positionMs) },
                onSeek = viewModel::seek,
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
                        Spacer(Modifier.width(spacing.quarter))
                        Text(speedLabel(status.rate.toDouble()), maxLines = 1, softWrap = false)
                    }
                }
                if (synced) {
                    IconButton(onClick = { sheet = PlayerSheet.Room }) {
                        Icon(Icons.Default.Groups, "Watch Together room", tint = Multiplex.palette.textPrimary)
                    }
                }
            }
        }
    }
    if (pip) return
    when (sheet) {
        PlayerSheet.Room -> if (synced) RoomSheet(viewModel, onDismiss = { sheet = null })
        PlayerSheet.Tracks -> TrackSheet(tracks, onSelect = viewModel::selectTrack, onSubtitlesOff = viewModel::disableSubtitles, onDismiss = { sheet = null })
        PlayerSheet.Speed -> if (!synced) SpeedSheet(status.rate, onPick = viewModel::setSpeed, onDismiss = { sheet = null })
        PlayerSheet.Quality -> QualitySheet(quality, serverName, onPick = viewModel::setQuality, onDismiss = { sheet = null })
        null -> Unit
    }
}
