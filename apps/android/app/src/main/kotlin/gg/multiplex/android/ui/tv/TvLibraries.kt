package gg.multiplex.android.ui.tv

import androidx.activity.compose.BackHandler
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
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.PushPin
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.LocalNetwork
import gg.multiplex.android.Remote
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.Watchlist
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.screens.LocalCopy
import gg.multiplex.android.ui.screens.WATCHLIST
import gg.multiplex.android.ui.screens.applied
import gg.multiplex.android.ui.screens.downloadedItems
import gg.multiplex.android.ui.screens.storedServer
import gg.multiplex.android.ui.screens.unfinishedDownloads
import gg.multiplex.android.ui.screens.watchlistShelf
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.offline.DownloadTicket

private const val LIBRARIES_ACROSS = 4

/** The focus rows of every server's libraries, and the way to try one that did not answer again. */
internal fun libraryRows(shelves: List<ServerShelf>, homeBlocked: Boolean): List<FocusRow> = shelves.flatMap { shelf ->
    when (val libraries = shelf.libraries) {
        is Remote.Loaded -> libraries.value.map { it.ref.saved }.chunked(LIBRARIES_ACROSS).mapIndexed { index, line -> FocusRow("${shelf.id}:$index", line, line = true) }
        is Remote.Failed -> listOf(FocusRow("${shelf.id}:retry", listOfNotNull("retry", "allow".takeIf { homeBlocked }), line = true))
        else -> emptyList()
    }
}

/** Every library on every server. A long press pins one to the menu, here and in every Plex app. */
@Composable
internal fun TvAllLibrariesPage(viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val shelves by viewModel.shelves.collectAsStateWithLifecycle()
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val homeBlocked by viewModel.homeBlocked.collectAsStateWithLifecycle()
    val rows = libraryRows(shelves, homeBlocked)
    val focus = nav.focus(TvPage.AllLibraries)
    val libraries = ServerShelf.libraries(shelves)
    val library = lastFocused(focus) { spot -> libraries.firstOrNull { it.ref.saved == spot.item } } ?: libraries.firstOrNull()
    // The libraries have a ground of their own. Why a server does not answer stands on the picture.
    OnStage(library?.let { TvStage(it.server, it.title, art = it.section.picture) }, namesFrom = Tv.px(0).takeIf { shelves.any { it.libraries is Remote.Failed } })
    TvFocusScope(focus, rows.ifEmpty { SkeletonRows }, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        PageTitle("All Libraries")
        Box(Modifier.fillMaxSize().padding(top = gridTop)) {
            if (rows.isEmpty()) {
                TvSkeletonRows(Tv.action + Tv.gap, Modifier.padding(start = Tv.inset, top = shelfHeader + Tv.half)) { line ->
                    Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap)) {
                        repeat(LIBRARIES_ACROSS) { index ->
                            val size = Modifier.size(gridCardWidth(LIBRARIES_ACROSS, Tv.safeX), Tv.action + Tv.gap)
                            if (line == 0 && index == 0) TvPlaceholder(FocusSpot(SKELETON, "0"), "Loading libraries", size) else Skeleton(size)
                        }
                    }
                }
                return@Box
            }
            // Server names ride along with their first line, so scrolling to a line shows whose it is.
            TvColumn(rows.map { it.key }, rest = shelfHeader + Tv.half, top = Tv.half) {
                shelves.forEach { shelf ->
                    val libraries = shelf.libraries
                    if (libraries is Remote.Loading || libraries is Remote.Idle) item(key = shelf.id) { ServerName(shelf.name) { BusySpinner(Modifier.size(Tv.gap).semantics { contentDescription = "Connecting to ${shelf.name}" }) } }
                    if (libraries is Remote.Failed) {
                        item(key = "${shelf.id}:retry") {
                            Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
                                ServerName(shelf.name)
                                Row(Modifier.padding(start = Tv.inset), Arrangement.spacedBy(Tv.gap), Alignment.CenterVertically) {
                                    TvButton(FocusSpot("${shelf.id}:retry", "retry"), "Try Again", { viewModel.retryShelf(shelf.id) })
                                    if (homeBlocked) TvButton(FocusSpot("${shelf.id}:retry", "allow"), LocalNetwork.ALLOW, viewModel::allowHome)
                                    Text(LocalNetwork.silence(shelf.name, homeBlocked), style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary)
                                }
                            }
                        }
                    }
                    if (libraries is Remote.Loaded) {
                        libraries.value.chunked(LIBRARIES_ACROSS).forEachIndexed { index, line ->
                            item(key = "${shelf.id}:$index") {
                                Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
                                    if (index == 0) ServerName(shelf.name)
                                    Row(Modifier.padding(start = Tv.inset), Arrangement.spacedBy(Tv.gap)) {
                                        line.forEach { source ->
                                            LibraryTile(FocusSpot("${shelf.id}:$index", source.ref.saved), source, pinned = source.pin?.let { pins.isPinned(it.identity) } == true, onOpen = { nav.push(libraryPage(source)) }) { nav.openPanel(TvPanel.LibraryOptions(source)) }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun ServerName(name: String, trailing: @Composable () -> Unit = {}) {
    Row(Modifier.padding(start = Tv.inset).height(Tv.railItem), Arrangement.spacedBy(Tv.half), Alignment.CenterVertically) {
        Text(name, style = MaterialTheme.typography.titleMedium, color = Multiplex.palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        trailing()
    }
}

@Composable
private fun LibraryTile(spot: FocusSpot, source: LibrarySource.OnServer, pinned: Boolean, onOpen: () -> Unit, onOptions: () -> Unit) {
    TvPressable(spot, onOpen, Modifier.width(gridCardWidth(LIBRARIES_ACROSS, Tv.safeX)).onMenuKey(onOptions), shape = Tv.panelShape, container = Multiplex.palette.surface2, onLongClick = onOptions) {
        Row(Modifier.fillMaxWidth().height(Tv.action + Tv.gap).padding(horizontal = Tv.gap), Arrangement.spacedBy(Tv.half + Tv.quarter), Alignment.CenterVertically) {
            Icon(libraryIcon(source.kind), null, Modifier.size(Tv.gap + Tv.quarter))
            Text(source.title, Modifier.weight(1f), style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (pinned) Icon(Icons.Default.PushPin, "Pinned", Modifier.size(Tv.gap - Tv.quarter), tint = LocalContentColor.current)
        }
    }
}

/** The Watchlist as cards. What this server has of a title only decides what its card opens. */
internal fun watchlistCards(watchlist: List<WatchlistItem>, home: Home): List<TvCardModel> =
    watchlist.map { TvCardModel.Listed(home.server, it, Watchlist.match(it, home.libraries)) }

@Composable
internal fun TvWatchlistPage(home: Home?, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val loaded by viewModel.watchlist.collectAsStateWithLifecycle()
    val grid = remember(loaded, home?.libraries) { TvGridModel.of(home?.let { watchlistCards(watchlistShelf(loaded), it) }.orEmpty()) }
    val focus = nav.focus(TvPage.Watchlist)
    val isHere = home != null && (loaded is Remote.Loaded || loaded is Remote.Failed)
    OnStage(grid, focus)
    TvFocusScope(focus, grid.rows.ifEmpty { if (isHere) MessageRows else SkeletonRows }, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        PageTitle(WATCHLIST, grid.lines.sumOf { it.cards.size }.takeIf { it > 0 }?.let(MediaFormat::itemCount))
        Box(Modifier.fillMaxSize().padding(top = gridTop)) {
            val failed = (loaded as? Remote.Failed)?.error
            when {
                !isHere -> GridSkeleton("Loading your Watchlist", Tv.safeX)
                failed != null -> TvMessage(failed.message, viewModel::retryWatchlist)
                grid.lines.isEmpty() -> TvMessage("Nothing on your Watchlist yet. Choose Watchlist on a movie or show to keep it here.", { nav.select(TvPage.Home) }, action = "Go to Home")
                else -> TvGridColumn(grid.lines.map { it.key }) { gridLines(grid, { Tv.safeX }, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions) }
            }
        }
    }
}

/** What is on its way, then the finished copies. */
internal fun downloadCards(unfinished: List<Pair<DownloadTicket, DownloadState>>, copies: List<LocalCopy>, servers: List<VerifiedServer>): List<TvCardModel> =
    unfinished.map { (ticket, state) -> TvCardModel.Unfinished(servers.firstOrNull { it.machineIdentifier == ticket.key.serverMachineId }, ticket, state) } +
        copies.map { TvCardModel.Title(it.server, it.item, captions = it.lines, key = "${it.server.machineIdentifier}/${it.item.ratingKey}") }

@Composable
internal fun TvDownloadsPage(home: Home?, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    if (home == null) return TvFocusScope(nav.focus(TvPage.Downloads), SkeletonRows, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        PageTitle("Downloads", "On this device")
        Box(Modifier.fillMaxSize().padding(top = gridTop)) { GridSkeleton("Loading downloads", Tv.safeX) }
    }
    val copies = downloadedItems(home, viewModel)
    val unfinished = unfinishedDownloads(home, viewModel)
    val grid = remember(copies, unfinished, home.servers) { TvGridModel.of(downloadCards(unfinished, copies, home.servers)) }
    val focus = nav.focus(TvPage.Downloads)
    OnStage(grid, focus)
    TvFocusScope(focus, grid.rows.ifEmpty { MessageRows }, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        PageTitle("Downloads", "On this device")
        Box(Modifier.fillMaxSize().padding(top = gridTop)) {
            if (grid.lines.isEmpty()) return@Box TvMessage("Nothing downloaded yet. Choose Download in a movie or episode's options to keep it on this device.", { nav.select(TvPage.Home) }, action = "Go to Home")
            TvGridColumn(grid.lines.map { it.key }) {
                gridLines(grid, { Tv.safeX }, onOpen = { card -> if (card is TvCardModel.Title) nav.play(card.server, card.item) else nav.openCard(card, viewModel) }, onOptions = nav::openOptions)
            }
        }
    }
}

/** This profile's copies when no server can be reached. */
@Composable
internal fun TvOfflineLibrary(copies: List<DownloadState.Done>, viewModel: AppViewModel, active: Boolean, onPlay: (DownloadState.Done) -> Unit, onBack: () -> Unit) {
    val progress by viewModel.offlineProgress.collectAsStateWithLifecycle()
    val focus = remember { TvFocus() }
    BackHandler(enabled = active, onBack = onBack)
    val grid = remember(copies, progress) { TvGridModel.of(downloadCards(emptyList(), copies.map { LocalCopy(storedServer(it.record), progress.applied(it), it.file.length()) }, emptyList())) }
    fun play(card: TvCardModel) {
        copies.firstOrNull { it.item.ratingKey == (card as? TvCardModel.Title)?.item?.ratingKey && it.record.key.serverMachineId == card.server?.machineIdentifier }?.let(onPlay)
    }
    TvFocusScope(focus, grid.rows, active, Modifier.fillMaxSize()) {
        PageTitle("Offline Downloads")
        Box(Modifier.fillMaxSize().padding(top = gridTop)) {
            TvGridColumn(grid.lines.map { it.key }) { gridLines(grid, { Tv.safeX }, onOpen = ::play, onOptions = ::play) }
        }
    }
}
