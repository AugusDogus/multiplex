package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import coil3.compose.AsyncImage
import coil3.compose.LocalPlatformContext
import coil3.request.ImageRequest
import coil3.request.allowHardware
import coil3.size.Precision
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/**
 * Share of the hero, from the top, covered by the top scrim: enough for the status bar, the `⌘`
 * mark and the floating server, search and profile controls on every phone and tablet layout.
 */
private const val TOP_SCRIM_FRACTION = 0.34f

/** Where the top scrim still holds most of its strength, so bright art never reaches the chrome. */
private const val TOP_SCRIM_HOLD_STOP = 0.5f
private const val TOP_SCRIM_HOLD_SHARE = 0.65f

/**
 * Phone share of the token hero height: 62vh x 0.66 = ~41vh, a compact hero that bleeds behind the
 * status bar and floating top chrome and still leaves Continue Watching fully in view.
 */
private const val COMPACT_HERO_SCALE = 0.66f

/** Where the bottom melt starts: high enough that the eyebrow, title and meta sit on darkened art. */
private const val MELT_START_STOP = 0.2f

/** Where the bottom melt reaches most of the token scrim strength before closing to pure canvas. */
private const val MELT_MID_STOP = 0.55f
private const val MELT_MID_SHARE = 0.7f

/** Hero height: the token on wide screens, the compact share of it on phones. */
@Composable
fun heroHeight(): Dp {
    val viewport = Multiplex.viewport
    return viewport.vh(MultiplexTokens.Primitive.HeroHeightVh) * if (viewport.isExpanded) 1f else COMPACT_HERO_SCALE
}

/**
 * Full-bleed backdrop hero with an optional eyebrow, a bold title, an optional metadata line
 * ([meta], `S10 E10 · The White Hole`), an optional summary and actions. The backdrop is
 * cropped from the top, where faces and subjects usually sit; a top-down scrim keeps the status
 * bar and floating top controls legible, and a bottom-up scrim melts into pure canvas so the hero
 * never ends on a hard edge.
 */
@Composable
fun MultiplexHero(
    title: String,
    backdropPath: String?,
    modifier: Modifier = Modifier,
    overline: String? = null,
    meta: String? = null,
    summary: String? = null,
    actions: @Composable RowScope.() -> Unit = {},
) {
    val viewport = Multiplex.viewport
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val height = heroHeight()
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
                    TOP_SCRIM_HOLD_STOP to palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity * TOP_SCRIM_HOLD_SHARE),
                    1f to palette.canvas.copy(alpha = 0f),
                ),
            ),
        )
        Box(
            Modifier.fillMaxSize().background(
                Brush.verticalGradient(
                    MELT_START_STOP to palette.canvas.copy(alpha = 0f),
                    MELT_MID_STOP to palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity * MELT_MID_SHARE),
                    1f to palette.canvas,
                ),
            ),
        )
        Column(
            Modifier.align(Alignment.BottomStart).padding(spacing.gutter).fillMaxWidth(),
            verticalArrangement = Arrangement.spacedBy(spacing.quarter),
        ) {
            overline?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
            Text(title, style = MaterialTheme.typography.displaySmall, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
            meta?.let { Text(it, style = MaterialTheme.typography.bodyLarge, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
            summary?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = if (viewport.isExpanded) 3 else 2, overflow = TextOverflow.Ellipsis) }
            Row(
                Modifier.padding(top = spacing.half),
                horizontalArrangement = Arrangement.spacedBy(spacing.half),
                content = actions,
            )
        }
    }
}

/** The signature solid pill (Resume, Play): textPrimary fill, canvas label. */
@Composable
fun HeroPrimaryButton(label: String, icon: ImageVector, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val interaction = remember { MutableInteractionSource() }
    Button(
        onClick = onClick,
        colors = ButtonDefaults.buttonColors(containerColor = palette.textPrimary, contentColor = palette.canvas),
        interactionSource = interaction,
        modifier = Modifier.pressScale(interaction),
    ) {
        Icon(icon, null, Modifier.size(ButtonDefaults.IconSize))
        Spacer(Modifier.width(ButtonDefaults.IconSpacing))
        Text(label, maxLines = 1)
    }
}

/** The signature translucent glass pill (Watch Together): dark canvas tint with a hairline edge. */
@Composable
fun HeroGlassButton(label: String, icon: ImageVector, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val interaction = remember { MutableInteractionSource() }
    Button(
        onClick = onClick,
        colors = ButtonDefaults.buttonColors(containerColor = palette.canvas.copy(alpha = GLASS_BUTTON_ALPHA), contentColor = palette.textPrimary),
        border = BorderStroke(Dp.Hairline, palette.textPrimary.copy(alpha = GLASS_EDGE_ALPHA)),
        interactionSource = interaction,
        modifier = Modifier.pressScale(interaction),
    ) {
        Icon(icon, null, Modifier.size(ButtonDefaults.IconSize))
        Spacer(Modifier.width(ButtonDefaults.IconSpacing))
        Text(label, maxLines = 1)
    }
}

/** Dense enough to read the label over a bright backdrop, thin enough to stay glass. */
private const val GLASS_BUTTON_ALPHA = 0.45f

/** Hairline that holds the glass pill's shape over dark artwork. */
private const val GLASS_EDGE_ALPHA = 0.24f
