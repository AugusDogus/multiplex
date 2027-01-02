package gg.multiplex.android.ui.tv

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.tv.material3.DrawerValue
import androidx.tv.material3.ModalNavigationDrawer
import androidx.tv.material3.rememberDrawerState
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Phase
import gg.multiplex.android.Remote
import gg.multiplex.android.TogetherState
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.EnterRoom
import gg.multiplex.android.ui.FollowRoom
import gg.multiplex.android.ui.HoldReaching
import gg.multiplex.android.ui.OFFLINE
import gg.multiplex.android.ui.PageReachScope
import gg.multiplex.android.ui.PictureScope
import gg.multiplex.android.ui.WhileInFront
import gg.multiplex.android.ui.isStartSlow
import gg.multiplex.android.ui.primitives.Notice
import gg.multiplex.android.ui.primitives.NoticeTimeout
import gg.multiplex.android.ui.rememberPageReach
import gg.multiplex.android.ui.screens.LocalPhotoOrigin
import gg.multiplex.android.ui.screens.downloadedItems
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.delay

/** Multiplex on a television: the phone's view model and playback under a ten-foot interface. */
@Composable
internal fun TvApp(viewModel: AppViewModel) {
    val phase by viewModel.phase.collectAsStateWithLifecycle()
    // The picker follows signing in, never an ordinary launch, and goes once someone is chosen.
    var askWho by rememberSaveable { mutableStateOf(false) }
    var askedAs by rememberSaveable { mutableStateOf<String?>(null) }
    // Where the viewer gets while the server has not answered.
    val waiting = remember { TvNavigator(viewModel) }
    CompositionLocalProvider(LocalPhotoOrigin provides viewModel.photoOrigin) {
        PictureScope(viewModel) { Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) {
            when (val p = phase) {
                Phase.Starting -> if (isStartSlow()) TvWaitingShell(viewModel, waiting, "Starting Multiplex", user = null)
                is Phase.SignIn -> {
                    LaunchedEffect(Unit) {
                        askWho = true
                        askedAs = null
                    }
                    TvSignIn(p.step, viewModel::startLink)
                }
                is Phase.Failed -> TvFailed(p.error, onRetry = viewModel::signInAgain)
                is Phase.Reaching -> TvReachServer(viewModel, p, waiting) {
                    // Who chooses here has said who is watching.
                    askedAs = p.offlineProfile
                }
                // Everything under the shell belongs to one profile and one selected server.
                is Phase.Ready -> key(p.home.scope) {
                    val asking = asksWho(askWho, askedAs, p.home.session.user.uuid)
                    LaunchedEffect(asking) { if (asking) askedAs = p.home.session.user.uuid else askWho = false }
                    TvShell(viewModel, p.home, waiting, asking) { askWho = false }
                }
            }
            TvNotices(viewModel, Modifier.align(Alignment.BottomStart))
        } }
    }
}

/** Whether to ask who is watching: after signing in, until the profile that was asked has given way to another. */
internal fun asksWho(signedIn: Boolean, askedAs: String?, current: String): Boolean = signedIn && (askedAs == null || askedAs == current)

@Composable
private fun TvReachServer(viewModel: AppViewModel, reaching: Phase.Reaching, waiting: TvNavigator, onProfiles: () -> Unit) {
    val states by viewModel.downloads.collectAsStateWithLifecycle()
    val copies = remember(states, reaching.offlineProfile) { reaching.offlineProfile?.let { DownloadManager.completed(states, it) }.orEmpty() }
    var browsing by rememberSaveable(reaching.offlineProfile) { mutableStateOf(false) }
    var choosing by rememberSaveable(reaching.offlineProfile) { mutableStateOf(false) }
    val offline = browsing && copies.isNotEmpty()
    val nav = remember(reaching.offlineProfile) { TvNavigator(viewModel) }
    val panel = nav.panels.lastOrNull()
    HoldReaching(viewModel, offline || choosing || panel != null)
    if (!offline) {
        if (!reaching.state.hasCard) return TvWaitingShell(viewModel, waiting, reaching.state.connecting, reaching.profile)
        TvReach(
            viewModel,
            reaching.state,
            active = panel == null,
            choosing,
            { choosing = it },
            onProfiles = {
                onProfiles()
                nav.openPanel(TvPanel.Profiles(reaching.offlineProfile))
            },
            onOffline = { browsing = true }.takeIf { copies.isNotEmpty() },
        )
        if (panel != null) {
            BackHandler(onBack = nav::popPanel)
            TvPanelHost(panel, home = null, viewModel, nav, active = true)
        }
        return
    }
    val playing = nav.playerOpen || nav.musicOpen
    TvOfflineLibrary(
        copies,
        viewModel,
        active = !playing,
        onPlay = { copy ->
            viewModel.openOffline(copy.record.key)
            if (copy.item.type == "track") nav.musicOpen = true else nav.playerOpen = true
        },
        onBack = {
            viewModel.stopPlayback()
            browsing = false
        },
    )
    if (nav.musicOpen) TvMusicPlayer(viewModel, nav, active = true)
    if (nav.playerOpen) TvPlayer(viewModel, nav, TogetherState.Lobby(emptyList()), active = true)
}

/** What the app has to say, where it covers nothing that is focused. It leaves on its own: there is no button to reach. */
@Composable
private fun TvNotices(viewModel: AppViewModel, modifier: Modifier) {
    val gone by viewModel.gone.collectAsStateWithLifecycle()
    val phase by viewModel.phase.collectAsStateWithLifecycle()
    val message by viewModel.notice.collectAsStateWithLifecycle()
    val online by viewModel.online.collectAsStateWithLifecycle()
    val notice = remember(message) { message?.let { Notice(it.message, onDismiss = viewModel::dismissNotice) } }
    if (notice != null) NoticeTimeout(notice)
    Column(modifier.padding(start = Tv.safeX, bottom = Tv.safeY), Arrangement.spacedBy(Tv.half)) {
        listOfNotNull(OFFLINE.takeIf { !online && gone.isEmpty() && phase !is Phase.Reaching }, message?.message).forEach { text ->
            AnimatedVisibility(true, enter = fadeIn(Multiplex.fadeSpec()), exit = fadeOut(Multiplex.fadeSpec())) {
                Text(
                    text,
                    Modifier.widthIn(max = Tv.copyWidth).background(Multiplex.palette.surface3, Tv.panelShape).padding(horizontal = Tv.gap, vertical = Tv.half + Tv.quarter).semantics { liveRegion = LiveRegionMode.Polite },
                    style = MaterialTheme.typography.bodyMedium,
                    color = Multiplex.palette.textPrimary,
                )
            }
        }
    }
}

@Composable
private fun TvShell(viewModel: AppViewModel, home: Home, waited: TvNavigator, askWho: Boolean, onAnswered: () -> Unit) {
    val nav = remember { TvNavigator(viewModel).apply { takeOver(waited) } }
    val shelves by viewModel.shelves.collectAsStateWithLifecycle()
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val together by viewModel.together.collectAsStateWithLifecycle()
    val lightbox by viewModel.lightbox.collectAsStateWithLifecycle()
    val picker by viewModel.friendPicker.collectAsStateWithLifecycle()
    val profiles by viewModel.profiles.collectAsStateWithLifecycle()
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    val opening by viewModel.opening.collectAsStateWithLifecycle()
    var stage by remember { mutableStateOf<TvStage?>(null) }

    val room = together as? TogetherState.InRoom
    EnterRoom(room, nav)
    if (room != null) FollowRoom(room, viewModel, nav)
    // The view model opens and closes the friend picker; here it is one of the panels.
    LaunchedEffect(picker) {
        if (picker != null && TvPanel.StartRoom !in nav.panels) nav.openPanel(TvPanel.StartRoom)
        if (picker == null && nav.panels.lastOrNull() == TvPanel.StartRoom) nav.popPanel()
    }
    val top = nav.panels.lastOrNull()
    LaunchedEffect(top) { if (picker != null && TvPanel.StartRoom !in nav.panels) viewModel.closeFriendPicker() }

    val active = status as? PlaybackStatus.Active
    // A recreated activity finds its video still playing, and shows it.
    LaunchedEffect(Unit) { if (active != null && active.nowPlaying.track == MediaTrack.Video && room == null) nav.playerOpen = true }
    // A channel can take over ten seconds. The guide stays up until it plays or the server gives up.
    val awaited = nav.awaiting
    LaunchedEffect(awaited, active?.nowPlaying?.ratingKey, opening) {
        if (awaited == null) return@LaunchedEffect
        if (active?.nowPlaying?.ratingKey == awaited) nav.tuned(playing = true) else if (opening == null) {
            delay(TUNE_SETTLE_MS)
            nav.tuned(playing = false)
        }
    }

    val linked by viewModel.linkedTitle.collectAsStateWithLifecycle()
    LaunchedEffect(linked) {
        val (server, item, play) = linked ?: return@LaunchedEffect
        viewModel.linkOpened()
        viewModel.closeLightbox()
        if (nav.playerOpen && room == null) viewModel.stopPlayback()
        nav.playerOpen = false
        nav.musicOpen = false
        nav.closeMenu()
        nav.clearPanels()
        if (play) nav.play(server, item) else nav.open(server, item)
    }

    val people = (profiles as? Remote.Loaded)?.value
    val choosing = askWho && (profiles is Remote.Loading || profiles is Remote.Idle || (people != null && people.size > 1))
    LaunchedEffect(choosing) { if (askWho && !choosing) onAnswered() }

    WhileInFront(viewModel)
    val shown = nav.page
    val source = when (shown) {
        is TvPage.Library -> shown.source.server
        is TvPage.LiveTv -> shown.server
        is TvPage.Item -> shown.server
        is TvPage.Grid -> shown.server
        is TvPage.Person -> shown.server
        else -> null
    }
    val reach = rememberPageReach(viewModel, source?.machineIdentifier, home.server.machineIdentifier, shown.key)
    val waiting = reach.reaching
    var choosingServer by rememberSaveable { mutableStateOf(false) }
    LaunchedEffect(choosingServer) { viewModel.holdReaching(choosingServer) }
    SideEffect {
        nav.hasNotice = waiting != null && reach.lacks.whole == 0
        if (!nav.hasNotice) nav.onNotice = false
        if (waiting == null) choosingServer = false
    }
    val hasCopies = downloadedItems(home, viewModel).isNotEmpty()

    val layer = when {
        lightbox != null -> TvLayer.Photos
        top != null -> TvLayer.Panel
        nav.playerOpen -> TvLayer.Player
        nav.musicOpen -> TvLayer.Music
        nav.menuOpen -> TvLayer.Menu
        nav.onNotice && waiting != null -> TvLayer.Notice
        else -> TvLayer.Page
    }
    val step = nav.back()
    BackHandler(enabled = layer in setOf(TvLayer.Page, TvLayer.Menu) && step != BackStep.Exit) { nav.run(nav.back()) }

    if (choosing) {
        val asked = remember { TvFocus() }
        if (people == null) WaitingPage(viewModel, nav, "Finding who watches here", home.session.user, hasPanel = top != null) else TvProfilePicker(people, home.session.user.uuid, asked, active = top == null) { user ->
            when {
                user.uuid == home.session.user.uuid -> onAnswered()
                user.pinProtected -> nav.openPanel(TvPanel.ProfilePin(user))
                else -> {
                    onAnswered()
                    viewModel.switchProfile(user, null)
                }
            }
        }
    } else {
        val items = remember(shelves, pins, home.server) { menuItems(home.server, shelves, pins.sources) }
        Box(Modifier.fillMaxSize()) {
            TvBackdrop(stage)
            val hasDownloads = hasCopies && shown != TvPage.Downloads
            val openDownloads = {
                nav.onNotice = false
                nav.select(TvPage.Downloads)
            }
            val away = rememberTvAway(viewModel, reach, hasDownloads, onChoose = { choosingServer = true }, openDownloads)
            TvMenuFrame(nav, items, home.session.user, active?.nowPlaying?.takeIf { it.track == MediaTrack.Audio }?.title, isActive = layer == TvLayer.Menu) {
                CompositionLocalProvider(LocalStage provides { stage = it }, LocalTvAway provides away) { PageReachScope(reach) {
                    CurrentPage(viewModel, home, nav, layer == TvLayer.Page && !choosingServer)
                    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.TopEnd) {
                        TvReachNotice(
                            viewModel,
                            active = layer == TvLayer.Notice && !choosingServer,
                            hasDownloads = hasDownloads,
                            onChoose = { choosingServer = true },
                            onDownloads = openDownloads,
                            onLeave = { nav.onNotice = false },
                        )
                    }
                } }
            }
            if (nav.musicOpen) TvMusicPlayer(viewModel, nav, layer == TvLayer.Music)
            if (nav.playerOpen) TvPlayer(viewModel, nav, together, layer == TvLayer.Player)
        }
    }
    if (choosingServer && waiting != null) Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas)) { TvServerChoices(viewModel, waiting) { choosingServer = false } }
    if (top != null) {
        // Above the player's own Back, which would otherwise leave the video from inside its settings.
        BackHandler(enabled = layer == TvLayer.Panel, onBack = nav::popPanel)
        TvPanelHost(top, home, viewModel, nav, layer == TvLayer.Panel)
    }
    lightbox?.let { TvPhotoViewer(it, viewModel) }
}

/** The rail, and the menu over the page while it is open. */
@Composable
private fun TvMenuFrame(nav: TvNavigator, items: List<MenuItem>, user: PlexUser?, nowPlaying: String?, isActive: Boolean, page: @Composable () -> Unit) = ModalNavigationDrawer(
    drawerContent = {
        TvMenu(
            items,
            nav.root,
            user,
            nowPlaying,
            open = nav.menuOpen,
            active = isActive,
            nav.menuFocus,
            onSelect = nav::select,
            onProfile = { nav.openPanel(TvPanel.Account) },
            onNowPlaying = {
                nav.closeMenu()
                nav.musicOpen = true
            },
            onClose = nav::closeMenu,
        )
    },
    drawerState = rememberDrawerState(DrawerValue.Closed),
    scrimBrush = SolidColor(Multiplex.palette.canvas.copy(alpha = MultiplexTokens.Primitive.SheetScrimOpacity)),
    content = page,
)

/**
 * The app while its server has not answered: the same rail beside the skeleton of whichever page is
 * open. The menu and settings work already, and stay as they are once it answers.
 */
@Composable
private fun TvWaitingShell(viewModel: AppViewModel, nav: TvNavigator, label: String, user: PlexUser?) {
    val panel = nav.panels.lastOrNull()
    BackHandler(enabled = panel == null && nav.back() != BackStep.Exit) { nav.run(nav.back()) }
    WaitingPage(viewModel, nav, label, user, hasPanel = panel != null)
    if (panel != null) {
        BackHandler(onBack = nav::popPanel)
        TvPanelHost(panel, home = null, viewModel, nav, active = true)
    }
}

@Composable
private fun WaitingPage(viewModel: AppViewModel, nav: TvNavigator, label: String, user: PlexUser?, hasPanel: Boolean) {
    val isActive = !hasPanel && !nav.menuOpen
    TvMenuFrame(nav, remember { menuItems(null, emptyList(), emptyList()) }, user, nowPlaying = null, isActive = !hasPanel && nav.menuOpen) {
        when (val page = nav.page) {
            TvPage.Search -> TvSearchPage(home = null, viewModel, nav, isActive)
            TvPage.AllLibraries -> TvAllLibrariesPage(viewModel, nav, isActive)
            TvPage.Watchlist -> TvWatchlistPage(home = null, viewModel, nav, isActive)
            TvPage.Downloads -> TvDownloadsPage(home = null, viewModel, nav, isActive)
            else -> TvShelfPage(nav.focus(page), isActive, shelves = null, nav, viewModel, label = label, lead = CardShape.Still)
        }
    }
}

/** Time for a tuned channel to reach the player before the wait counts as over. */
private const val TUNE_SETTLE_MS = 2_000L

/** The page on top, fading in. What it was scrolled to is kept until it is left for good. */
@Composable
private fun CurrentPage(viewModel: AppViewModel, home: Home, nav: TvNavigator, active: Boolean) {
    val saved = rememberSaveableStateHolder()
    val page = nav.page
    // The first page takes the place of the launch screen or of its own skeleton, and is simply there.
    val visited = remember { mutableSetOf<String>() }
    val isFirst = visited.isEmpty()
    SideEffect { visited += page.key }
    key(page.key) {
        val shown = remember { Animatable(if (isFirst) 1f else 0f) }
        val fade = Multiplex.fadeSpec()
        LaunchedEffect(Unit) { shown.animateTo(1f, fade) }
        saved.SaveableStateProvider(page.key) {
            Box(Modifier.fillMaxSize().graphicsLayer { alpha = shown.value }) {
                when (page) {
                    TvPage.Home -> TvHomePage(home, viewModel, nav, active)
                    TvPage.Search -> TvSearchPage(home, viewModel, nav, active)
                    is TvPage.Library -> TvLibraryPage(page, viewModel, nav, active)
                    is TvPage.LiveTv -> TvLiveTvPage(page, viewModel, nav, active)
                    TvPage.AllLibraries -> TvAllLibrariesPage(viewModel, nav, active)
                    TvPage.Watchlist -> TvWatchlistPage(home, viewModel, nav, active)
                    TvPage.Downloads -> TvDownloadsPage(home, viewModel, nav, active)
                    is TvPage.Item -> TvItemPage(page, viewModel, nav, active)
                    is TvPage.Grid -> TvGridPage(page, viewModel, nav, active)
                    is TvPage.Person -> TvPersonPage(page, viewModel, nav, active)
                    TvPage.Lobby -> TvLobbyPage(home, viewModel, nav, active)
                }
            }
        }
    }
}
