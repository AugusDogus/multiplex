package gg.multiplex.android.ui

import androidx.compose.animation.core.animate
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.outlined.BookmarkBorder
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.nestedscroll.NestedScrollConnection
import androidx.compose.ui.input.nestedscroll.NestedScrollSource
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.Velocity
import androidx.compose.ui.unit.dp
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.SkeletonLine
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.screens.Drawer
import gg.multiplex.android.ui.screens.WATCHLIST
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.auth.PlexUser

/** Height of the top bar's row, under the status bar. Large text makes it taller. */
internal val BarHeight: Dp = 48.dp
private val LogoSize: Dp = 22.dp

/** How much of the page the fade behind the bar covers, at the clock and at the bar's lower edge. */
private const val FADE_TOP_ALPHA = 0.94f
private const val FADE_EDGE_ALPHA = 0.8f

/** One step of the path to a page. The last one is the page itself and leads nowhere. */
internal data class Crumb(val label: String, val onClick: (() -> Unit)? = null)

/** The top bar over every screen. What is behind it shows through [TopFade]. */
@Composable
internal fun TopBar(modifier: Modifier = Modifier, content: @Composable () -> Unit) =
    Box(modifier.fillMaxWidth().statusBarsPadding().heightIn(min = BarHeight), contentAlignment = Alignment.CenterStart) { content() }

/**
 * Softens the page under the clock and the bar, down to [edge] px and a little further. [clear]
 * takes it away while a page's artwork is behind it.
 */
@Composable
internal fun TopFade(clear: Boolean, edge: () -> Float, modifier: Modifier = Modifier) {
    val canvas = Multiplex.palette.canvas
    val tail = Multiplex.spacing.gutter
    val shown by animateFloatAsState(if (clear) 0f else 1f, Multiplex.liftSpec(), label = "topFade")
    Canvas(modifier.fillMaxSize()) {
        val solid = edge()
        val height = solid + tail.toPx()
        val fade = Brush.verticalGradient(0f to canvas.copy(alpha = FADE_TOP_ALPHA), solid / height to canvas.copy(alpha = FADE_EDGE_ALPHA), 1f to canvas.copy(alpha = 0f), endY = height)
        drawRect(fade, size = Size(size.width, height), alpha = shown.coerceIn(0f, 1f))
    }
}

/**
 * The bar of a place: its [name] at the left and the tools at the right, which are the same
 * everywhere. It goes up with the page and comes back with it.
 */
@Composable
internal fun PlaceBar(nav: Navigator, user: PlexUser?, name: @Composable () -> Unit) {
    val title = LocalTitleScroll.current
    Row(
        Modifier.fillMaxWidth().heightIn(min = BarHeight).onSizeChanged { title.height = it.height }.graphicsLayer { alpha = 1f + title.shift() / title.height.coerceAtLeast(1) },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(Modifier.weight(1f)) { name() }
        IconButton(onClick = { nav.push(Page.Watchlist) }) { Icon(Icons.Outlined.BookmarkBorder, WATCHLIST, Modifier.size(NavIconSize)) }
        IconButton(onClick = nav::openSearch) { Icon(Icons.Default.Search, SEARCH, Modifier.size(NavIconSize)) }
        // The picture stands on the gutter, and its button reaches past it.
        IconButton(onClick = { nav.drawer = Drawer.Account }, Modifier.padding(end = (Multiplex.spacing.gutter - (BarHeight - AccountPicture) / 2).coerceAtLeast(0.dp)).semantics { contentDescription = ACCOUNT }) {
            Avatar(user?.title.orEmpty(), user?.thumb, AccountPicture)
        }
    }
}

private val AccountPicture = 28.dp

internal const val SEARCH = "Search"
internal const val ACCOUNT = "Account"

/** The mark and name on Home. */
@Composable
internal fun Wordmark() {
    val palette = Multiplex.palette
    Row(
        Modifier.padding(horizontal = Multiplex.spacing.gutter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
    ) {
        MultiplexLogo(size = LogoSize, tint = palette.textPrimary, contentDescription = null)
        Text("Multiplex", style = MaterialTheme.typography.titleMedium, color = palette.textPrimary, modifier = Modifier.semantics { heading() })
    }
}

/** The name of a place, as large as a library's. */
@Composable
internal fun PlaceTitle(title: String) = Text(
    title,
    style = MaterialTheme.typography.headlineMedium,
    color = Multiplex.palette.textPrimary,
    maxLines = 1,
    overflow = TextOverflow.Ellipsis,
    modifier = Modifier.padding(start = Multiplex.spacing.gutter).semantics { heading() },
)

/** The name of a page, over what it is a part of, and the way back from it. */
@Composable
internal fun BarTitle(title: String, onBack: () -> Unit, of: String? = null) = Row(Modifier.padding(start = (Multiplex.spacing.gutter - ArrowMargin).coerceAtLeast(0.dp)), verticalAlignment = Alignment.CenterVertically) {
    IconButton(onClick = onBack) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back") }
    Column(Modifier.padding(end = Multiplex.spacing.gutter)) {
        Text(title, Modifier.semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        if (of != null) Text(of, style = MaterialTheme.typography.bodySmall, color = Multiplex.palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** Between the edge of an icon button and its glyph. */
private val ArrowMargin = 12.dp

/** `Movies › First Light`. A long path scrolls and starts at its end, where the page is named. */
@Composable
internal fun Breadcrumbs(crumbs: List<Crumb>) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val scroll = rememberScrollState()
    LaunchedEffect(crumbs.map { it.label }, scroll.maxValue) { scroll.scrollTo(scroll.maxValue) }
    Row(
        Modifier.horizontalScroll(scroll).padding(horizontal = spacing.half),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        crumbs.forEachIndexed { index, crumb ->
            if (index > 0) Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null, Modifier.size(spacing.gutter), tint = palette.textSecondary)
            Text(
                crumb.label,
                style = MaterialTheme.typography.bodyMedium,
                color = if (crumb.onClick == null) palette.textPrimary else palette.textSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier
                    .widthIn(max = Multiplex.viewport.width * MAX_CRUMB_FRACTION)
                    .clip(Multiplex.tileShape)
                    .then(if (crumb.onClick == null) Modifier else Modifier.clickable(role = Role.Button, onClick = crumb.onClick))
                    .padding(horizontal = spacing.half, vertical = spacing.half + spacing.quarter / 2),
            )
        }
    }
}

private const val MAX_CRUMB_FRACTION = 0.6f

/** How far the row with a place's name is up behind the clock. It goes with the page, and comes back as soon as the page is scrolled up. */
@Stable
internal class TitleScroll : NestedScrollConnection {
    /** How tall the row with the name is, in px. */
    var height by mutableIntStateOf(0)

    /** How far the open page is from its top, in px. */
    var page by mutableStateOf<(() -> Int)?>(null)

    private var hidden by mutableFloatStateOf(0f)

    /** Where the bar is. Never further up than the page is, which would leave a gap. Read it while drawing, so that scrolling does no more than that. */
    fun shift(): Float = 0f - hidden.coerceIn(0f, (page?.invoke() ?: 0).coerceIn(0, height).toFloat())

    /** For a page that was not scrolled yet, or is come back to. */
    fun show() {
        hidden = 0f
    }

    override fun onPostScroll(consumed: Offset, available: Offset, source: NestedScrollSource): Offset {
        hidden = (hidden - consumed.y).coerceIn(0f, height.toFloat())
        return Offset.Zero
    }

    /** It never stays halfway. */
    override suspend fun onPostFling(consumed: Velocity, available: Velocity): Velocity {
        val from = 0f - shift()
        if (from > 0f && from < height) animate(from, if (from > height / 2f) height.toFloat() else 0f) { at, _ -> hidden = at }
        return Velocity.Zero
    }
}

internal val LocalTitleScroll = staticCompositionLocalOf { TitleScroll() }

/** Has the name of the open place scroll away with what [scrolled] counts. */
@Composable
internal fun TitleFollows(state: Any, scrolled: () -> Int) {
    val title = LocalTitleScroll.current
    DisposableEffect(title, state) {
        title.page = scrolled
        onDispose { if (title.page === scrolled) title.page = null }
    }
}

@Composable
internal fun TitleFollows(state: LazyGridState) = TitleFollows(state) {
    state.layoutInfo.run { visibleItemsInfo.firstOrNull { it.index == 0 }?.let { -it.offset.y } ?: if (totalItemsCount == 0) 0 else Int.MAX_VALUE }
}

@Composable
internal fun TitleFollows(state: LazyListState) = TitleFollows(state) {
    state.layoutInfo.run { visibleItemsInfo.firstOrNull { it.index == 0 }?.let { -it.offset } ?: if (totalItemsCount == 0) 0 else Int.MAX_VALUE }
}

private val ChevronDisc = 28.dp

/** The name and server of what is open in a place, which open the list to switch to another. [what] that is, for TalkBack. */
@Composable
internal fun LibraryTitle(title: String, place: String, what: String, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(
        modifier
            .padding(start = spacing.gutter - spacing.half)
            .heightIn(min = BarHeight)
            .clip(Multiplex.tileShape)
            .clickable(role = Role.DropdownList, onClickLabel = "Switch $what", onClick = onClick)
            .padding(horizontal = spacing.half),
        verticalArrangement = Arrangement.Center,
    ) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            Text(title, Modifier.weight(1f, fill = false).semantics { heading() }, style = MaterialTheme.typography.headlineMedium, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Box(Modifier.size(ChevronDisc).background(palette.surface3, CircleShape), contentAlignment = Alignment.Center) {
                Icon(Icons.Default.KeyboardArrowDown, null, Modifier.size(ChevronDisc - spacing.half), tint = palette.textPrimary)
            }
        }
        Text(place, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

private const val NAME_FRACTION = 0.6f

/** A library's name and server while neither is known. */
@Composable
internal fun TitleSkeleton() = Column(Modifier.padding(start = Multiplex.spacing.gutter)) {
    SkeletonLine(MaterialTheme.typography.headlineMedium, Modifier.fillMaxWidth(NAME_FRACTION))
    SkeletonLine(MaterialTheme.typography.bodySmall, Modifier.fillMaxWidth(NAME_FRACTION / 2))
}
