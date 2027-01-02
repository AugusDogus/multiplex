package gg.multiplex.android.ui.primitives

import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentHeight
import androidx.compose.foundation.layout.wrapContentWidth
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens
import kotlin.math.ceil

private const val PULSE_LOW = 0.45f
private const val PULSE_MS = 900

/** Counts what is missing from a page whose server is gone, until it is back. */
@Stable
class Missing {
    var count by mutableIntStateOf(0)

    /** Set while that is all there would be to show, and the page says why in its middle instead. */
    var whole by mutableIntStateOf(0)
}

/** Set while the server is gone, so that nothing is on its way. A skeleton then stands still, and counts as missing. */
val LocalMissing = compositionLocalOf<Missing?> { null }

@Composable
internal fun CountMissing(missing: Missing) = DisposableEffect(missing) {
    missing.count++
    onDispose { missing.count-- }
}

/** What TalkBack says of the shape of something: that it loads, by [label], or that it waits for its server. */
@Composable
internal fun skeletonLabel(label: String): String = if (LocalMissing.current != null) "Not here yet" else label

/** A quietly pulsing block in the shape of what is loading; still under reduced motion and while the server is gone. */
@Composable
fun Skeleton(modifier: Modifier = Modifier) {
    val block = Modifier.clip(Multiplex.tileShape).background(Multiplex.palette.surface3)
    val missing = LocalMissing.current
    if (missing != null) CountMissing(missing)
    if (Multiplex.env.reducedMotion || missing != null) return Box(modifier.then(block))
    val pulse by rememberInfiniteTransition(label = "skeleton").animateFloat(
        initialValue = 1f,
        targetValue = PULSE_LOW,
        animationSpec = infiniteRepeatable(tween(PULSE_MS), RepeatMode.Reverse),
        label = "pulse",
    )
    Box(modifier.graphicsLayer { alpha = pulse }.then(block))
}

/** A block in the place of one line of text in [style], exactly as tall as that line, so nothing moves when the words come. */
@Composable
fun SkeletonLine(style: TextStyle, modifier: Modifier = Modifier) = Box(modifier) {
    Text("", style = style, maxLines = 1)
    Skeleton(Modifier.matchParentSize().padding(vertical = Multiplex.spacing.quarter / 2))
}

/** The [title] and the line under it of a row. */
@Composable
internal fun SkeletonText(title: TextStyle, detail: TextStyle?) = Column {
    SkeletonLine(title, Modifier.fillMaxWidth(SHORT_LINE))
    if (detail != null) SkeletonLine(detail, Modifier.fillMaxWidth(SHORT_LINE / 2))
}

/** The fewest rows a skeleton has. */
private const val LEAST_ROWS = 4

/** How many rows, each [row] tall with its gap, run past the bottom of the window. */
@Composable
internal fun rowsPastEdge(row: Dp): Int = pastEdge(Multiplex.viewport.height, row)

internal fun pastEdge(window: Dp, row: Dp): Int = maxOf(LEAST_ROWS, ceil(window / row).toInt() + 1)

/** A stack of skeleton rows, each [row] tall, that the bottom of the window cuts off. [label] is what TalkBack says. */
@Composable
internal fun SkeletonStack(label: String, row: Dp, modifier: Modifier = Modifier, gap: Dp = 0.dp, content: @Composable (Int) -> Unit) {
    val said = skeletonLabel(label)
    Column(
        modifier.clearAndSetSemantics { contentDescription = said }.wrapContentHeight(Alignment.Top, unbounded = true),
        verticalArrangement = Arrangement.spacedBy(gap),
    ) { repeat(rowsPastEdge(row + gap)) { content(it) } }
}

/** How tall the artwork of a tile is. */
private fun artHeight(width: Dp, aspect: MultiplexAspect): Dp = width / aspect.ratio

/** A poster and its two caption lines. */
@Composable
fun TileSkeleton(width: Dp, aspect: MultiplexAspect = MultiplexTokens.Primitive.TilePoster, modifier: Modifier = Modifier) {
    Column(modifier.width(width)) {
        Skeleton(Modifier.fillMaxWidth().aspectRatio(aspect.ratio))
        Spacer(Modifier.height(Multiplex.spacing.half))
        SkeletonLine(MaterialTheme.typography.labelLarge, Modifier.fillMaxWidth())
        SkeletonLine(MaterialTheme.typography.labelMedium, Modifier.fillMaxWidth(SHORT_LINE))
    }
}

/** A shelf's title and its first posters, running off the edge as the shelf will. */
@Composable
private fun ShelfSkeleton() {
    val spacing = Multiplex.spacing
    val width = posterWidth()
    Column(Modifier.fillMaxWidth().padding(start = spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        SkeletonLine(MaterialTheme.typography.headlineMedium, Modifier.width(width))
        Row(Modifier.padding(vertical = spacing.quarter).wrapContentWidth(Alignment.Start, unbounded = true), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            repeat((Multiplex.viewport.width / width).toInt() + 1) { TileSkeleton(width) }
        }
    }
}

/** The gap between the shelves of a page. */
internal val shelfGap: Dp @Composable get() = Multiplex.spacing.gutter + Multiplex.spacing.half

/** Shelves down past the bottom of the window. [label] is what TalkBack says. */
@Composable
internal fun ShelvesSkeleton(label: String, modifier: Modifier = Modifier) =
    SkeletonStack(label, artHeight(posterWidth(), MultiplexTokens.Primitive.TilePoster), modifier, shelfGap) { ShelfSkeleton() }

/** Lines of [columns] tiles, each [width] wide, that run past the bottom of the window. */
@Composable
internal fun tilesPastEdge(columns: Int, width: Dp, aspect: MultiplexAspect = MultiplexTokens.Primitive.TilePoster): Int = columns * rowsPastEdge(artHeight(width, aspect))

private const val SHORT_LINE = 0.6f
