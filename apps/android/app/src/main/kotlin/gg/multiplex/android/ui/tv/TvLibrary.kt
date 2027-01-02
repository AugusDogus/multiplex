package gg.multiplex.android.ui.tv

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ArrowDownward
import androidx.compose.material.icons.filled.ArrowUpward
import androidx.compose.material.icons.filled.FilterList
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LibraryBrowser
import gg.multiplex.android.LibraryTab
import gg.multiplex.android.PagedItems
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.SkeletonText
import gg.multiplex.android.ui.screens.sectionPlaylists
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.BrowseType
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.LetterIndex
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.LibraryQuery
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Playlist
import kotlinx.coroutines.launch

/** The tabs of a library that have something in them. One still loading waits, unless it is [open]; one that failed stays, so it can be tried again. */
internal fun libraryTabs(hubs: Remote<List<Hub>>, collections: Remote<List<MediaCollection>>, playlists: Remote<List<Playlist>>, categories: Remote<List<LibraryCategory>>, open: LibraryTab? = null): List<LibraryTab> = LibraryTab.entries.filter { tab ->
    fun <T> holds(remote: Remote<List<T>>): Boolean = remote is Remote.Failed || (remote is Remote.Loading && tab == open) || (remote is Remote.Loaded && remote.value.isNotEmpty())
    when (tab) {
        LibraryTab.Recommended -> hubs !is Remote.Loaded || hubs.value.isNotEmpty()
        LibraryTab.Library -> true
        LibraryTab.Collections -> holds(collections)
        LibraryTab.Playlists -> holds(playlists)
        LibraryTab.Categories -> holds(categories)
    }
}

/** The type the listing is showing, among those the server offers. */
internal fun shownType(types: List<BrowseType>, query: LibraryQuery): BrowseType? = types.firstOrNull { it.number == query.type } ?: types.firstOrNull { it.active } ?: types.firstOrNull()

@Composable
internal fun TvLibraryPage(page: TvPage.Library, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val source = page.source
    val server = source.server
    val browser = remember(page.key) { viewModel.catalog.library(server, source.section) }
    val focus = nav.focus(page)
    val tab by browser.tab.collectAsStateWithLifecycle()
    val hubs by browser.hubs.collectAsStateWithLifecycle()
    val collections by browser.collections.collectAsStateWithLifecycle()
    val categories by browser.categories.collectAsStateWithLifecycle()
    val all by viewModel.playlists.collectAsStateWithLifecycle()
    val playlists = sectionPlaylists(source.kind, all[server.machineIdentifier] ?: Remote.Loading)
    LaunchedEffect(browser) {
        browser.loadAll()
        viewModel.loadPlaylists(server)
    }
    LaunchedEffect(browser, tab) {
        browser.reload()
        // The tabs follow a tab opened any other way, as a category does.
        focus.remember(FocusSpot(TABS, tab.name))
    }
    val shown = libraryTabs(hubs, collections, playlists, categories, open = tab)
    LaunchedEffect(shown, tab) { if (tab !in shown) browser.open(LibraryTab.Library) }
    val tabs = TvTabSet(shown.map { TvTab(it.name, it.label) }, tab.name, source.title) { name -> LibraryTab.entries.firstOrNull { it.name == name }?.let(browser::open) }

    when (tab) {
        LibraryTab.Recommended -> {
            val loaded = hubs
            TvShelfPage(
                focus,
                active,
                shelves = if (loaded is Remote.Loaded) remember(loaded) { hubShelves(loaded.value, server, prefix = "recommended:") } else emptyList<TvShelf>().takeIf { loaded is Remote.Failed },
                nav,
                viewModel,
                tabs,
                empty = "Nothing to recommend in ${source.title} yet.",
                onRetry = browser::reload.takeIf { loaded is Remote.Failed },
                error = (loaded as? Remote.Failed)?.error,
            )
        }
        LibraryTab.Library -> Browse(page, browser, viewModel, nav, focus, active, tabs)
        LibraryTab.Collections -> TileGrid(collections, server, "collection", viewModel, nav, focus, active, tabs, browser::reload) { it.asItem() }
        LibraryTab.Playlists -> TileGrid(playlists, server, "playlist", viewModel, nav, focus, active, tabs, { viewModel.loadPlaylists(server) }) { it.asItem() }
        LibraryTab.Categories -> Categories(categories, server, browser, nav, focus, active, tabs)
    }
}

/** Where a library's grid starts under its tabs, and under its chips too on the Library tab. */
private val underTabs: Dp @Composable get() = Tv.safeY + Tv.quarter + Tv.tab + Tv.half
private val underChips: Dp @Composable get() = underTabs + Tv.tab

private const val CHIPS = "chips"
private const val LETTERS = 1

/** The room the letter strip takes from the grid. */
private val stripWidth: Dp @Composable get() = Tv.safeX + Tv.action

@Composable
private fun Browse(page: TvPage.Library, browser: LibraryBrowser, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean, tabs: TvTabSet) {
    val server = browser.server
    val paged by browser.items.collectAsStateWithLifecycle()
    val state by paged.state.collectAsStateWithLifecycle()
    val query by browser.query.collectAsStateWithLifecycle()
    val loaded by browser.types.collectAsStateWithLifecycle()
    val letters by browser.letters.collectAsStateWithLifecycle()
    LaunchedEffect(browser, query) { browser.loadLetters() }
    val types = (loaded as? Remote.Loaded)?.value.orEmpty()
    val type = shownType(types, query)
    val grid = remember(state.items) { TvGridModel.of(cardsOf(server, state.items), prefix = "browse:") }
    LoadAhead(paged, grid, focus)
    val chips = buildList {
        if (types.size > 1 && type != null) add("type")
        if (type?.filters?.isNotEmpty() == true) add("filter")
        if (type?.sorts?.isNotEmpty() == true) add("sort")
    }
    val strip = letters.starts.takeIf { it.size > 1 }.orEmpty()
    val waits = isSaid(state.error, lacks = !state.done)
    val content = when {
        grid.lines.isNotEmpty() -> grid.rows
        state.loading || waits -> waitingRows(waits)
        else -> MessageRows
    }
    val rows = listOf(tabsRow(tabs.tabs), FocusRow(CHIPS, chips)) + content + strip.map { FocusRow("letter:${it.letter}", listOf(it.letter), column = LETTERS) }
    val at = grid.position(focus.current)?.let { letters.at(state.placeOf(it)) }?.letter
    LaunchedEffect(at) { at?.let { focus.lead("letter:$it", LETTERS) } }
    OnStage(grid, focus)
    TvFocusScope(focus, rows, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        PageTabs(tabs)
        Row(Modifier.padding(start = Tv.inset, top = underTabs).height(Tv.tab), Arrangement.spacedBy(Tv.half), Alignment.CenterVertically) {
            chips.forEach { chip ->
                val spot = FocusSpot(CHIPS, chip)
                when (chip) {
                    "type" -> TvChip(spot, type?.title.orEmpty(), { nav.openPanel(TvPanel.Type(page)) })
                    "filter" -> TvChip(spot, if (query.filtered) "Filtered" else "All", {
                        type?.let { browser.loadValues(it.choices) }
                        nav.openPanel(TvPanel.Filter(page))
                    }, Icons.Default.FilterList)
                    "sort" -> TvChip(spot, "By ${type?.sorts?.firstOrNull { it.key == query.sort.attribute }?.title ?: "Title"}", { nav.openPanel(TvPanel.Sort(page)) }, if (query.sort.descending) Icons.Default.ArrowDownward else Icons.Default.ArrowUpward)
                }
            }
            state.total?.let { Text(MediaFormat.itemCount(it), Modifier.padding(start = Tv.half), style = MaterialTheme.typography.labelLarge, color = Multiplex.palette.textSecondary, maxLines = 1) }
        }
        Box(Modifier.fillMaxSize().padding(top = underChips)) {
            when {
                grid.lines.isNotEmpty() -> TvGridColumn(grid.lines.map { it.key }) {
                    gridLines(grid, { stripWidth }, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions)
                    if (state.loading || (waits && !state.done)) item(key = "loading") { GridSkeletonLine(grid.columns, CardShape.of(state.items.first().type), stripWidth) }
                }
                state.loading || waits -> TvWaiting(waits) { GridSkeleton("Loading ${browser.section.title}", stripWidth) }
                else -> state.error?.let { TvMessage(it.message, paged::retry) } ?: TvMessage("Nothing in ${browser.section.title} matches.", null)
            }
            if (strip.isNotEmpty()) LetterStrip(letters, at, paged, focus, grid.columns, Modifier.align(Alignment.TopEnd))
        }
    }
}

/** A grid of placeholders, down past the bottom of the screen, whose first card holds focus. With [captioned] there is room for names, as the real one has. */
@Composable
internal fun GridSkeleton(label: String, reserved: Dp, shape: CardShape = CardShape.Poster, columns: Int = TvGridModel.columnsFor(shape), captioned: Boolean = true) {
    val width = gridCardWidth(columns, reserved)
    TvSkeletonRows(width / shape.aspect.ratio, Modifier.padding(start = Tv.inset, top = gridRest)) { line ->
        Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap)) {
            repeat(columns) { index ->
                val size = Modifier.size(width, width / shape.aspect.ratio)
                Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
                    if (line == 0 && index == 0) TvPlaceholder(FocusSpot(SKELETON, "0"), label, size) else Skeleton(size)
                    if (captioned) Column(Modifier.width(width).padding(top = Tv.quarter)) { SkeletonText(MaterialTheme.typography.labelLarge, MaterialTheme.typography.labelMedium) }
                }
            }
        }
    }
}

/**
 * The alphabet down the right edge. Pressing a letter goes to its first title, loading everything
 * before it in one go; the letter the grid is on is marked.
 */
@Composable
private fun LetterStrip(letters: LetterIndex, at: String?, paged: PagedItems, focus: TvFocus, columns: Int, modifier: Modifier) {
    val palette = Multiplex.palette
    val scope = rememberCoroutineScope()
    var jumping by remember(paged) { mutableStateOf<String?>(null) }
    Box(modifier.padding(end = Tv.safeX / 2, bottom = Tv.safeY).width(Tv.railItem).fillMaxHeight(), Alignment.Center) {
        // The picture behind the page can be as light as the letters.
        Column(Modifier.background(palette.surface1.copy(alpha = PILL_ALPHA), CircleShape).padding(Tv.quarter / 2), horizontalAlignment = Alignment.CenterHorizontally) {
            letters.starts.forEach { (letter, start) ->
                TvPressable(
                    FocusSpot("letter:$letter", letter),
                    onClick = {
                        if (jumping == null) {
                            jumping = letter
                            scope.launch {
                                // The grid's keys follow from the listing, so the place is known before it is drawn.
                                if (paged.reach(start)) {
                                    val listed = paged.state.value
                                    val index = listed.indexAt(start)
                                    val item = listed.items.getOrNull(index)
                                    if (item != null) focus.head(FocusSpot("browse:${index / columns}", item.ratingKey))
                                }
                                jumping = null
                            }
                        }
                    },
                    modifier = Modifier.weight(1f, fill = false).semantics { contentDescription = "Go to $letter" },
                    container = if (letter == at) palette.surface4 else Color.Transparent,
                    content = if (letter == at) palette.textPrimary else palette.textSecondary,
                ) {
                    Box(Modifier.size(Tv.gap + Tv.quarter / 2), contentAlignment = Alignment.Center) {
                        if (jumping == letter) BusySpinner(Modifier.size(Tv.half + Tv.quarter)) else Text(letter, style = MaterialTheme.typography.labelMedium, textAlign = TextAlign.Center, maxLines = 1)
                    }
                }
            }
        }
    }
}

/** Collections and playlists: a grid of what opens as a page of its own. */
@Composable
private fun <T> TileGrid(remote: Remote<List<T>>, server: VerifiedServer, prefix: String, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean, tabs: TvTabSet, onRetry: () -> Unit, asItem: (T) -> MediaItem) {
    val grid = remember(remote) { TvGridModel.of(cardsOf(server, (remote as? Remote.Loaded)?.value.orEmpty().map(asItem)), prefix = "$prefix:") }
    TabbedGrid(remote, grid, nav, focus, active, tabs, onRetry) { gridLines(grid, { Tv.safeX }, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions) }
}

@Composable
private fun TabbedGrid(remote: Remote<List<*>>, grid: TvGridModel, nav: TvNavigator, focus: TvFocus, active: Boolean, tabs: TvTabSet, onRetry: () -> Unit, lines: LazyListScope.() -> Unit) {
    val failed = (remote as? Remote.Failed)?.error?.takeUnless { isSaid(it) }
    val content = when {
        grid.lines.isNotEmpty() -> grid.rows
        failed != null -> MessageRows
        else -> waitingRows(remote is Remote.Failed)
    }
    OnStage(grid, focus)
    TvFocusScope(focus, listOf(tabsRow(tabs.tabs)) + content, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        PageTabs(tabs)
        Box(Modifier.fillMaxSize().padding(top = underTabs)) {
            when {
                grid.lines.isNotEmpty() -> TvGridColumn(grid.lines.map { it.key }, lines)
                failed != null -> TvMessage(failed.message, onRetry)
                else -> TvWaiting(remote is Remote.Failed) { GridSkeleton("Loading", Tv.safeX) }
            }
        }
    }
}

/** How far a category's art dims, so its name reads over any of it. */
private const val CATEGORY_SCRIM = 0.45f

/** Genres as wide art tiles; each opens the Library tab filtered to it. */
@Composable
private fun Categories(remote: Remote<List<LibraryCategory>>, server: VerifiedServer, browser: LibraryBrowser, nav: TvNavigator, focus: TvFocus, active: Boolean, tabs: TvTabSet) {
    val columns = TvGridModel.columnsFor(CardShape.Still) + 1
    val categories = (remote as? Remote.Loaded)?.value.orEmpty().distinctBy { it.key }.chunked(columns)
    val failed = (remote as? Remote.Failed)?.error?.takeUnless { isSaid(it) }
    val rows = categories.mapIndexed { index, line -> FocusRow("category:$index", line.map { it.key }, start = index == 0, line = true) }
    val category = lastFocused(focus) { spot -> categories.flatten().firstOrNull { it.key == spot.item } } ?: categories.firstOrNull()?.first()
    OnStage(category?.let { TvStage(server, it.title, art = it.thumb) }, namesFrom = Tv.px(0))
    TvFocusScope(focus, listOf(tabsRow(tabs.tabs)) + rows.ifEmpty { if (failed != null) MessageRows else waitingRows(remote is Remote.Failed) }, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        PageTabs(tabs)
        Box(Modifier.fillMaxSize().padding(top = underTabs)) {
            if (failed != null) return@Box TvMessage(failed.message, browser::reload)
            if (rows.isEmpty()) return@Box TvWaiting(remote is Remote.Failed) { GridSkeleton("Loading categories", Tv.safeX, CardShape.Still, columns, captioned = false) }
            TvGridColumn(rows.map { it.key }) {
                categories.forEachIndexed { index, line ->
                    item(key = "category:$index") {
                        val width = gridCardWidth(columns, Tv.safeX)
                        Row(Modifier.padding(start = Tv.inset), Arrangement.spacedBy(Tv.gap)) {
                            line.forEach { category ->
                                TvCard(FocusSpot("category:$index", category.key), category.title, CardShape.Still, serverImage(server, category.thumb, width, width / CardShape.Still.aspect.ratio), onClick = { focus.restart(); browser.open(category) }, width = width) {
                                    Box(Modifier.fillMaxSize().background(Multiplex.palette.canvas.copy(alpha = CATEGORY_SCRIM)), contentAlignment = Alignment.Center) {
                                        Text(category.title, Modifier.padding(horizontal = Tv.half), style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, textAlign = TextAlign.Center)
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

// The library's panels: what the listing holds, and in what order

@Composable
private fun browserOf(page: TvPage.Library, viewModel: AppViewModel): LibraryBrowser = remember(page.key) { viewModel.catalog.library(page.source.server, page.source.section) }

@Composable
internal fun TypePanel(page: TvPage.Library, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val browser = browserOf(page, viewModel)
    val loaded by browser.types.collectAsStateWithLifecycle()
    val query by browser.query.collectAsStateWithLifecycle()
    val types = (loaded as? Remote.Loaded)?.value.orEmpty()
    val shown = shownType(types, query)
    TvPanelList(focus, active, "Show", types.map { type ->
        PanelEntry(type.key, type.title, checked = type == shown) {
            nav.popPanel()
            if (type != shown) browser.browse(query.withType(type))
        }
    })
}

@Composable
internal fun SortPanel(page: TvPage.Library, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val browser = browserOf(page, viewModel)
    val loaded by browser.types.collectAsStateWithLifecycle()
    val query by browser.query.collectAsStateWithLifecycle()
    val sorts = shownType((loaded as? Remote.Loaded)?.value.orEmpty(), query)?.sorts.orEmpty()
    TvPanelList(focus, active, "Sort By", sorts.map { sort ->
        val on = sort.key == query.sort.attribute
        PanelEntry(sort.key, sort.title, value = (if (query.sort.descending) "Descending" else "Ascending").takeIf { on }, checked = on) {
            nav.popPanel()
            browser.browse(query.sortBy(sort))
        }
    })
}

@Composable
internal fun FilterPanel(page: TvPage.Library, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val browser = browserOf(page, viewModel)
    val loaded by browser.types.collectAsStateWithLifecycle()
    val values by browser.values.collectAsStateWithLifecycle()
    val query by browser.query.collectAsStateWithLifecycle()
    val type = shownType((loaded as? Remote.Loaded)?.value.orEmpty(), query)
    val entries = listOf(
        PanelEntry("all", "All", checked = !query.filtered) {
            nav.popPanel()
            browser.browse(query.cleared())
        },
    ) + type?.flags.orEmpty().map { flag -> PanelEntry(flag.key, flag.title, checked = flag.filter in query.filters) { browser.browse(query.toggle(flag)) } } +
        type?.choices.orEmpty().mapIndexed { index, choice ->
            val set = query.filters[choice.filter]
            val label = (values[choice.key] as? Remote.Loaded)?.value?.firstOrNull { it.key == set }?.title
            PanelEntry(choice.key, choice.title, value = label ?: "Any", opens = true, heading = "Narrow By".takeIf { index == 0 }) { nav.openPanel(TvPanel.FilterValues(page, choice.key)) }
        }
    TvPanelList(focus, active, "Filter", entries)
}

@Composable
internal fun FilterValuesPanel(panel: TvPanel.FilterValues, viewModel: AppViewModel, nav: TvNavigator, focus: TvFocus, active: Boolean) {
    val browser = browserOf(panel.page, viewModel)
    val loaded by browser.types.collectAsStateWithLifecycle()
    val all by browser.values.collectAsStateWithLifecycle()
    val query by browser.query.collectAsStateWithLifecycle()
    val filter = shownType((loaded as? Remote.Loaded)?.value.orEmpty(), query)?.choices?.firstOrNull { it.key == panel.filter } ?: return
    LaunchedEffect(filter) { browser.loadValues(listOf(filter)) }
    val values = all[filter.key]
    TvPanelList(
        focus,
        active,
        filter.title,
        (values as? Remote.Loaded)?.value.orEmpty().map { value ->
            PanelEntry(value.key, value.title, checked = query.filters[filter.filter] == value.key) {
                nav.popPanel()
                browser.browse(query.select(filter, value))
            }
        } + if (values is Remote.Failed) listOf(PanelEntry("retry", "Try Again") { browser.loadValues(listOf(filter)) }) else emptyList(),
        waiting = "Loading ${filter.title}".takeIf { values == null || values is Remote.Loading || values is Remote.Idle },
        note = (values as? Remote.Failed)?.error?.message,
    )
}
