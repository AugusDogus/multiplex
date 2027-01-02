package gg.multiplex.android.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.EnterExitState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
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
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsTopHeight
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
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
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
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.screens.AddToPlaylistSheet
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.screens.ContinueWatchingSheet
import gg.multiplex.android.ui.screens.GridPage
import gg.multiplex.android.ui.screens.HomeScreen
import gg.multiplex.android.ui.screens.ItemPage
import gg.multiplex.android.ui.screens.LibraryBar
import gg.multiplex.android.ui.screens.LibraryScreen
import gg.multiplex.android.ui.screens.LibrarySwitcher
import gg.multiplex.android.ui.screens.LightboxOverlay
import gg.multiplex.android.ui.screens.LobbyPage
import gg.multiplex.android.ui.screens.MediaInfoSheet
import gg.multiplex.android.ui.screens.MusicSheet
import gg.multiplex.android.ui.screens.PersonPage
import gg.multiplex.android.ui.screens.ReachMessage
import gg.multiplex.android.ui.screens.ReachNotice
import gg.multiplex.android.ui.screens.SearchScreen
import gg.multiplex.android.ui.screens.ServerChoices
import gg.multiplex.android.ui.screens.SettingScreen
import gg.multiplex.android.ui.screens.Shelves
import gg.multiplex.android.ui.screens.StartRoomSheet
import gg.multiplex.android.ui.screens.YouSheet
import gg.multiplex.android.ui.screens.crumbs
import gg.multiplex.android.ui.screens.downloadedItems
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.auth.PlexUser

/** The library the Library tab shows, or null while the server the last one was on is still answering. */
@Composable
private fun openLibrary(viewModel: AppViewModel, nav: Navigator, shelves: List<ServerShelf>): LibrarySource? {
    nav.library?.let { return it }
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val last = remember(viewModel) { viewModel.lastLibrary }
    val pending = shelves.firstOrNull { it.id == last?.machineIdentifier }?.libraries is Remote.Loading
    return if (pending) null else LibrarySource.opening(last, ServerShelf.libraries(shelves), pins.sources)
}

/**
 * The app once signed in: a destination or a page on top of it, under one top bar, with the
 * navigation bar on phones and a rail on wide screens. Both show the same screens in the same order.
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
        nav.openLibrary(LibrarySource.Downloads)
    }

    WhileInFront(viewModel)
    val source = when (page) {
        is Page.Item -> page.server
        is Page.Grid -> page.server
        is Page.Person -> page.server
        null -> (library as? LibrarySource.OnServer)?.server.takeIf { nav.destination == Destination.Library }
        else -> null
    }
    val reach = rememberPageReach(viewModel, source?.machineIdentifier, home.server.machineIdentifier, page?.key ?: nav.destination.name)
    var choosing by rememberSaveable { mutableStateOf(false) }
    LaunchedEffect(choosing) { viewModel.holdReaching(choosing) }
    LaunchedEffect(reach.reaching == null) { if (reach.reaching == null) choosing = false }
    val copies = downloadedItems(home, viewModel)
    val openDownloads = { nav.openLibrary(LibrarySource.Downloads) }.takeIf { copies.isNotEmpty() && (page != null || nav.destination != Destination.Library || library != LibrarySource.Downloads) }
    val notice = @Composable { ReachNotice(viewModel, onChoose = { choosing = true }, onDownloads = openDownloads) }

    CompositionLocalProvider(LocalNavigator provides nav, LocalAwayPage provides { ReachMessage(viewModel, onChoose = { choosing = true }, onDownloads = openDownloads) }) { PageReachScope(reach) {
        Box(Modifier.fillMaxSize()) {
            Frame(
                nav,
                home.session.user,
                top = {
                    BarOver(nav) { BarContent(viewModel, home, nav, library, shelves) }
                    // The page begins under both, so the notice covers nothing until it is scrolled.
                    notice()
                },
                above = { edge ->
                    MiniPlayerSlot(viewModel, onOpenMusic = { nav.musicOpen = true }, onOpenVideo = { nav.playerOpen = true }.takeUnless { nav.playerOpen }, modifier = edge)
                },
            ) { shown, destination ->
                when (shown) {
                    is Page.Item -> ServerScope(viewModel, shown.server) { ItemPage(shown, viewModel) }
                    is Page.Grid -> ServerScope(viewModel, shown.server) { GridPage(shown, viewModel) }
                    is Page.Person -> ServerScope(viewModel, shown.server) { PersonPage(shown, viewModel) }
                    is Page.Setting -> SettingScreen(shown, home.session.user, viewModel)
                    Page.Lobby -> LobbyPage(viewModel, home)
                    null -> when (destination) {
                        Destination.Home -> HomeScreen(home, viewModel)
                        Destination.Library -> LibraryScreen(library, home, viewModel)
                        Destination.Search -> SearchScreen(viewModel, home, notice)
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

        if (nav.youOpen) YouSheet(home.session.user, home, viewModel, onDismiss = { nav.youOpen = false })
        if (nav.musicOpen) MusicSheet(viewModel, onDismiss = { nav.musicOpen = false })
        if (nav.switcherOpen) LibrarySwitcher(home, viewModel, shelves, library, onDismiss = { nav.switcherOpen = false })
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
 * The app while its server has not answered: the same bars around the skeleton of whichever tab is open.
 * The tabs, settings and what is typed into Search work already, and stay as they are once it answers.
 */
@Composable
internal fun WaitingShell(viewModel: AppViewModel, nav: Navigator, label: String, server: String? = null, user: PlexUser? = null) {
    CompositionLocalProvider(LocalNavigator provides nav) {
        Frame(
            nav,
            user,
            top = {
                BarOver(nav) {
                    when (val page = nav.page) {
                        is Page.Setting -> BarTitle(page.title)
                        else -> when {
                            nav.destination == Destination.Library -> LibraryBar(null, viewModel, onSwitch = {})
                            !Multiplex.viewport.isExpanded -> Wordmark()
                            server != null -> BarTitle(server)
                        }
                    }
                }
            },
        ) { page, destination ->
            when {
                page is Page.Setting -> SettingScreen(page, user, viewModel)
                destination == Destination.Search -> SearchScreen(viewModel, home = null)
                else -> Shelves(label)
            }
        }
        if (nav.youOpen) YouSheet(user, home = null, viewModel, onDismiss = { nav.youOpen = false })
    }
}

/** The bar over the open page. Artwork shows through until the page is scrolled past it. */
@Composable
private fun BarOver(nav: Navigator, content: @Composable () -> Unit) {
    val page = nav.page
    TopBar(clear = page is Page.Item && nav.scrolled[page.key] != true, tall = nav.showsLibrary, content = content)
}

/**
 * The bars around the page that is open: [top] under the status bar, [above] the navigation bar of
 * phones, and a rail on wide screens. Until somebody is known, [user] is null and You has no face.
 */
@Composable
private fun Frame(nav: Navigator, user: PlexUser?, top: @Composable () -> Unit, above: @Composable (Modifier) -> Unit = {}, screen: @Composable (Page?, Destination) -> Unit) {
    val bottomChrome = LocalBottomChrome.current
    DisposableEffect(bottomChrome) { onDispose { bottomChrome.shellPx = 0 } }
    var topChromePx by remember { mutableIntStateOf(0) }
    val haze = rememberHazeState()
    val title = remember { TitleScroll() }
    val spacing = Multiplex.spacing
    val density = LocalDensity.current
    val compact = !Multiplex.viewport.isExpanded
    BackHandler(enabled = nav.page == null && nav.destination != Destination.Home) { nav.select(Destination.Home) }
    BackHandler(enabled = nav.page != null, onBack = nav::back)
    // Measured floating chrome, so scrolling content clears it exactly on every device and font scale.
    val chrome = with(density) { PaddingValues(top = topChromePx.toDp() + spacing.half, bottom = bottomChrome.shellPx.toDp()) }
    CompositionLocalProvider(LocalTitleScroll provides title) {
        Row(Modifier.fillMaxSize()) {
            if (!compact) Rail(user, nav)
            Box(Modifier.weight(1f).fillMaxSize()) {
                CompositionLocalProvider(LocalChromePadding provides chrome) {
                    Box(Modifier.fillMaxSize().hazeSource(haze)) { CurrentScreen(nav, screen) }
                }
                // Search brings its own field.
                if (nav.page != null || nav.destination != Destination.Search) {
                    Column(Modifier.align(Alignment.TopCenter).onSizeChanged { topChromePx = it.height }.graphicsLayer { if (nav.showsLibrary) translationY = title.shift() }) { top() }
                    // The name of a library goes up behind the clock.
                    if (nav.showsLibrary) Box(Modifier.fillMaxWidth().windowInsetsTopHeight(WindowInsets.statusBars).background(Multiplex.palette.canvas))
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
                    if (compact) FloatingNavBar(haze, nav.destination, user, onSelect = nav::select, onYou = { nav.youOpen = true })
                }
            }
        }
    }
}

/** What is on screen, as its own key: [Page.key], or the destination. */
@Composable
private fun CurrentScreen(nav: Navigator, screen: @Composable (Page?, Destination) -> Unit) {
    val saved = rememberSaveableStateHolder()
    val fade = Multiplex.fadeSpec()
    AnimatedContent(
        targetState = nav.page to nav.destination,
        contentKey = { (page, destination) -> page?.key ?: destination.name },
        transitionSpec = { fadeIn(fade) togetherWith fadeOut(fade) },
        label = "screen",
    ) { (page, destination) ->
        // The bars are not equally tall. A screen on its way out keeps its place under the one it had.
        val chrome = LocalChromePadding.current
        val isOpen = transition.targetState == EnterExitState.Visible
        var own by remember { mutableStateOf(chrome) }
        SideEffect { if (isOpen) own = chrome }
        CompositionLocalProvider(LocalChromePadding provides if (isOpen) chrome else own) {
            saved.SaveableStateProvider(page?.key ?: destination.name) { screen(page, destination) }
        }
    }
}

@Composable
private fun BarContent(viewModel: AppViewModel, home: Home, nav: Navigator, library: LibrarySource?, shelves: List<ServerShelf>) {
    when (val page = nav.page) {
        is Page.Item -> {
            val details by viewModel.catalog.details(page.server, page.item).collectAsStateWithLifecycle()
            Breadcrumbs(crumbs(details.item, page.server, shelves, nav))
        }
        is Page.Grid -> BarTitle(page.title)
        // The page itself says who it is.
        is Page.Person -> BarTitle("Cast & Crew")
        Page.Lobby -> BarTitle("Watch Together")
        is Page.Setting -> BarTitle(page.title)
        null -> when (nav.destination) {
            // The rail already carries the mark on wide screens.
            Destination.Home -> if (Multiplex.viewport.isExpanded) BarTitle(home.server.name) else Wordmark()
            // A server without libraries has nothing to name.
            Destination.Library -> if (library == null && shelves.none { it.libraries is Remote.Loading }) BarTitle("Library") else LibraryBar(library, viewModel, onSwitch = { nav.switcherOpen = true })
            Destination.Search -> Unit
        }
    }
}

/** Material's collapsed rail. */
private val RailWidth = 96.dp

/** As tall as a tablet held sideways. A phone is not, so its rail may need the mark's room for the items. */
private val RoomyRailHeight = 600.dp

@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
private fun Rail(user: PlexUser?, nav: Navigator) {
    val tight = Multiplex.viewport.isSmallPhone || (Multiplex.largeText && Multiplex.viewport.height < RoomyRailHeight)
    val label: @Composable (String) -> Unit = { if (tight) CappedText { Text(it) } else Text(it) }
    val mark = @Composable {
        Box(Modifier.width(RailWidth), contentAlignment = Alignment.Center) { MultiplexLogo(size = Multiplex.spacing.gutter + Multiplex.spacing.quarter, tint = Multiplex.palette.textPrimary) }
    }
    WideNavigationRail(header = mark.takeUnless { tight }, arrangement = if (tight) Arrangement.Center else WideNavigationRailDefaults.arrangement) {
        Destination.entries.forEach { d ->
            val selected = nav.destination == d
            WideNavigationRailItem(selected, onClick = { nav.select(d) }, icon = { DestinationIcon(d, filled = selected) }, label = { label(d.label) }, railExpanded = false)
        }
        // Never selected: it opens the account drawer over whatever is showing.
        WideNavigationRailItem(
            selected = false,
            onClick = { nav.youOpen = true },
            icon = { Avatar(user?.title.orEmpty(), user?.thumb, NavIconSize) },
            label = { label(YOU) },
            railExpanded = false,
        )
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
