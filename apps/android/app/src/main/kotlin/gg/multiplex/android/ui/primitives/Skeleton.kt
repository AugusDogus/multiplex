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
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentWidth
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

private const val PULSE_LOW = 0.45f
private const val PULSE_MS = 900

/** A quietly pulsing block in the shape of what is loading; still under reduced motion. */
@Composable
fun Skeleton(modifier: Modifier = Modifier) {
    val still = Multiplex.env.reducedMotion
    val pulse by rememberInfiniteTransition(label = "skeleton").animateFloat(
        initialValue = 1f,
        targetValue = PULSE_LOW,
        animationSpec = infiniteRepeatable(tween(PULSE_MS), RepeatMode.Reverse),
        label = "pulse",
    )
    Box(modifier.graphicsLayer { alpha = if (still) 1f else pulse }.clip(Multiplex.tileShape).background(Multiplex.palette.surface3))
}

/** A poster and its two caption lines. */
@Composable
fun TileSkeleton(width: Dp, aspect: MultiplexAspect = MultiplexTokens.Primitive.TilePoster, modifier: Modifier = Modifier) {
    val spacing = Multiplex.spacing
    Column(modifier.width(width), verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
        Skeleton(Modifier.fillMaxWidth().aspectRatio(aspect.ratio))
        Skeleton(Modifier.fillMaxWidth().height(spacing.half + spacing.quarter))
        Skeleton(Modifier.fillMaxWidth(SHORT_LINE).height(spacing.half + spacing.quarter))
    }
}

/** A shelf's title and its first posters, running off the edge as the shelf will. [label] is what TalkBack says. */
@Composable
fun ShelfSkeleton(label: String, modifier: Modifier = Modifier, titled: Boolean = true) {
    val spacing = Multiplex.spacing
    val width = posterWidth()
    Column(
        modifier.fillMaxWidth().padding(start = spacing.gutter).clearAndSetSemantics { contentDescription = label },
        verticalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        if (titled) Skeleton(Modifier.width(width).height(spacing.gutter + spacing.quarter))
        Row(Modifier.wrapContentWidth(Alignment.Start, unbounded = true), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            repeat((Multiplex.viewport.width / width).toInt() + 1) { TileSkeleton(width) }
        }
    }
}

private const val SHORT_LINE = 0.6f
