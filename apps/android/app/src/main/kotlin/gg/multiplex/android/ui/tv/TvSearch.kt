package gg.multiplex.android.ui.tv

import android.app.Activity
import android.content.Intent
import android.speech.RecognizerIntent
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentWidth
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.History
import androidx.compose.material.icons.filled.Mic
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.CATEGORIES_SHOWN
import gg.multiplex.android.Home
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.Remote
import gg.multiplex.android.SearchState
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.browsedCategories
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.LocalReturns
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.skeletonLabel
import gg.multiplex.android.ui.screens.BROWSE
import gg.multiplex.android.ui.screens.FADE_ALPHA
import gg.multiplex.android.ui.screens.FADE_FROM
import gg.multiplex.android.ui.screens.RECENT
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.SearchResults
import kotlinx.coroutines.flow.drop

private const val ENTRY = "entry"
private const val RESULTS = 1

/** What search found as shelves: each kind on its own, then people. A result names its server when there are [several]. */
internal fun searchShelves(results: SearchResults, several: Boolean): List<TvShelf> {
    val hits = results.groups.flatMap { it.hits }
    fun shelf(title: String, vararg types: String): TvShelf {
        val found = hits.filter { it.item.type in types }
        return TvShelf(
            "found:$title",
            title,
            found.map { hit ->
                TvCardModel.Title(
                    hit.server,
                    hit.item,
                    if (hit.item.type == "episode") CardShape.Still else CardShape.of(hit.item.type),
                    siblings = found.filter { it.server == hit.server }.map { it.item },
                    captions = MediaFacts.cardLines(hit.item) + listOfNotNull(hit.server.name.takeIf { several }),
                    key = "${hit.server.machineIdentifier}/${hit.item.ratingKey}",
                )
            },
            captioned = true,
        )
    }
    val people = results.people.map { TvCardModel.Person(it.server, it.name, (it.libraries + listOfNotNull(it.server.name.takeIf { _ -> several })).joinToString(" · "), it.thumb, page = it.id?.let { id -> TvPage.Person(it.server, id, it.name) } ?: TvPage.Grid(it.server, it.name, it.path), key = "${it.server.machineIdentifier}/${it.path}") }
    return listOf(
        shelf("Movies", "movie"),
        shelf("TV Shows", "show", "season"),
        shelf("Episodes", "episode"),
        shelf("Music", "artist", "album", "track"),
        TvShelf("found:People", "People", people, captioned = true),
        shelf("Collections", "collection"),
        shelf("Photos", "photo", "photoalbum"),
    ).filter { it.cards.isNotEmpty() }
}

private const val RECENTS = "recent"
private const val CLEAR = "clear"

/** How many categories stand next to each other. */
private const val CATEGORIES_ACROSS = 3

/** The first categories of a library, in the lines they stand in. */
internal data class BrowseGrid(val source: LibrarySource.OnServer, val categories: List<LibraryCategory>?) {
    val lines: List<List<LibraryCategory>> = browsedCategories(categories.orEmpty()).chunked(CATEGORIES_ACROSS)

    fun key(line: Int): String = "browse:${source.ref.saved}:$line"

    val rows: List<FocusRow> get() = lines.mapIndexed { index, line -> FocusRow(key(index), line.map { it.key }, line = true, column = RESULTS) }
}

/** The rows beside the field before anything is typed: the last searches with the way to forget them, then the categories. */
internal fun beforeSearch(recent: List<String>, browse: List<BrowseGrid>): List<FocusRow> =
    listOfNotNull(FocusRow(RECENTS, recent.map { "words:$it" } + CLEAR, column = RESULTS).takeIf { recent.isNotEmpty() }) + browse.flatMap { it.rows }

/** The categories of the libraries of [home] that Search shows. One that has none, or cannot say, is left out. */
@Composable
private fun rememberBrowse(home: Home, viewModel: AppViewModel): List<BrowseGrid> {
    val shelves by viewModel.shelves.collectAsStateWithLifecycle()
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val returns = LocalReturns.current
    return remember(home.server, shelves, pins) { LibrarySource.browsed(home.server, ServerShelf.libraries(shelves), pins.sources) }.mapNotNull { source ->
        key(source.ref) {
            LaunchedEffect(returns) { viewModel.catalog.loadCategories(source) }
            when (val categories = remember { viewModel.catalog.categories(source) }.collectAsStateWithLifecycle().value) {
                Remote.Idle, Remote.Loading -> BrowseGrid(source, null)
                is Remote.Failed -> null
                is Remote.Loaded -> BrowseGrid(source, categories.value).takeIf { it.lines.isNotEmpty() }
            }
        }
    }
}

/** Entry on the left with the system keyboard and voice, results on the right as they come. Before that the last searches and some categories are there. */
@Composable
internal fun TvSearchPage(home: Home?, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val focus = nav.focus(TvPage.Search)
    val field = nav.words
    val state by viewModel.search.collectAsStateWithLifecycle()
    val recent by viewModel.recentSearches.collectAsStateWithLifecycle()
    val type = MaterialTheme.typography
    val palette = Multiplex.palette
    val context = LocalContext.current
    val listen = remember { Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_WEB_SEARCH) }
    val canListen = remember { listen.resolveActivity(context.packageManager) != null }
    // Coming back to results leaves them as they were; only a changed query searches again.
    LaunchedEffect(field) { snapshotFlow { field.text.toString() }.drop(1).collect(viewModel::search) }
    val voice = rememberLauncherForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
        if (result.resultCode == Activity.RESULT_OK) result.data?.getStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS)?.firstOrNull()?.let(field::setTextAndPlaceCursorAtEnd)
    }
    val several = (home?.servers?.size ?: 0) > 1
    val found = (state as? SearchState.Results)?.results
    val shelves = remember(found, several) { found?.let { searchShelves(it, several) }.orEmpty() }
    val isIdle = state == SearchState.Idle
    val browse = if (isIdle && home != null) rememberBrowse(home, viewModel) else emptyList()
    val rows = listOf(FocusRow(ENTRY, listOf("field"), start = true)) +
        listOfNotNull(FocusRow("voice", listOf("voice")).takeIf { canListen }) +
        (if (isIdle) beforeSearch(recent, browse) else emptyList()) +
        (if (state is SearchState.Failed) listOf(FocusRow(MESSAGE, listOf(MESSAGE), column = RESULTS)) else emptyList()) +
        shelves.map { it.row.copy(start = false, column = RESULTS) }
    val entryWidth = Tv.menuWidth
    val resultsInset: Dp = Tv.inset + entryWidth + Tv.gap * 2
    val onFirst = { shelves.firstOrNull()?.let { focus.go(FocusSpot(it.key, it.cards.first().key)) } }
    // A search made again leads to what it finds, as typing it would.
    var isRepeated by remember { mutableStateOf(false) }
    LaunchedEffect(shelves) {
        if (isRepeated && shelves.isNotEmpty()) {
            isRepeated = false
            onFirst()
        }
    }
    val row = focus.current?.row
    BackHandler(enabled = active && rows.any { it.key == row && it.column == RESULTS }) { focus.go(FocusSpot(ENTRY, "field")) }
    val card = lastFocused(focus) { spot -> shelves.firstOrNull { it.key == spot.row }?.cards?.firstOrNull { it.key == spot.item } }
    val category = lastFocused(focus) { spot -> browse.firstNotNullOfOrNull { grid -> grid.lines.flatten().firstOrNull { it.key == spot.item && spot.row.startsWith("browse:${grid.source.ref.saved}:") }?.let { grid.source.server to it } } }
    OnStage(card?.stage ?: category?.let { (server, it) -> TvStage(server, it.title, art = it.thumb) }, namesFrom = Tv.px(0))
    TvFocusScope(focus, rows, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        if (isIdle) {
            BeforeSearch(
                recent,
                browse.takeUnless { home == null },
                resultsInset,
                onSearch = {
                    isRepeated = true
                    field.setTextAndPlaceCursorAtEnd(it)
                },
                onClear = viewModel::forgetSearches,
            ) { source, picked ->
                viewModel.catalog.library(source.server, source.section).open(picked)
                nav.push(TvPage.Library(source))
            }
        }
        TvColumn(shelves.map { it.key }, Modifier.padding(top = Tv.safeY * 2)) {
            shelves.forEach { shelf ->
                item(key = shelf.key) {
                    TvShelfRow(
                        shelf,
                        onOpen = {
                            viewModel.rememberSearch(field.text.toString())
                            nav.openCard(it, viewModel)
                        },
                        onOptions = nav::openOptions,
                        inset = resultsInset,
                    )
                }
            }
        }
        Column(Modifier.padding(start = Tv.inset, top = Tv.safeY * 2).width(entryWidth), Arrangement.spacedBy(Tv.half + Tv.quarter)) {
            Text("Search", Modifier.semantics { heading() }, style = type.headlineLarge, color = palette.textPrimary)
            TvTextField(
                FocusSpot(ENTRY, "field"),
                field,
                "Search",
                // Done with typing: on to what was found.
                onDone = {
                    viewModel.rememberSearch(field.text.toString())
                    onFirst()
                },
                options = KeyboardOptions(imeAction = ImeAction.Search),
            )
            if (canListen) TvButton(FocusSpot("voice", "voice"), "Speak", { voice.launch(listen) }, icon = Icons.Default.Mic)
        }
        Box(Modifier.fillMaxSize().padding(start = resultsInset, top = Tv.safeY * 2 + Tv.action, end = Tv.safeX)) {
            when (val s = state) {
                SearchState.Idle -> Unit
                is SearchState.Searching -> ResultsSkeleton()
                is SearchState.Failed -> if (isSaid(s.error)) ResultsSkeleton { TvSkeletonCard(FocusSpot(MESSAGE, MESSAGE), CardShape.Poster, "Searching") } else Column(verticalArrangement = Arrangement.spacedBy(Tv.gap)) {
                    Text(s.error.message, style = type.bodyLarge, color = palette.textPrimary)
                    TvButton(FocusSpot(MESSAGE, MESSAGE), "Try Again", { viewModel.search(s.query) })
                }
                is SearchState.Results -> if (shelves.isEmpty()) Text("No results for \"${s.query}\"", style = type.bodyLarge, color = palette.textSecondary)
            }
        }
    }
}

/** How many cards fit beside the field, with the edge of one more. */
private const val SKELETON_RESULTS = 5

/** Shelves of results to come, down past the bottom of the screen. [first] stands in for the first card where that has to hold focus. */
@Composable
private fun ResultsSkeleton(first: (@Composable () -> Unit)? = null) {
    val said = skeletonLabel("Searching")
    TvSkeletonRows(Tv.poster / CardShape.Poster.aspect.ratio, if (first == null) Modifier.clearAndSetSemantics { contentDescription = said } else Modifier) { line ->
        Row(Modifier.wrapContentWidth(Alignment.Start, unbounded = true), Arrangement.spacedBy(Tv.gap)) {
            repeat(SKELETON_RESULTS) { index -> if (line == 0 && index == 0 && first != null) first() else TvSkeletonShape(CardShape.Poster) }
        }
    }
}

/** What there is to see before anything is typed. While no server has answered, [browse] is null and its skeleton is there. */
@Composable
private fun BeforeSearch(recent: List<String>, browse: List<BrowseGrid>?, inset: Dp, onSearch: (String) -> Unit, onClear: () -> Unit, onOpen: (LibrarySource.OnServer, LibraryCategory) -> Unit) {
    val keys = beforeSearch(recent, browse.orEmpty()).map { it.key }
    val width = gridWidth(inset)
    TvColumn(keys, Modifier.padding(top = Tv.safeY * 2)) {
        if (recent.isNotEmpty()) {
            item(key = RECENTS) {
                Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
                    ShelfTitle(RECENT, Modifier.padding(start = inset))
                    TvRow(RECENTS, recent + CLEAR, key = { if (it === CLEAR) CLEAR else "words:$it" }, inset = inset, gap = Tv.half) { words ->
                        if (words === CLEAR) TvChip(FocusSpot(RECENTS, CLEAR), "Clear", onClear) else TvChip(FocusSpot(RECENTS, "words:$words"), words, { onSearch(words) }, Icons.Default.History)
                    }
                }
            }
        }
        if (browse == null) item(key = SKELETON) { TvSkeletonRows(width / CardShape.Still.aspect.ratio, Modifier.padding(start = inset, top = shelfHeader)) { CategoriesSkeleton(width) } }
        browse?.forEach { grid ->
            val title = @Composable { ShelfTitle("$BROWSE ${grid.source.title}", Modifier.padding(start = inset)) }
            if (grid.categories == null) {
                item(key = grid.key(0)) {
                    Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
                        title()
                        Column(Modifier.padding(start = inset), Arrangement.spacedBy(Tv.gap)) { repeat(CATEGORIES_SHOWN / CATEGORIES_ACROSS) { CategoriesSkeleton(width) } }
                    }
                }
            }
            grid.lines.forEachIndexed { index, line ->
                item(key = grid.key(index)) {
                    Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
                        if (index == 0) title()
                        Row(Modifier.padding(start = inset), Arrangement.spacedBy(Tv.gap)) {
                            line.forEach { category -> BrowseCard(FocusSpot(grid.key(index), category.key), grid.source, category, width) { onOpen(grid.source, category) } }
                        }
                    }
                }
            }
        }
    }
}

/** How wide one category is when a line of them fills what is right of [inset]. */
@Composable
private fun gridWidth(inset: Dp): Dp = (Multiplex.viewport.width - inset - Tv.safeX - Tv.gap * (CATEGORIES_ACROSS - 1)) / CATEGORIES_ACROSS

@Composable
private fun CategoriesSkeleton(width: Dp) = Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap)) { repeat(CATEGORIES_ACROSS) { Skeleton(Modifier.size(width, width / CardShape.Still.aspect.ratio)) } }

/** A category with its name at the bottom left, where the picture goes dark. */
@Composable
private fun BrowseCard(spot: FocusSpot, source: LibrarySource.OnServer, category: LibraryCategory, width: Dp, onOpen: () -> Unit) {
    val canvas = Multiplex.palette.canvas
    TvCard(spot, category.title, CardShape.Still, serverImage(source.server, category.thumb, width, width / CardShape.Still.aspect.ratio), onOpen, width = width) {
        Box(Modifier.fillMaxSize().background(Brush.verticalGradient(FADE_FROM to canvas.copy(alpha = 0f), 1f to canvas.copy(alpha = FADE_ALPHA))), contentAlignment = Alignment.BottomStart) {
            Text(category.title, Modifier.padding(Tv.half + Tv.quarter), style = MaterialTheme.typography.titleMedium, color = Multiplex.palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
        }
    }
}
