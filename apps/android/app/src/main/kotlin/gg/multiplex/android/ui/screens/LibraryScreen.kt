package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.onPlaced
import androidx.compose.ui.layout.positionInParent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.LibraryBrowser
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.LibraryTab
import gg.multiplex.android.Remote
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.ui.LibraryTitle
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.ShelfSkeleton
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.TileSkeleton
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.MediaReport
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistType
import gg.multiplex.tokens.MultiplexTokens
import kotlin.math.roundToInt

/** The playlists shown with a library of [kind]: Movies and TV show video playlists, Music audio, Photos photo. */
fun sectionPlaylists(kind: MediaKind, playlists: Remote<List<Playlist>>): Remote<List<Playlist>> {
    val type = PlaylistType.forKind(kind)
    return if (playlists is Remote.Loaded) Remote.Loaded(playlists.value.filter { it.type == type }) else playlists
}

/** The open library: Live TV's guide, this device's downloads, or one Plex library on its current tab. */
@Composable
internal fun LibraryScreen(source: LibrarySource?, home: Home, viewModel: AppViewModel) {
    when (source) {
        null -> {
            val shelves by viewModel.shelves.collectAsStateWithLifecycle()
            if (shelves.any { it.libraries is Remote.Loading }) Shelves() else Message("No libraries on ${home.server.name} yet.")
        }
        LibrarySource.Downloads -> DownloadsGrid(home, viewModel)
        is LibrarySource.OnServer -> ServerScope(viewModel, source.server) {
            if (source.kind == MediaKind.LiveTv) LiveTvScreen(viewModel) else SectionScreen(source, viewModel)
        }
    }
}

/** The library's name, which opens the switcher, and its tabs beside it, or below it where large text needs the whole width. */
@Composable
internal fun LibraryBar(source: LibrarySource?, viewModel: AppViewModel, onSwitch: () -> Unit) {
    val spacing = Multiplex.spacing
    if (source == null) return
    val expanded = Multiplex.viewport.isExpanded
    val tabs = (source as? LibrarySource.OnServer)?.takeIf { it.kind != MediaKind.LiveTv }
    if (tabs != null && !expanded && Multiplex.largeText) {
        Column(Modifier.fillMaxWidth()) {
            LibraryTitle(source, onSwitch, Modifier.padding(start = spacing.half))
            SectionTabs(tabs, viewModel)
        }
        return
    }
    Row(Modifier.fillMaxWidth().padding(start = spacing.half), verticalAlignment = Alignment.CenterVertically) {
        LibraryTitle(source, onSwitch, if (tabs != null && !expanded) Modifier.widthIn(max = Multiplex.viewport.width * TITLE_FRACTION) else Modifier)
        if (tabs != null) SectionTabs(tabs, viewModel, Modifier.weight(1f))
    }
}

@Composable
private fun SectionTabs(source: LibrarySource.OnServer, viewModel: AppViewModel, modifier: Modifier = Modifier) {
    val browser = viewModel.catalog.library(source.server, source.section)
    val tab by browser.tab.collectAsStateWithLifecycle()
    LibraryTabs(tab, browser::open, modifier)
}

/** The title gives way to the tabs on phones; its full name is in the switcher. */
private const val TITLE_FRACTION = 0.36f

/** The five tabs, with a pill on the open one. They scroll, and keep it in view. */
@Composable
private fun LibraryTabs(selected: LibraryTab, onSelect: (LibraryTab) -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val scroll = rememberScrollState()
    val centers = remember { mutableStateMapOf<LibraryTab, Float>() }
    val center = centers[selected]
    LaunchedEffect(center, scroll.viewportSize) {
        if (center != null) scroll.animateScrollTo((center - scroll.viewportSize / 2f).roundToInt().coerceAtLeast(0))
    }
    Row(
        modifier.horizontalScroll(scroll).padding(horizontal = spacing.half).selectableGroup(),
        horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        LibraryTab.entries.forEach { tab ->
            val open = tab == selected
            Text(
                tab.label,
                style = MaterialTheme.typography.titleSmall,
                color = if (open) palette.textPrimary else palette.textSecondary,
                maxLines = 1,
                modifier = Modifier
                    .onPlaced { centers[tab] = it.positionInParent().x + it.size.width / 2f }
                    .clip(Multiplex.tileShape)
                    .then(if (open) Modifier.background(palette.surface3).border(1.dp, palette.surface4, Multiplex.tileShape) else Modifier)
                    .selectable(open, role = Role.Tab, onClick = { onSelect(tab) })
                    .padding(horizontal = spacing.half, vertical = spacing.half),
            )
        }
    }
}

@Composable
private fun SectionScreen(source: LibrarySource.OnServer, viewModel: AppViewModel) {
    val browser = remember(source.ref) { viewModel.catalog.library(source.server, source.section) }
    val tab by browser.tab.collectAsStateWithLifecycle()
    LaunchedEffect(browser, tab) { browser.reload() }
    when (tab) {
        LibraryTab.Recommended -> Recommended(browser, viewModel)
        LibraryTab.Library -> {
            val items by browser.items.collectAsStateWithLifecycle()
            PagedGrid(items, viewModel, empty = "Nothing in ${source.title} matches.") { LibraryControls(browser, items) }
        }
        LibraryTab.Collections -> {
            val collections by browser.collections.collectAsStateWithLifecycle()
            Posters(collections, "No collections in this library.", browser::reload, viewModel) { it.asItem() }
        }
        LibraryTab.Playlists -> {
            LaunchedEffect(source.server) { viewModel.loadPlaylists(source.server) }
            val all by viewModel.playlists.collectAsStateWithLifecycle()
            val playlists = sectionPlaylists(source.kind, all[source.server.machineIdentifier] ?: Remote.Loading)
            Posters(playlists, "No playlists in this library.", { viewModel.loadPlaylists(source.server) }, viewModel) { it.asItem() }
        }
        LibraryTab.Categories -> {
            val categories by browser.categories.collectAsStateWithLifecycle()
            Categories(categories, browser)
        }
    }
}

@Composable
internal fun Shelves() {
    Column(Modifier.fillMaxSize().padding(screenPadding(horizontal = 0.dp)), verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter)) {
        repeat(2) { ShelfSkeleton("Loading libraries") }
    }
}

@Composable
private fun Recommended(browser: LibraryBrowser, viewModel: AppViewModel) {
    val hubs by browser.hubs.collectAsStateWithLifecycle()
    when (val h = hubs) {
        Remote.Idle, Remote.Loading -> Shelves()
        is Remote.Failed -> Message(h.error, onRetry = browser::reload) { Shelves() }
        is Remote.Loaded -> if (h.value.isEmpty()) {
            Message("Nothing to recommend in ${browser.section.title} yet.")
        } else {
            LazyColumn(Modifier.fillMaxSize(), contentPadding = screenPadding(horizontal = 0.dp), verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter + Multiplex.spacing.half)) {
                hubShelves(h.value) { HubShelf(it, viewModel) }
            }
        }
    }
}

/** Collections and playlists: a grid of what opens as a page of its own. */
@Composable
private fun <T> Posters(remote: Remote<List<T>>, empty: String, onRetry: () -> Unit, viewModel: AppViewModel, asItem: (T) -> MediaItem) {
    val width = gridTileWidth()
    val skeleton = @Composable { PosterGrid { items(PLACEHOLDERS) { TileSkeleton(width) } } }
    when (remote) {
        Remote.Idle, Remote.Loading -> skeleton()
        is Remote.Failed -> Message(remote.error, onRetry, skeleton)
        is Remote.Loaded -> if (remote.value.isEmpty()) {
            Message(empty)
        } else {
            PosterGrid { items(remote.value.map(asItem), key = { it.ratingKey }) { ItemTile(it, viewModel, width = width) } }
        }
    }
}

private const val PLACEHOLDERS = 4

/** Genres as wide art tiles; each opens the Library tab filtered to it. */
@Composable
private fun Categories(remote: Remote<List<LibraryCategory>>, browser: LibraryBrowser) {
    val spacing = Multiplex.spacing
    if (remote is Remote.Failed && !isSaid(remote.error)) return Message(remote.error.message, onRetry = browser::reload)
    if (remote is Remote.Loaded && remote.value.isEmpty()) return Message("No categories in this library.")
    LazyVerticalGrid(
        GridCells.Fixed(if (Multiplex.viewport.isExpanded) 3 else 1),
        Modifier.fillMaxSize(),
        contentPadding = screenPadding(),
        horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
        verticalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
    ) {
        if (remote is Remote.Loaded) {
            items(remote.value, key = { it.key }) { CategoryTile(it) { browser.open(it) } }
        } else {
            items(PLACEHOLDERS) { Skeleton(Modifier.fillMaxWidth().aspectRatio(MultiplexTokens.Primitive.TileStill.ratio)) }
        }
    }
}

/** How far a category's art dims, so its white name reads over any of it. */
private const val CATEGORY_SCRIM = 0.45f

@Composable
private fun CategoryTile(category: LibraryCategory, onClick: () -> Unit) {
    val scrim = Multiplex.darkPalette
    val aspect = MultiplexTokens.Primitive.TileStill
    val width = Multiplex.viewport.width / if (Multiplex.viewport.isExpanded) 3 else 1
    val url = category.thumb?.let { path -> with(LocalDensity.current) { LocalImages.current.url(path, width.toPx(), (width / aspect.ratio).toPx()) } }
    Box(Modifier.fillMaxWidth().aspectRatio(aspect.ratio).clip(Multiplex.tileShape).background(Multiplex.palette.surface3).clickable(role = Role.Button, onClick = onClick), contentAlignment = Alignment.Center) {
        MultiplexArtwork(url, aspect, contentDescription = null, modifier = Modifier.matchParentSize())
        Box(Modifier.matchParentSize().background(scrim.canvas.copy(alpha = CATEGORY_SCRIM)))
        Text(category.title, style = MaterialTheme.typography.titleLarge, color = scrim.textPrimary, textAlign = TextAlign.Center, modifier = Modifier.padding(horizontal = Multiplex.spacing.half))
    }
}

/** A finished download: the server it came from, and what its file takes on this device. */
internal data class LocalCopy(val server: VerifiedServer, val item: MediaItem, val bytes: Long) {
    /** What stands under its title: the year, or the episode, and the size. */
    val lines: List<String> get() = MediaFacts.cardLines(item).let { it.dropLast(1) + (it.takeLast(1) + MediaReport.fileSize(bytes)).joinToString(" · ") }
}

/** This profile's finished downloads from every connected server. */
@Composable
internal fun downloadedItems(home: Home, viewModel: AppViewModel): List<LocalCopy> {
    val states by viewModel.downloads.collectAsStateWithLifecycle()
    return remember(states, home.servers) {
        DownloadManager.completed(states, home.session.user.uuid).mapNotNull { copy ->
            home.servers.firstOrNull { it.machineIdentifier == copy.record.key.serverMachineId }?.let { LocalCopy(it, copy.item, copy.file.length()) }
        }
    }
}

/** What is on its way, then the finished downloads; they play from the copy on this device. */
@Composable
private fun DownloadsGrid(home: Home, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val width = gridTileWidth()
    val copies = downloadedItems(home, viewModel)
    val unfinished = unfinishedDownloads(home, viewModel)
    if (copies.isEmpty() && unfinished.isEmpty()) return Message("Nothing downloaded yet. Choose Download in a movie or episode's menu to keep it on this device.")
    PosterGrid {
        items(unfinished, key = { (ticket, _) -> "unfinished/${ticket.key}" }) { (ticket, state) ->
            ServerScope(viewModel, home.servers.firstOrNull { it.machineIdentifier == ticket.key.serverMachineId } ?: storedServer(ticket.record)) {
                UnfinishedDownload(ticket, state, width, onResume = { viewModel.retryDownload(ticket) }, onCancel = { viewModel.cancelDownload(ticket.key) })
            }
        }
        items(copies, key = { "${it.server.machineIdentifier}/${it.item.ratingKey}" }) { copy ->
            ServerScope(viewModel, copy.server) { ItemTile(copy.item, viewModel, width = width, lines = copy.lines, onClick = { nav.play(copy.server, copy.item) }) }
        }
    }
}
