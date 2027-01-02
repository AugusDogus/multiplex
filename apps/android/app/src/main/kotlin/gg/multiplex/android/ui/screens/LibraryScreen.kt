package gg.multiplex.android.ui.screens

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.VectorConverter
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.lazy.rememberLazyListState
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
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.onPlaced
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.layout.positionInParent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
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
import gg.multiplex.android.ui.LocalTitleScroll
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.TitleFollows
import gg.multiplex.android.ui.TitleSkeleton
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.ShelvesSkeleton
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.StayAtStart
import gg.multiplex.android.ui.primitives.TileSkeleton
import gg.multiplex.android.ui.primitives.shelfGap
import gg.multiplex.android.ui.primitives.tilesPastEdge
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryCategory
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
            if (shelves.any { it.libraries is Remote.Loading }) Shelves("Loading libraries") else Message("No libraries on ${home.server.name} yet.")
        }
        LibrarySource.Downloads -> DownloadsGrid(home, viewModel)
        is LibrarySource.OnServer -> ServerScope(viewModel, source.server) {
            if (source.kind == MediaKind.LiveTv) LiveTvScreen(viewModel) else SectionScreen(source, viewModel)
        }
    }
}

/** The library's name, which opens the switcher, over its tabs. Without a [source] yet it has the shape of both. */
@Composable
internal fun LibraryBar(source: LibrarySource?, viewModel: AppViewModel, onSwitch: () -> Unit) {
    val title = LocalTitleScroll.current
    val named = Modifier.onSizeChanged { title.height = it.height }.graphicsLayer { alpha = 1f + title.shift() / title.height.coerceAtLeast(1) }
    Column(Modifier.fillMaxWidth()) {
        if (source == null) {
            TitleSkeleton(named)
            TabsSkeleton()
        } else {
            LibraryTitle(source, onSwitch, named)
            if (source is LibrarySource.OnServer && source.kind != MediaKind.LiveTv) SectionTabs(source, viewModel) else Spacer(Modifier.height(Multiplex.spacing.half))
        }
    }
}

@Composable
private fun SectionTabs(source: LibrarySource.OnServer, viewModel: AppViewModel) {
    val browser = viewModel.catalog.library(source.server, source.section)
    val tab by browser.tab.collectAsStateWithLifecycle()
    LibraryTabs(tab, browser::open)
}

private val TabHeight = 48.dp

/** The line under the open tab. */
private val TabLine = 3.dp

/** How far the words of a tab are from the next one's, on either side. */
private val tabMargin: Dp @Composable get() = Multiplex.spacing.half

/** The five tabs as plain words, the open one bright with a line under it that slides along. They scroll, and keep it in view. */
@Composable
internal fun LibraryTabs(selected: LibraryTab, onSelect: (LibraryTab) -> Unit) {
    val palette = Multiplex.palette
    val scroll = rememberScrollState()
    // Where the words of each tab start, and how wide they are.
    val places = remember { mutableStateMapOf<LibraryTab, Offset>() }
    val place = places[selected]
    val line = remember { Animatable(Offset.Zero, Offset.VectorConverter) }
    val slide = Multiplex.liftSpec<Offset>()
    LaunchedEffect(place) { if (place != null) if (line.value.y == 0f) line.snapTo(place) else line.animateTo(place, slide) }
    LaunchedEffect(place, scroll.viewportSize) {
        if (place != null) scroll.animateScrollTo((place.x + place.y / 2 - scroll.viewportSize / 2f).roundToInt().coerceAtLeast(0))
    }
    Row(
        Modifier.horizontalScroll(scroll).padding(horizontal = Multiplex.spacing.gutter - tabMargin).drawBehind {
            val (start, width) = line.value
            val radius = CornerRadius(TabLine.toPx())
            val words = Rect(start, size.height - TabLine.toPx(), start + width, size.height)
            drawPath(Path().apply { addRoundRect(RoundRect(words, topLeft = radius, topRight = radius)) }, palette.textPrimary)
        }.selectableGroup(),
    ) {
        LibraryTab.entries.forEach { tab ->
            val open = tab == selected
            Box(
                Modifier.clip(Multiplex.tileShape).selectable(open, role = Role.Tab, onClick = { onSelect(tab) }).heightIn(min = TabHeight)
                    .padding(horizontal = tabMargin).onPlaced { places[tab] = Offset(it.positionInParent().x, it.size.width.toFloat()) },
                contentAlignment = Alignment.Center,
            ) { Text(tab.label, style = MaterialTheme.typography.titleSmall, color = if (open) palette.textPrimary else palette.textTertiary, maxLines = 1) }
        }
    }
}

@Composable
private fun TabsSkeleton() = Row(Modifier.horizontalScroll(rememberScrollState(), enabled = false).padding(horizontal = Multiplex.spacing.gutter).clearAndSetSemantics {}, Arrangement.spacedBy(tabMargin * 2)) {
    LibraryTab.entries.forEach { tab ->
        Box(Modifier.heightIn(min = TabHeight), contentAlignment = Alignment.Center) {
            Box {
                Text(tab.label, Modifier.alpha(0f), style = MaterialTheme.typography.titleSmall, maxLines = 1)
                Skeleton(Modifier.matchParentSize())
            }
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
internal fun Shelves(label: String) = ShelvesSkeleton(label, Modifier.fillMaxSize().padding(top = LocalChromePadding.current.calculateTopPadding()))

@Composable
private fun Recommended(browser: LibraryBrowser, viewModel: AppViewModel) {
    val hubs by browser.hubs.collectAsStateWithLifecycle()
    val skeleton = @Composable { Shelves("Loading ${browser.section.title}") }
    when (val h = hubs) {
        Remote.Idle, Remote.Loading -> skeleton()
        is Remote.Failed -> Message(h.error, onRetry = browser::reload, skeleton)
        is Remote.Loaded -> if (h.value.isEmpty()) {
            Message("Nothing to recommend in ${browser.section.title} yet.")
        } else {
            val list = rememberLazyListState()
            TitleFollows(list)
            StayAtStart(list, h.value.first().run { hubIdentifier ?: title })
            LazyColumn(Modifier.fillMaxSize(), list, contentPadding = screenPadding(horizontal = 0.dp), verticalArrangement = Arrangement.spacedBy(shelfGap)) {
                hubShelves(h.value) { HubShelf(it, viewModel) }
            }
        }
    }
}

/** Collections and playlists: a grid of what opens as a page of its own. */
@Composable
private fun <T> Posters(remote: Remote<List<T>>, empty: String, onRetry: () -> Unit, viewModel: AppViewModel, asItem: (T) -> MediaItem) {
    val width = gridTileWidth()
    val tiles = gridSkeletonTiles()
    val skeleton = @Composable { PosterGrid(isWaiting = true) { items(tiles) { TileSkeleton(width) } } }
    when (remote) {
        Remote.Idle, Remote.Loading -> skeleton()
        is Remote.Failed -> Message(remote.error, onRetry, skeleton)
        is Remote.Loaded -> if (remote.value.isEmpty()) {
            Message(empty)
        } else {
            val shown = remote.value.map(asItem)
            PosterGrid(first = shown.first().ratingKey) { items(shown, key = { it.ratingKey }) { ItemTile(it, viewModel, width = width) } }
        }
    }
}

/** Genres as wide art tiles; each opens the Library tab filtered to it. */
@Composable
private fun Categories(remote: Remote<List<LibraryCategory>>, browser: LibraryBrowser) {
    val spacing = Multiplex.spacing
    if (remote is Remote.Loaded && remote.value.isEmpty()) return Message("No categories in this library.")
    val columns = if (Multiplex.viewport.isExpanded) 3 else 1
    val tiles = tilesPastEdge(columns, Multiplex.viewport.width / columns, MultiplexTokens.Primitive.TileStill)
    val grid = @Composable {
        val state = rememberLazyGridState()
        TitleFollows(state)
        LazyVerticalGrid(
            GridCells.Fixed(columns),
            Modifier.fillMaxSize(),
            state,
            userScrollEnabled = remote is Remote.Loaded,
            contentPadding = screenPadding(),
            horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
            verticalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
        ) {
            if (remote is Remote.Loaded) {
                items(remote.value, key = { it.key }) { CategoryTile(it) { browser.open(it) } }
            } else {
                items(tiles) { Skeleton(Modifier.fillMaxWidth().aspectRatio(MultiplexTokens.Primitive.TileStill.ratio)) }
            }
        }
    }
    if (remote is Remote.Failed) Message(remote.error, browser::reload, grid) else grid()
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
    val lines: List<String> get() = linesWith(item, MediaReport.fileSize(bytes))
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
    PosterGrid(first = unfinished.firstOrNull()?.let { (ticket, _) -> "unfinished/${ticket.key}" } ?: copies.firstOrNull()?.let { "${it.server.machineIdentifier}/${it.item.ratingKey}" }) {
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
