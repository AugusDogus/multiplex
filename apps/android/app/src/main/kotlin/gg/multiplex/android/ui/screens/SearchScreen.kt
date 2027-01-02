package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.TextAutoSize
import androidx.compose.foundation.text.input.TextFieldLineLimits
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.text.input.clearText
import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.compose.foundation.text.modifiers.TextAutoSizeLayoutScope
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.History
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.isTraversalGroup
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.traversalIndex
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Constraints
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.times
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.chrisbanes.haze.HazeState
import dev.chrisbanes.haze.hazeSource
import dev.chrisbanes.haze.rememberHazeState
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.CATEGORIES_SHOWN
import gg.multiplex.android.Home
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.Remote
import gg.multiplex.android.SearchState
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.browsedCategories
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.ServerScope
import gg.multiplex.android.ui.floatingGlass
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.LocalNoticeRoom
import gg.multiplex.android.ui.primitives.LocalReturns
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.SkeletonLine
import gg.multiplex.android.ui.primitives.SkeletonStack
import gg.multiplex.android.ui.primitives.SkeletonText
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.primitives.skeletonLabel
import gg.multiplex.android.ui.primitives.tilesPastEdge
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.PersonHit
import gg.multiplex.core.media.SearchGroup
import gg.multiplex.core.media.SearchHit
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.flow.drop

/** Tile shape for any Plex type. */
fun aspectForType(type: String): MultiplexAspect = when (type) {
    "episode", "clip" -> MultiplexTokens.Primitive.TileStill
    "artist", "album", "track" -> MultiplexTokens.Primitive.TileAlbum
    "photo", "photoalbum" -> MultiplexTokens.Primitive.TilePhoto
    else -> MultiplexTokens.Primitive.TilePoster
}

private val HitArt = 40.dp
private val HitHeight = 64.dp
private const val SERVER_FRACTION = 0.3f

/**
 * Search across every connected server. Each result says what it is and which server has it. Before
 * anything is typed there is what was searched for last, and the categories of [home]'s libraries.
 */
@Composable
internal fun SearchScreen(viewModel: AppViewModel, home: Home?) {
    val nav = LocalNavigator.current
    val state by viewModel.search.collectAsStateWithLifecycle()
    val focus = remember { FocusRequester() }
    val keyboard = LocalSoftwareKeyboardController.current
    val spacing = Multiplex.spacing
    val words = nav.words
    val query = words.text.toString()
    LaunchedEffect(words) {
        // The results went with the app, and the words outlived it.
        if (viewModel.search.value == SearchState.Idle) viewModel.search(words.text.toString())
        snapshotFlow { words.text.toString() }.drop(1).collect(viewModel::search)
    }
    val done: () -> Unit = {
        viewModel.rememberSearch(query)
        keyboard?.hide()
    }

    UnderField(field = {
        // Beside the field, which is laid out after the rest of this page is composed.
        LaunchedEffect(nav.wantsToType) {
            if (!nav.wantsToType) return@LaunchedEffect
            focus.requestFocus()
            keyboard?.show()
            nav.wantsToType = false
        }
        SearchField(words, nav::back, done, Modifier.padding(horizontal = spacing.gutter, vertical = spacing.half).floatingGlass(it, CircleShape, FIELD_DENSITY).focusRequester(focus))
    }) { room ->
        when (val s = state) {
            SearchState.Idle -> BeforeSearch(viewModel, home, room) { words.setTextAndPlaceCursorAtEnd(it); keyboard?.hide() }
            is SearchState.Searching -> ResultsSkeleton(room)
            is SearchState.Failed -> if (isSaid(s.error)) ResultsSkeleton(room) else Box(Modifier.padding(room)) { Gutters { InlineMessage(s.error, onRetry = { viewModel.search(s.query) }) } }
            is SearchState.Results -> LazyColumn(Modifier.fillMaxSize(), contentPadding = room) {
                if (s.results.isEmpty) item(key = "none") { Gutters { InlineMessage("No results for “${s.query}”") } }
                val (above, below) = s.results.aroundPeople
                fun groups(groups: List<SearchGroup>) = groups.forEach { group ->
                    item(key = group.title) { GroupTitle(group.title) }
                    items(group.hits, key = { "${it.server.machineIdentifier}/${it.item.ratingKey}" }) { hit ->
                        ServerScope(viewModel, hit.server) {
                            Hit(hit) {
                                done()
                                nav.open(hit.server, hit.item, group.hits.filter { it.server == hit.server }.map { it.item })
                            }
                        }
                    }
                }
                groups(above)
                if (s.results.people.isNotEmpty()) item(key = "People") { GroupTitle("People") }
                items(s.results.people, key = { "${it.server.machineIdentifier}/${it.path}" }) { person ->
                    ServerScope(viewModel, person.server) {
                        PersonRow(person) {
                            done()
                            nav.push(person.id?.let { Page.Person(person.server, it, person.name, person.thumb) } ?: Page.Grid(person.server, person.name, person.path))
                        }
                    }
                }
                groups(below)
                s.results.failures.firstOrNull()?.let { failure ->
                    item(key = "failures") { Box(Modifier.padding(top = spacing.half)) { Gutters { if (!isSaid(failure)) InlineMessage("Some servers did not answer. ${failure.message}", onRetry = { viewModel.search(s.query) }, failure.details) } } }
                }
            }
        }
    }
}

/**
 * [content] scrolling under the frosted [field]. It gets the room to leave around its ends: below the
 * field, and a gap above the keyboard, or above the navigation bar while that is closed.
 */
@Composable
private fun UnderField(field: @Composable ColumnScope.(HazeState) -> Unit, content: @Composable (PaddingValues) -> Unit) {
    val haze = rememberHazeState()
    val canvas = Multiplex.palette.canvas
    val closed = bottomClearance()
    val gap = LocalNoticeRoom.current + Multiplex.spacing.gutter
    val keyboard = WindowInsets.ime.asPaddingValues()
    val clock = with(LocalDensity.current) { WindowInsets.statusBars.asPaddingValues().calculateTopPadding().toPx() }
    Scaffold(
        topBar = {
            // Read out first, though it is drawn last.
            Column(
                Modifier.semantics { isTraversalGroup = true; traversalIndex = -1f }
                    // Only the clock has a ground of its own. It is gone halfway down the field, so none shows around that.
                    .drawBehind {
                        val end = (clock + size.height) / 2
                        drawRect(Brush.verticalGradient(0f to canvas.copy(alpha = CLOCK_ALPHA), clock / end to canvas.copy(alpha = CLOCK_ALPHA), 1f to canvas.copy(alpha = 0f), endY = end), size = size.copy(height = end))
                    }
                    .statusBarsPadding(),
            ) { field(haze) }
        },
        containerColor = Color.Transparent,
        contentWindowInsets = WindowInsets(0),
    ) { bars ->
        val top = bars.calculateTopPadding()
        // Read while laying out, so that the keyboard on its way up composes nothing.
        val room = remember(top, closed, gap, keyboard) {
            object : PaddingValues {
                override fun calculateTopPadding() = top
                override fun calculateBottomPadding() = maxOf(closed, keyboard.calculateBottomPadding() + gap)
                override fun calculateLeftPadding(layoutDirection: LayoutDirection) = 0.dp
                override fun calculateRightPadding(layoutDirection: LayoutDirection) = 0.dp
            }
        }
        Box(Modifier.fillMaxSize().hazeSource(haze)) { content(room) }
    }
}

private const val CLOCK_ALPHA = 0.92f

/** Denser than the navigation bar, whose words are larger and brighter. */
private const val FIELD_DENSITY = 0.75f
private const val QUIET_ALPHA = 0.8f

@Composable
private fun SearchField(words: TextFieldState, onBack: () -> Unit, onDone: () -> Unit, modifier: Modifier) {
    val palette = Multiplex.palette
    // Bright enough over any tile that scrolls under it.
    val quiet = palette.textPrimary.copy(alpha = QUIET_ALPHA)
    OutlinedTextField(
        words,
        modifier.fillMaxWidth(),
        placeholder = { Text("Search", maxLines = 1) },
        leadingIcon = { IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") } },
        trailingIcon = if (words.text.isEmpty()) null else ({ IconButton(onClick = words::clearText) { Icon(Icons.Default.Close, "Clear search") } }),
        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
        onKeyboardAction = { onDone() },
        lineLimits = TextFieldLineLimits.SingleLine,
        shape = CircleShape,
        colors = OutlinedTextFieldDefaults.colors(
            focusedContainerColor = Color.Transparent,
            unfocusedContainerColor = Color.Transparent,
            focusedBorderColor = palette.textTertiary,
            unfocusedBorderColor = Color.Transparent,
            cursorColor = palette.accent,
            focusedTextColor = palette.textPrimary,
            unfocusedTextColor = palette.textPrimary,
            focusedPlaceholderColor = quiet,
            unfocusedPlaceholderColor = quiet,
            focusedLeadingIconColor = quiet,
            unfocusedLeadingIconColor = quiet,
            focusedTrailingIconColor = quiet,
            unfocusedTrailingIconColor = quiet,
        ),
    )
}

/** What there is to see before anything is typed: the last searches, then categories to look through. */
@Composable
private fun BeforeSearch(viewModel: AppViewModel, home: Home?, room: PaddingValues, onSearch: (String) -> Unit) {
    val recent by viewModel.recentSearches.collectAsStateWithLifecycle()
    val shelves by viewModel.shelves.collectAsStateWithLifecycle()
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val libraries = remember(home?.server, shelves, pins) { home?.let { LibrarySource.browsed(it.server, ServerShelf.libraries(shelves), pins.sources) } }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(room)) {
        if (recent.isNotEmpty()) RecentSearches(recent, onSearch, viewModel::forgetSearch, viewModel::forgetSearches)
        if (libraries == null) {
            SectionHeading(BROWSE)
            SkeletonLine(MaterialTheme.typography.titleSmall, Modifier.padding(start = Multiplex.spacing.gutter, bottom = Multiplex.spacing.half).width(posterWidth() / 2))
            CategorySkeleton("Loading categories")
        } else {
            Browse(libraries, viewModel)
        }
    }
}

internal const val RECENT = "Recent"
internal const val BROWSE = "Browse"

@Composable
private fun SectionHeading(title: String, trailing: @Composable () -> Unit = {}) {
    val spacing = Multiplex.spacing
    Row(Modifier.fillMaxWidth().heightIn(min = MenuTarget).padding(start = spacing.gutter, end = spacing.half), Arrangement.SpaceBetween, Alignment.CenterVertically) {
        Text(title, Modifier.weight(1f).semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary)
        trailing()
    }
}

@Composable
internal fun RecentSearches(recent: List<String>, onSearch: (String) -> Unit, onForget: (String) -> Unit, onClear: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(Modifier.padding(bottom = spacing.half)) {
        SectionHeading(RECENT) {
            TextButton(onClear, colors = ButtonDefaults.textButtonColors(contentColor = palette.textSecondary), contentPadding = PaddingValues(horizontal = spacing.half)) { Text("Clear") }
        }
        recent.forEach { words ->
            Row(
                Modifier.fillMaxWidth().clickable(role = Role.Button, onClickLabel = "Search again") { onSearch(words) }.padding(start = spacing.gutter, end = (spacing.gutter - CrossMargin).coerceAtLeast(0.dp)),
                Arrangement.spacedBy(spacing.half + spacing.quarter),
                Alignment.CenterVertically,
            ) {
                Icon(Icons.Default.History, null, Modifier.size(RowGlyph), tint = palette.textSecondary)
                Text(words, Modifier.weight(1f), style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                IconButton(onClick = { onForget(words) }) { Icon(Icons.Default.Close, "Remove $words", Modifier.size(RowGlyph), tint = palette.textSecondary) }
            }
        }
    }
}

private val RowGlyph = 20.dp

/** Between the edge of the button that removes a search and its cross, which stands on the gutter. */
private val CrossMargin = (MenuTarget - RowGlyph) / 2

/** A few categories of each library. One that has none, or cannot say, is left out. */
@Composable
private fun Browse(libraries: List<LibrarySource.OnServer>, viewModel: AppViewModel) {
    val spacing = Multiplex.spacing
    val returns = LocalReturns.current
    val loaded = libraries.map { source ->
        LaunchedEffect(source.ref, returns) { viewModel.catalog.loadCategories(source) }
        source to remember(source.ref) { viewModel.catalog.categories(source) }.collectAsStateWithLifecycle().value
    }.filter { (_, categories) -> categories is Remote.Loading || categories is Remote.Idle || (categories is Remote.Loaded && categories.value.isNotEmpty()) }
    if (loaded.isEmpty()) return
    SectionHeading(BROWSE)
    Column(verticalArrangement = Arrangement.spacedBy(spacing.gutter)) {
        loaded.forEach { (source, categories) ->
            Column(verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                Text(source.title, Modifier.padding(horizontal = spacing.gutter).semantics { heading() }, style = MaterialTheme.typography.titleSmall, color = Multiplex.palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                if (categories is Remote.Loaded) CategoryTiles(source, browsedCategories(categories.value)) else CategorySkeleton("Loading ${source.title}", CATEGORIES_SHOWN)
            }
        }
    }
}

/** Two across on a phone, and a whole line of them where there is room. */
@Composable
private fun categoryColumns(): Int = Multiplex.viewport.run { if (width < ROOMY) 2 else if (width < WIDE) CATEGORIES_SHOWN / 2 else CATEGORIES_SHOWN }

private val ROOMY = 600.dp
private val WIDE = 1000.dp

@Composable
private fun <T> TileLines(tiles: List<T>, modifier: Modifier = Modifier, tile: @Composable (T, Modifier) -> Unit) {
    val columns = categoryColumns()
    val gap = Multiplex.spacing.half
    Column(modifier.padding(horizontal = Multiplex.spacing.gutter), verticalArrangement = Arrangement.spacedBy(gap)) {
        tiles.chunked(columns).forEach { line ->
            Row(horizontalArrangement = Arrangement.spacedBy(gap)) {
                line.forEach { tile(it, Modifier.weight(1f).aspectRatio(MultiplexTokens.Primitive.TileStill.ratio)) }
                repeat(columns - line.size) { Box(Modifier.weight(1f)) }
            }
        }
    }
}

/** Without a [count] the tiles run past the bottom of the window. */
@Composable
private fun CategorySkeleton(label: String, count: Int? = null) {
    val columns = categoryColumns()
    val said = skeletonLabel(label)
    val tiles = count ?: tilesPastEdge(columns, Multiplex.viewport.width / columns, MultiplexTokens.Primitive.TileStill)
    TileLines(List(tiles) { it }, Modifier.clearAndSetSemantics { contentDescription = said }) { _, modifier -> Skeleton(modifier) }
}

@Composable
private fun CategoryTiles(source: LibrarySource.OnServer, categories: List<LibraryCategory>) {
    val nav = LocalNavigator.current
    TileLines(categories) { category, modifier ->
        BrowseTile(category, modifier) { nav.push(Page.Category(source, category)) }
    }
}

/** Where on a tile the picture starts to go dark under the name, and how dark it gets at the bottom. */
internal const val FADE_FROM = 0.3f
internal const val FADE_ALPHA = 0.8f

/** [size], or as much smaller as it takes for no word to go on in the next line. */
private data class WholeWords(val size: TextUnit) : TextAutoSize {
    override fun TextAutoSizeLayoutScope.getFontSize(constraints: Constraints, text: AnnotatedString): TextUnit {
        fun breaksWord(scale: Float): Boolean {
            val lines = performLayout(constraints, text, scale * size)
            return (1 until lines.lineCount).any { line -> lines.getLineStart(line).let { text[it - 1].isLetter() && text[it].isLetter() } }
        }
        return (WHOLE_WORD_SCALES.firstOrNull { !breaksWord(it) } ?: WHOLE_WORD_SCALES.last()) * size
    }
}

private val WHOLE_WORD_SCALES = listOf(1f, 0.9f, 0.8f, 0.7f, 0.6f)

@Composable
internal fun BrowseTile(category: LibraryCategory, modifier: Modifier, onClick: () -> Unit) {
    val dark = Multiplex.darkPalette
    val aspect = MultiplexTokens.Primitive.TileStill
    val width = Multiplex.viewport.width / categoryColumns()
    val url = category.thumb?.let { path -> with(LocalDensity.current) { LocalImages.current.url(path, width.toPx(), (width / aspect.ratio).toPx()) } }
    Box(modifier.clip(Multiplex.tileShape).background(Multiplex.palette.surface3).clickable(role = Role.Button, onClick = onClick), contentAlignment = Alignment.BottomStart) {
        MultiplexArtwork(url, aspect, contentDescription = null, modifier = Modifier.matchParentSize())
        Box(Modifier.matchParentSize().background(Brush.verticalGradient(FADE_FROM to dark.canvas.copy(alpha = 0f), 1f to dark.canvas.copy(alpha = FADE_ALPHA))))
        Text(category.title, Modifier.padding(Multiplex.spacing.half), style = MaterialTheme.typography.titleMedium, color = dark.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis, autoSize = WholeWords(MaterialTheme.typography.titleMedium.fontSize))
    }
}

/** Results in the place of those that wait for the server. */
@Composable
private fun ResultsSkeleton(room: PaddingValues) {
    val spacing = Multiplex.spacing
    Column(Modifier.padding(top = room.calculateTopPadding()).padding(horizontal = spacing.gutter)) {
        SkeletonLine(MaterialTheme.typography.titleSmall, Modifier.padding(top = spacing.half, bottom = spacing.quarter).width(HitHeight))
        SkeletonStack("Searching", HitHeight) {
            Row(Modifier.padding(vertical = spacing.quarter).height(HitHeight), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter)) {
                Skeleton(Modifier.width(HitArt).aspectRatio(MultiplexTokens.Primitive.TilePoster.ratio))
                SkeletonText(MaterialTheme.typography.labelLarge, MaterialTheme.typography.bodySmall)
            }
        }
    }
}

@Composable
private fun GroupTitle(title: String) {
    val spacing = Multiplex.spacing
    Text(
        title,
        style = MaterialTheme.typography.titleSmall,
        color = Multiplex.palette.textSecondary,
        modifier = Modifier.padding(start = spacing.gutter, end = spacing.gutter, top = spacing.half, bottom = spacing.quarter).semantics { heading() },
    )
}

@Composable
private fun Hit(hit: SearchHit, onClick: () -> Unit) =
    ResultRow(hit.item.title, MediaFacts.searchLine(hit.item), hit.server.name, onClick) { Poster(hit.item, HitArt) }

@Composable
internal fun PersonRow(person: PersonHit, onClick: () -> Unit) =
    ResultRow(person.name, person.libraries.joinToString(" · "), person.server.name, onClick) { Avatar(person.name, person.thumb, HitArt) }

/** One result: its picture, what it is, and the server that has it. */
@Composable
private fun ResultRow(title: String, detail: String, server: String, onClick: () -> Unit, art: @Composable () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        Modifier.fillMaxWidth().clickable(role = Role.Button, onClick = onClick).heightIn(min = HitHeight).padding(horizontal = spacing.gutter, vertical = spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
    ) {
        Box(Modifier.size(HitArt, HitHeight), contentAlignment = Alignment.Center) { art() }
        Column(Modifier.weight(1f)) {
            Text(title, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (detail.isNotEmpty()) Text(detail, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        Text(
            server,
            style = MaterialTheme.typography.bodySmall,
            color = palette.textSecondary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.widthIn(max = Multiplex.viewport.width * SERVER_FRACTION),
        )
    }
}
