package gg.multiplex.android.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.core.Animatable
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
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.width
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.Text
import androidx.compose.material3.WideNavigationRail
import androidx.compose.material3.WideNavigationRailDefaults
import androidx.compose.material3.WideNavigationRailItem
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.isTraversalGroup
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.traversalIndex
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.chrisbanes.haze.hazeSource
import dev.chrisbanes.haze.rememberHazeState
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.Remote
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.TogetherState
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.LocalNoticeRoom
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.PullToRefresh
import gg.multiplex.android.ui.screens.AddToPlaylistSheet
import gg.multiplex.android.ui.screens.CategoryPage
import gg.multiplex.android.ui.screens.ContinueWatchingSheet
import gg.multiplex.android.ui.screens.DownloadsScreen
import gg.multiplex.android.ui.screens.GridPage
import gg.multiplex.android.ui.screens.GuideSkeleton
import gg.multiplex.android.ui.screens.HomeScreen
import gg.multiplex.android.ui.screens.ItemPage
import gg.multiplex.android.ui.screens.LibraryBar
import gg.multiplex.android.ui.screens.LibraryScreen
import gg.multiplex.android.ui.screens.LibrarySwitcher
import gg.multiplex.android.ui.screens.LightboxOverlay
import gg.multiplex.android.ui.screens.LiveTvPlace
import gg.multiplex.android.ui.screens.LiveTvSwitcher
import gg.multiplex.android.ui.screens.LobbyPage
import gg.multiplex.android.ui.screens.MediaInfoSheet
import gg.multiplex.android.ui.screens.MusicSheet
import gg.multiplex.android.ui.screens.OfflineDownloads
import gg.multiplex.android.ui.screens.PersonPage
import gg.multiplex.android.ui.screens.PosterSkeletons
import gg.multiplex.android.ui.screens.ReachMessage
import gg.multiplex.android.ui.screens.ReachNotice
import gg.multiplex.android.ui.screens.SearchScreen
import gg.multiplex.android.ui.screens.ServerChoices
import gg.multiplex.android.ui.screens.Shelves
import gg.multiplex.android.ui.screens.StartRoomSheet
import gg.multiplex.android.ui.screens.WATCHLIST
import gg.multiplex.android.ui.screens.WatchlistScreen
import gg.multiplex.android.ui.screens.YouSheet
import gg.multiplex.android.ui.screens.crumbs
import gg.multiplex.android.ui.screens.downloadedItems
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaKind

/** The library the Library tab shows, or null while the server the last one was on is still answering. */
@Composable
private fun openLibrary(viewModel: AppViewModel, nav: Navigator, shelves: List<ServerShelf>): LibrarySource.OnServer? {
    nav.library?.let { return it }
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val last = remember(viewModel) { viewModel.lastLibrary }
    val pending = shelves.firstOrNull { it.id == last?.machineIdentifier }?.libraries is Remote.Loading
    return if (pending) null else LibrarySource.opening(last, ServerShelf.libraries(shelves).filter { it.kind != MediaKind.LiveTv }, pins.sources)
}

/** The Live TV of every server that has it, the one of [home] first. */
private fun liveTvs(shelves: List<ServerShelf>, home: VerifiedServer): List<LibrarySource.OnServer> =
    ServerShelf.libraries(shelves).filter { it.kind == MediaKind.LiveTv }.sortedByDescending { it.server.machineIdentifier == home.machineIdentifier }

/**
 * The app once signed in: a place or a page on top of it, under one top bar, with the navigation
 * bar on phones and a rail on wide screens. Both have the same places in the same order.
 */
@Composable
internal fun Shell(viewModel: AppViewModel, home: Home, waiting: Navigator) {
    // It takes over before the first frame, so that what was opened while waiting never goes away in between.
    val nav = rememberNavigator(viewModel).let { remember(it) { it.apply { takeOver(waiting) } } }
    val lightbox by viewModel.lightbox.collectAsStateWithLifecycle()
    val friendPicker by viewModel.friendPicker.collectAsStateWithLifecycle()
    val together by viewModel.together.collectAsStateWithLifecycle()
    val shelves by viewModel.shelves.collectAsStateWithLifecycle()
    val library = openLibrary(viewModel, nav, shelves)
    val liveTvs = remember(shelves, home.server) { liveTvs(shelves, home.server) }
    val liveTv = liveTvs.firstOrNull { it.ref == nav.liveTv?.ref } ?: liveTvs.firstOrNull()
    val page = nav.page
    (together as? TogetherState.InRoom).let { room ->
        EnterRoom(room, nav)
        if (room != null) FollowRoom(room, viewModel, nav)
    }

    val linked by viewModel.linkedTitle.collectAsStateWithLifecycle()
    LaunchedEffect(linked) {
        val (server, item, play) = linked ?: return@LaunchedEffect
        viewModel.linkOpened()
        viewModel.closeLightbox()
        nav.closeSheets()
        nav.playerOpen = false
        if (play) nav.play(server, item) else nav.open(server, item)
    }

    val downloadsAsked by viewModel.downloadsAsked.collectAsStateWithLifecycle()
    LaunchedEffect(downloadsAsked) {
        if (!downloadsAsked) return@LaunchedEffect
        viewModel.downloadsOpened()
        viewModel.closeLightbox()
        nav.closeSheets()
        nav.playerOpen = false
        nav.openDownloads()
    }

    WhileInFront(viewModel)
    val source = when (page) {
        is Page.Item -> page.server
        is Page.Grid -> page.server
        is Page.Category -> page.source.server
        is Page.Person -> page.server
        null -> when (nav.destination) {
            Destination.Library -> library?.server
            Destination.LiveTv -> liveTv?.server
            Destination.Home, Destination.Downloads -> null
        }
        else -> null
    }
    val reach = rememberPageReach(viewModel, source?.machineIdentifier, home.server.machineIdentifier, page?.key ?: nav.destination.name)
    var choosing by rememberSaveable { mutableStateOf(false) }
    LaunchedEffect(choosing) { viewModel.holdReaching(choosing) }
    LaunchedEffect(reach.reaching == null) { if (reach.reaching == null) choosing = false }
    val copies = downloadedItems(home, viewModel)
    val openDownloads = nav::openDownloads.takeIf { copies.isNotEmpty() && (page != null || nav.destination != Destination.Downloads) }

    CompositionLocalProvider(LocalNavigator provides nav, LocalAwayPage provides { ReachMessage(viewModel, onChoose = { choosing = true }, onDownloads = openDownloads) }) { PageReachScope(reach) {
        Box(Modifier.fillMaxSize()) {
            Frame(
                nav,
                viewModel,
                top = {
                    TopBar { BarContent(viewModel, home, nav, library, liveTv, liveTvs.size, shelves) }
                },
                notice = { ReachNotice(viewModel, onChoose = { choosing = true }, onDownloads = openDownloads) },
                above = { edge ->
                    MiniPlayerSlot(viewModel, onOpenMusic = { nav.musicOpen = true }, onOpenVideo = { nav.playerOpen = true }.takeUnless { nav.playerOpen }, modifier = edge)
                },
            ) { shown, destination ->
                when (shown) {
                    is Page.Item -> ServerScope(viewModel, shown.server) { ItemPage(shown, viewModel) }
                    is Page.Grid -> ServerScope(viewModel, shown.server) { GridPage(shown, viewModel) }
                    is Page.Category -> ServerScope(viewModel, shown.source.server) { CategoryPage(shown, viewModel) }
                    is Page.Person -> ServerScope(viewModel, shown.server) { PersonPage(shown, viewModel) }
                    Page.Lobby -> LobbyPage(viewModel, home)
                    Page.Search -> SearchScreen(viewModel, home)
                    Page.Watchlist -> WatchlistScreen(home, viewModel)
                    null -> when (destination) {
                        Destination.Home -> PullToRefresh(LocalChromePadding.current.calculateTopPadding(), viewModel::refreshHome) { HomeScreen(home, viewModel) }
                        Destination.Library -> LibraryScreen(library, home, viewModel)
                        Destination.LiveTv -> LiveTvPlace(liveTv, isLooking = shelves.any { it.libraries is Remote.Loading }, viewModel)
                        Destination.Downloads -> DownloadsScreen(home, viewModel)
                    }
                }
            }

            if (nav.playerOpen) {
                WaitingPlayer(viewModel) {
                    nav.playerOpen = false
                    viewModel.stopPlayback()
                }
                PlayerSlot(viewModel, together = together, onClose = { synced ->
                    nav.playerOpen = false
                    // The room's video only hides, so its lobby keeps seats, invites and the way back; solo media stops.
                    if (synced) nav.push(Page.Lobby) else viewModel.stopPlayback()
                }, onMinimize = { nav.playerOpen = false }, onLeaveRoom = {
                    nav.playerOpen = false
                    viewModel.leaveRoom()
                })
            }
            lightbox?.let { LightboxOverlay(it, viewModel) }
            val waiting = reach.reaching
            if (choosing && waiting != null) Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) { ServerChoices(viewModel, waiting) { choosing = false } }
        }

        nav.drawer?.let { YouSheet(it, home.session.user, home, viewModel, onDismiss = { nav.drawer = null }) }
        if (nav.musicOpen) MusicSheet(viewModel, onDismiss = { nav.musicOpen = false })
        if (nav.switcherOpen) {
            val close = { nav.switcherOpen = false }
            if (nav.destination == Destination.LiveTv) LiveTvSwitcher(liveTvs, liveTv, close) else LibrarySwitcher(viewModel, shelves, library, close)
        }
        nav.sheet?.let { sheet ->
            val close = { nav.sheet = null }
            OverPage {
                ServerScope(viewModel, sheet.server) {
                    when (sheet) {
                        is ItemSheet.Playlists -> AddToPlaylistSheet(sheet.item, viewModel, close)
                        is ItemSheet.Info -> MediaInfoSheet(sheet.item, viewModel, close)
                        is ItemSheet.ContinueWatching -> ContinueWatchingSheet(sheet.item, viewModel, close)
                    }
                }
            }
        }
        // The player shows its own, over the video.
        friendPicker?.takeUnless { it.goesOn }?.let { StartRoomSheet(it, viewModel) }
    } }
}

/**
 * The app while its server has not answered: the same bars around the skeleton of whichever place is
 * open. The bars, the drawer, [copies] of downloads and what is typed into Search work already, and
 * stay as they are once it answers.
 */
@Composable
internal fun WaitingShell(viewModel: AppViewModel, nav: Navigator, label: String, server: String? = null, user: PlexUser? = null, copies: List<DownloadState.Done> = emptyList()) {
    CompositionLocalProvider(LocalNavigator provides nav) {
        Frame(
            nav,
            viewModel,
            top = {
                TopBar {
                    if (nav.page == Page.Watchlist) return@TopBar BarTitle(WATCHLIST, nav::back)
                    when (nav.destination) {
                        Destination.Home -> PlaceBar(nav, user) { HomeTitle(server) }
                        Destination.Library -> LibraryBar(nav, user, null, viewModel)
                        Destination.LiveTv, Destination.Downloads -> PlaceBar(nav, user) { PlaceTitle(nav.destination.label) }
                    }
                }
            },
            above = { edge -> if (copies.isNotEmpty()) MiniPlayerSlot(viewModel, onOpenMusic = viewModel::stopPlayback, modifier = edge) },
        ) { page, destination ->
            when {
                page == Page.Search -> SearchScreen(viewModel, home = null)
                page == Page.Watchlist -> PosterSkeletons()
                destination == Destination.LiveTv -> GuideSkeleton("Loading the guide")
                destination == Destination.Downloads -> OfflineDownloads(viewModel, copies)
                else -> Shelves(label)
            }
        }
        nav.drawer?.let { YouSheet(it, user, home = null, viewModel, onDismiss = { nav.drawer = null }) }
    }
}

/** The rail already carries the mark on wide screens, so there Home is named after its [server]. */
@Composable
private fun HomeTitle(server: String?) {
    if (!Multiplex.viewport.isExpanded) Wordmark() else if (server != null) PlaceTitle(server)
}

/**
 * The bars around the page that is open: [top] under the status bar, [above] the navigation bar of
 * phones, and a rail on wide screens. A [notice] lies over the page, above all that is at the bottom.
 */
@Composable
private fun Frame(nav: Navigator, viewModel: AppViewModel, top: @Composable () -> Unit, above: @Composable (Modifier) -> Unit = {}, notice: @Composable () -> Unit = {}, screen: @Composable (Page?, Destination) -> Unit) {
    val bottomChrome = LocalBottomChrome.current
    DisposableEffect(bottomChrome) { onDispose { bottomChrome.shellPx = 0; bottomChrome.noticePx = 0 } }
    var topChromePx by remember { mutableIntStateOf(0) }
    val haze = rememberHazeState()
    val title = remember { TitleScroll() }
    val spacing = Multiplex.spacing
    val density = LocalDensity.current
    val compact = !Multiplex.viewport.isExpanded
    val page = nav.page
    val withLiveTv by viewModel.hasLiveTv.collectAsStateWithLifecycle()
    val places = remember(withLiveTv) { Destination.places(withLiveTv) }
    BackHandler(enabled = nav.canGoBack, onBack = nav::back)
    LaunchedEffect(page?.key, nav.destination) { title.show() }
    // Measured floating chrome, so scrolling content clears it exactly on every device and font scale.
    val chrome = with(density) { PaddingValues(top = topChromePx.toDp() + spacing.half, bottom = bottomChrome.shellPx.toDp()) }
    // The most a notice took of the page that is open. That stays once the notice goes, so the end of a list does not move then either.
    var noticeRoomPx by remember(page?.key, nav.destination) { mutableIntStateOf(bottomChrome.noticePx) }
    CompositionLocalProvider(LocalTitleScroll provides title, LocalNoticeRoom provides with(density) { noticeRoomPx.toDp() }) {
        Row(Modifier.fillMaxSize()) {
            if (!compact) Rail(nav, places)
            Box(Modifier.weight(1f).fillMaxSize()) {
                CompositionLocalProvider(LocalChromePadding provides chrome) {
                    Box(Modifier.fillMaxSize().nestedScroll(title).hazeSource(haze)) { CurrentScreen(nav, screen) }
                }
                // Search brings its own field.
                if (page != Page.Search) {
                    val shift = { if (page == null) title.shift() else 0f }
                    TopFade(clear = page is Page.Item && nav.scrolled[page.key] != true, edge = { topChromePx + shift() })
                    // TalkBack begins with the name of what is open.
                    Column(Modifier.align(Alignment.TopCenter).onSizeChanged { topChromePx = it.height }.graphicsLayer { translationY = shift() }.semantics { isTraversalGroup = true; traversalIndex = -1f }) { top() }
                }
                if (compact) {
                    // Under the capsule, over the content: scrolling titles fade out before they reach the
                    // capsule and are fully hidden below it, so nothing shows beside the system gesture pill.
                    // The capsule frosts the content itself, so its blur still carries poster color.
                    BottomProtection(
                        height = with(density) { bottomChrome.shellPx.toDp() } + spacing.gutter,
                        solid = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + FloatingNavBarLift,
                        modifier = Modifier.align(Alignment.BottomCenter),
                    )
                }
                Column(Modifier.align(Alignment.BottomCenter).fillMaxWidth().onSizeChanged { bottomChrome.shellPx = it.height }) {
                    above(if (compact) Modifier.padding(start = FloatingNavBarMargin, end = FloatingNavBarMargin, bottom = FloatingNavBarGap) else Modifier.navigationBarsPadding().padding(spacing.half))
                    if (compact) FloatingNavBar(haze, places, nav.place, onSelect = nav::select)
                }
                val system = WindowInsets.ime.union(WindowInsets.navigationBars).asPaddingValues().calculateBottomPadding()
                Box(
                    Modifier.align(Alignment.BottomCenter).padding(top = chrome.calculateTopPadding(), bottom = maxOf(system, chrome.calculateBottomPadding())).onSizeChanged {
                        bottomChrome.noticePx = it.height
                        noticeRoomPx = maxOf(noticeRoomPx, it.height)
                    },
                ) { notice() }
            }
        }
    }
}

/** How far a page comes in from the side it is on. */
private val PageStep = 24.dp

/** A page, or a destination without one, [depth] pages deep. */
private class Place(val page: Page?, val destination: Destination, val depth: Int) {
    val name: String get() = page?.key ?: destination.name
    val kind: Any get() = if (page == null) destination else page::class
}

/** The place that is on screen. */
private class OnScreen(var place: Place)

/** What the bars cover of each kind of place, in each window and size of text, as long as the app runs. */
private val barsOver = mutableStateMapOf<List<Any>, PaddingValues>()

/**
 * What is on screen, as its own key: [Page.key], or the destination. The page before is gone in the same
 * frame, as the top bar's words are. A page that was opened comes in a short way from the right, and the
 * one under it from the left; the destinations lie side by side and simply change.
 *
 * The bars are not equally tall. The first time a kind of page is opened the one before stays for the two
 * frames in which its bar is measured, so that it begins in its place.
 */
@Composable
private fun CurrentScreen(nav: Navigator, screen: @Composable (Page?, Destination) -> Unit) {
    val saved = rememberSaveableStateHolder()
    val move = Multiplex.fadeSpec()
    val step = with(LocalDensity.current) { PageStep.toPx() }
    val window = listOf(Multiplex.viewport, LocalDensity.current)
    val chrome = LocalChromePadding.current
    val measured by rememberUpdatedState(chrome)
    val asked = Place(nav.page, nav.destination, nav.pages.size)
    val before = remember { OnScreen(asked) }
    val isKnown = before.place.name == asked.name || window + asked.kind in barsOver
    LaunchedEffect(asked.name, isKnown) {
        if (isKnown) return@LaunchedEffect
        repeat(2) { withFrameNanos {} }
        barsOver[window + asked.kind] = measured
    }
    val place = if (isKnown) asked else before.place
    val side = remember(place.name) { if (place.destination == before.place.destination) (place.depth - before.place.depth).coerceIn(-1, 1) else 0 }
    SideEffect { before.place = place }
    key(place.name) {
        val away = remember { Animatable(side.toFloat()) }
        LaunchedEffect(Unit) { away.animateTo(0f, move) }
        var isMeasured by remember { mutableStateOf(false) }
        LaunchedEffect(Unit) {
            withFrameNanos {}
            isMeasured = true
        }
        val bars = window + place.kind
        SideEffect { if (isMeasured && isKnown) barsOver[bars] = chrome }
        CompositionLocalProvider(LocalChromePadding provides if (isMeasured && isKnown) chrome else barsOver[bars] ?: chrome) {
            Box(Modifier.fillMaxSize().graphicsLayer { translationX = away.value * step }) {
                saved.SaveableStateProvider(place.name) { screen(place.page, place.destination) }
            }
        }
    }
}

@Composable
private fun BarContent(viewModel: AppViewModel, home: Home, nav: Navigator, library: LibrarySource.OnServer?, liveTv: LibrarySource.OnServer?, liveTvs: Int, shelves: List<ServerShelf>) {
    val user = home.session.user
    when (val page = nav.page) {
        is Page.Item -> {
            val details by viewModel.catalog.details(page.server, page.item).collectAsStateWithLifecycle()
            Breadcrumbs(crumbs(details.item, page.server, shelves, nav))
        }
        is Page.Grid -> BarTitle(page.title, nav::back)
        is Page.Category -> BarTitle(page.category.title, nav::back, page.source.title)
        // The page itself says who it is.
        is Page.Person -> BarTitle("Cast & Crew", nav::back)
        Page.Lobby -> BarTitle("Watch Together", nav::back)
        Page.Watchlist -> BarTitle(WATCHLIST, nav::back)
        Page.Search -> Unit
        null -> when (nav.destination) {
            Destination.Home -> PlaceBar(nav, user) { HomeTitle(home.server.name) }
            // A server without libraries has nothing to name.
            Destination.Library -> if (library == null && shelves.none { it.libraries is Remote.Loading }) PlaceBar(nav, user) { PlaceTitle(Destination.Library.label) } else LibraryBar(nav, user, library, viewModel)
            Destination.LiveTv -> PlaceBar(nav, user) {
                if (liveTv != null && liveTvs > 1) LibraryTitle(liveTv.title, liveTv.place, "server", onClick = { nav.switcherOpen = true }) else PlaceTitle(Destination.LiveTv.label)
            }
            Destination.Downloads -> PlaceBar(nav, user) { PlaceTitle(Destination.Downloads.label) }
        }
    }
}

/** Material's collapsed rail. */
private val RailWidth = 96.dp

/** As tall as a tablet held sideways. A phone is not, so its rail may need the mark's room for the items. */
private val RoomyRailHeight = 600.dp

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun Rail(nav: Navigator, places: List<Destination>) {
    val tight = Multiplex.viewport.isSmallPhone || (Multiplex.largeText && Multiplex.viewport.height < RoomyRailHeight)
    val label: @Composable (String) -> Unit = { if (tight) CappedText { Text(it) } else Text(it) }
    val mark = @Composable {
        Box(Modifier.width(RailWidth), contentAlignment = Alignment.Center) { MultiplexLogo(size = Multiplex.spacing.gutter + Multiplex.spacing.quarter, tint = Multiplex.palette.textPrimary) }
    }
    WideNavigationRail(header = mark.takeUnless { tight }, arrangement = if (tight) Arrangement.Center else WideNavigationRailDefaults.arrangement) {
        places.forEach { d ->
            val selected = nav.place == d
            WideNavigationRailItem(selected, onClick = { nav.select(d) }, icon = { DestinationIcon(d, filled = selected) }, label = { label(d.label) }, railExpanded = false)
        }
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
