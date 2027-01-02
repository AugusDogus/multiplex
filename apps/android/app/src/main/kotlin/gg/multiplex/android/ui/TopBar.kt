package gg.multiplex.android.ui

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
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
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.ui.primitives.MultiplexLogo
import gg.multiplex.android.ui.primitives.SkeletonLine
import gg.multiplex.android.ui.theme.Multiplex

/** Height of the top bar's row, under the status bar. Large text makes it taller. */
private val BarHeight: Dp = 60.dp
private val LogoSize: Dp = 22.dp
private val HairlineHeight = 1.dp
private const val HAIRLINE_ALPHA = 0.1f

/** One step of the path to a page. The last one is the page itself and leads nowhere. */
internal data class Crumb(val label: String, val onClick: (() -> Unit)? = null)

/**
 * The top bar over every screen, with a hairline under it. [clear] fades it out while a page's
 * artwork is behind it. One that is [tall] keeps to the height of what is in it.
 */
@Composable
internal fun TopBar(clear: Boolean, modifier: Modifier = Modifier, tall: Boolean = false, content: @Composable () -> Unit) {
    val palette = Multiplex.palette
    val shown by animateFloatAsState(if (clear) 0f else 1f, Multiplex.liftSpec(), label = "topBar")
    Column(modifier.fillMaxWidth().drawBehind { drawRect(palette.canvas, alpha = shown.coerceIn(0f, 1f)) }.statusBarsPadding()) {
        Box(Modifier.fillMaxWidth().heightIn(min = if (tall) Dp.Unspecified else BarHeight), contentAlignment = Alignment.CenterStart) { content() }
        Box(Modifier.fillMaxWidth().height(HairlineHeight).drawBehind { drawRect(palette.textPrimary, alpha = HAIRLINE_ALPHA * shown.coerceIn(0f, 1f)) })
    }
}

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

@Composable
internal fun BarTitle(title: String) {
    Text(
        title,
        style = MaterialTheme.typography.bodyLarge,
        color = Multiplex.palette.textPrimary,
        maxLines = 1,
        overflow = TextOverflow.Ellipsis,
        modifier = Modifier.padding(horizontal = Multiplex.spacing.gutter).semantics { heading() },
    )
}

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

/** How far the page of a library is scrolled, which takes the library's name along and leaves its tabs. */
@Stable
internal class TitleScroll {
    /** How tall the row with the name is, in px. */
    var height by mutableIntStateOf(0)

    /** How far the open page is from its top, in px. */
    var page by mutableStateOf<(() -> Int)?>(null)

    /** Where the bar is for it. Read it while drawing, so that scrolling does no more than that. */
    fun shift(): Float = -(page?.invoke() ?: 0).coerceIn(0, height).toFloat()
}

internal val LocalTitleScroll = staticCompositionLocalOf { TitleScroll() }

/** Has the name of the open library scroll away with what [scrolled] counts. */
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

/** The open library's name and server, which open the switcher. */
@Composable
internal fun LibraryTitle(source: LibrarySource, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(
        modifier
            .padding(start = spacing.gutter - spacing.half, end = spacing.gutter - spacing.half, top = spacing.half)
            .clip(Multiplex.tileShape)
            .clickable(role = Role.DropdownList, onClickLabel = "Switch library", onClick = onClick)
            .padding(horizontal = spacing.half),
    ) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            Text(source.title, Modifier.weight(1f, fill = false).semantics { heading() }, style = MaterialTheme.typography.displayMedium, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Box(Modifier.size(ChevronDisc).background(palette.surface3, CircleShape), contentAlignment = Alignment.Center) {
                Icon(Icons.Default.KeyboardArrowDown, null, Modifier.size(ChevronDisc - spacing.half), tint = palette.textPrimary)
            }
        }
        Text(source.place, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

private const val NAME_FRACTION = 0.4f

/** A library's name and server while neither is known. */
@Composable
internal fun TitleSkeleton(modifier: Modifier = Modifier) {
    val spacing = Multiplex.spacing
    Column(modifier.padding(start = spacing.gutter, end = spacing.gutter, top = spacing.half)) {
        SkeletonLine(MaterialTheme.typography.displayMedium, Modifier.fillMaxWidth(NAME_FRACTION))
        SkeletonLine(MaterialTheme.typography.bodySmall, Modifier.fillMaxWidth(NAME_FRACTION / 2))
    }
}
