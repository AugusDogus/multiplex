package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextOverflow
import coil3.compose.AsyncImage
import coil3.compose.LocalPlatformContext
import coil3.request.ImageRequest
import coil3.request.allowHardware
import coil3.size.Precision
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/**
 * Share of the hero, from the top, covered by the top scrim: enough for the status bar and the
 * floating server, search and profile controls on every phone and tablet layout.
 */
private const val TOP_SCRIM_FRACTION = 0.32f

/**
 * Full-bleed backdrop hero with a canvas scrim and title, summary and actions. The backdrop is
 * cropped from the top, where faces and subjects usually sit, and a top-down scrim keeps the
 * status bar and floating top controls legible over any artwork.
 */
@Composable
fun MultiplexHero(
    title: String,
    backdropPath: String?,
    modifier: Modifier = Modifier,
    overline: String? = null,
    summary: String? = null,
    actions: @Composable RowScope.() -> Unit = {},
) {
    val viewport = Multiplex.viewport
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    // Leave room for the complete first shelf above the floating navigation bar.
    val height = viewport.vh(MultiplexTokens.Primitive.HeroHeightVh) * if (viewport.isExpanded) 1f else 0.75f
    // Request the backdrop at the device's native pixel size,
    // and decode it exactly there, so it is never a smaller image upscaled on screen.
    val density = LocalDensity.current
    val widthPx = with(density) { viewport.width.roundToPx() }
    val heightPx = with(density) { height.roundToPx() }
    val url = backdropPath?.let { path -> LocalImages.current.url(path, widthPx.toFloat(), heightPx.toFloat()) }
    Box(modifier.fillMaxWidth().height(height)) {
        if (url != null) {
            AsyncImage(
                model = ImageRequest.Builder(LocalPlatformContext.current)
                    .data(url)
                    .size(widthPx, heightPx)
                    .precision(Precision.EXACT)
                    .allowHardware(true)
                    .build(),
                contentDescription = null,
                contentScale = ContentScale.Crop,
                alignment = Alignment.TopCenter,
                modifier = Modifier.fillMaxSize(),
            )
        }
        Box(
            Modifier.fillMaxWidth().fillMaxHeight(TOP_SCRIM_FRACTION).background(
                Brush.verticalGradient(
                    0f to palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity),
                    1f to palette.canvas.copy(alpha = 0f),
                ),
            ),
        )
        Box(
            Modifier.fillMaxSize().background(
                Brush.verticalGradient(
                    0f to palette.canvas.copy(alpha = 0f),
                    1f to palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity),
                ),
            ),
        )
        Column(
            Modifier.align(Alignment.BottomStart).padding(spacing.gutter).fillMaxWidth(),
            verticalArrangement = Arrangement.spacedBy(spacing.quarter),
        ) {
            overline?.let { Text(it, style = MaterialTheme.typography.labelLarge, color = palette.accent, maxLines = 1, overflow = TextOverflow.Ellipsis) }
            Text(title, style = MaterialTheme.typography.displaySmall, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
            summary?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = if (viewport.isExpanded) 3 else 2, overflow = TextOverflow.Ellipsis) }
            Row(horizontalArrangement = Arrangement.spacedBy(spacing.half), content = actions)
        }
    }
}
