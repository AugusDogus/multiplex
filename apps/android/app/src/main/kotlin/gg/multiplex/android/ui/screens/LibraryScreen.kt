package gg.multiplex.android.ui.screens

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.VectorConverter
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.indication
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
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
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.ripple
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
import androidx.compose.ui.layout.onPlaced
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
import gg.multiplex.android.PagedItems
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.LibraryTitle
import gg.multiplex.android.ui.Navigator
import gg.multiplex.android.ui.PlaceBar
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.TitleFollows
import gg.multiplex.android.ui.TitleSkeleton
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.PullToRefresh
import gg.multiplex.android.ui.primitives.ShelvesSkeleton
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.StayAtStart
import gg.multiplex.android.ui.primitives.rememberListAhead
import gg.multiplex.android.ui.primitives.rememberSettled
import gg.multiplex.android.ui.primitives.shelfGap
import gg.multiplex.android.ui.primitives.tilesPastEdge
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistType
import gg.multiplex.tokens.MultiplexTokens
import kotlin.math.roundToInt

/** The playlists shown with a library of [kind]: Movies and TV show video playlists, Music audio, Photos photo. */
fun sectionPlaylists(kind: MediaKind, playlists: Remote<List<Playlist>>): Remote<List<Playlist>> {
    val type = PlaylistType.forKind(kind)
    return if (playlists is Remote.Loaded) Remote.Loaded(playlists.value.filter { it.type == type }) else playlists
}

/** One Plex library on its current tab. */
@Composable
internal fun LibraryScreen(source: LibrarySource.OnServer?, home: Home, viewModel: AppViewModel) {
    if (source != null) return ServerScope(viewModel, source.server) { SectionScreen(source, viewModel) }
    val shelves by viewModel.shelves.collectAsStateWithLifecycle()
    if (shelves.any { it.libraries is Remote.Loading }) Shelves("Loading libraries") else Message("No libraries on ${home.server.name} yet.")
}

/** The library's name, which opens the switcher, beside the tools and over its tabs. Without a [source] yet it has the shape of both. */
@Composable
internal fun LibraryBar(nav: Navigator, user: PlexUser?, source: LibrarySource.OnServer?, viewModel: AppViewModel) = Column(Modifier.fillMaxWidth()) {
    PlaceBar(nav, user) { if (source == null) TitleSkeleton() else LibraryTitle(source.title, source.place, "library", onClick = { nav.switcherOpen = true }) }
    if (source == null) TabsSkeleton() else SectionTabs(source, viewModel)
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

/** How tall the ground of a pressed tab is, which leaves air to the line under the open one. */
private val TabGround = 32.dp

/** Half of the air between the grounds of two tabs. */
private val TabGap = 3.dp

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
            val press = remember { MutableInteractionSource() }
            val margin = with(LocalDensity.current) { tabMargin.toPx() }
            // All of it takes the finger, and only the ground inside shows it.
            Box(
                Modifier.selectable(open, press, indication = null, role = Role.Tab, onClick = { onSelect(tab) }).heightIn(min = TabHeight)
                    .onPlaced { places[tab] = Offset(it.positionInParent().x + margin, it.size.width - margin * 2) },
                contentAlignment = Alignment.Center,
            ) {
                Box(Modifier.padding(horizontal = TabGap).clip(Multiplex.tileShape).indication(press, ripple()).heightIn(min = TabGround).padding(horizontal = tabMargin - TabGap), contentAlignment = Alignment.Center) {
                    Text(tab.label, style = MaterialTheme.typography.titleSmall, color = if (open) palette.textPrimary else palette.textTertiary, maxLines = 1)
                }
            }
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
    PullToRefresh(
        LocalChromePadding.current.calculateTopPadding(),
        onRefresh = { if (tab == LibraryTab.Playlists) viewModel.loadPlaylists(source.server, again = true)?.join() else browser.refreshTab() },
    ) { SectionTab(tab, source, browser, viewModel) }
}

@Composable
private fun SectionTab(tab: LibraryTab, source: LibrarySource.OnServer, browser: LibraryBrowser, viewModel: AppViewModel) {
    when (tab) {
        LibraryTab.Recommended -> Recommended(browser, viewModel)
        LibraryTab.Library -> TitleGrid(browser, viewModel, empty = "Nothing in ${source.title} matches.") { LibraryControls(browser, it) }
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

/** The titles [browser] lists, which the handle goes through by their letter or date. */
@Composable
internal fun TitleGrid(browser: LibraryBrowser, viewModel: AppViewModel, empty: String, controls: @Composable (PagedItems) -> Unit) {
    val items by browser.items.collectAsStateWithLifecycle()
    val query by browser.query.collectAsStateWithLifecycle()
    val letters by browser.letters.collectAsStateWithLifecycle()
    LaunchedEffect(browser, query) { browser.loadLetters(backwards = true) }
    PagedGrid(items, viewModel, empty, query.sort, letters) { controls(items) }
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
            val list = rememberListAhead()
            TitleFollows(list)
            val rows = rememberSettled(remember(h.value) { keyed(h.value) }, list, key = { (key, _) -> key })
            StayAtStart(list, rows.first().first)
            LazyColumn(Modifier.fillMaxSize(), list, contentPadding = screenPadding(horizontal = 0.dp), verticalArrangement = Arrangement.spacedBy(shelfGap)) {
                hubShelves(rows) { HubShelf(it, viewModel) }
            }
        }
    }
}

/** Collections and playlists: a grid of what opens as a page of its own. */
@Composable
private fun <T> Posters(remote: Remote<List<T>>, empty: String, onRetry: () -> Unit, viewModel: AppViewModel, asItem: (T) -> MediaItem) {
    val width = gridTileWidth()
    when (remote) {
        Remote.Idle, Remote.Loading -> PosterSkeletons()
        is Remote.Failed -> Message(remote.error, onRetry) { PosterSkeletons() }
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
