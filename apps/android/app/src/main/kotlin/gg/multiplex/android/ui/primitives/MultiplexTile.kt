package gg.multiplex.android.ui.primitives

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.hoverable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.interaction.collectIsHoveredAsState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

/**
 * Poster / still / album / photo tile with the Multiplex Lift: scale and accent outline + glow on
 * focus (D-pad, keyboard), a softer lift on hover, and a quick press-in on touch. Motion snaps
 * under reduced motion.
 */
@Composable
fun MultiplexTile(
    title: String,
    imagePath: String?,
    aspect: MultiplexAspect,
    width: Dp,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    /** Quiet lines under the title: a year, or an episode's name and number. */
    lines: List<String> = emptyList(),
    progress: Float? = null,
    badge: (@Composable () -> Unit)? = null,
    /** The overflow button in the top corner, over the artwork. */
    menu: (@Composable () -> Unit)? = null,
    /** Drawn over the artwork and under the hairline, inside the tile's shape. */
    overlay: (@Composable BoxScope.() -> Unit)? = null,
    onClickLabel: String? = null,
    /** A secondary action on long press, such as a tile's context menu; [onLongClickLabel] names it for accessibility. */
    onLongClick: (() -> Unit)? = null,
    onLongClickLabel: String? = null,
) {
    val interaction = remember { MutableInteractionSource() }
    val focused by interaction.collectIsFocusedAsState()
    val hovered by interaction.collectIsHoveredAsState()
    val target = when {
        focused -> MultiplexTokens.Focus.Scale
        hovered -> MultiplexTokens.Focus.HoverScale
        else -> 1f
    }
    val scale by animateFloatAsState(target, Multiplex.liftSpec(), label = "lift")
    val shape = Multiplex.tileShape
    val density = LocalDensity.current
    val heightDp = width / aspect.ratio
    val url = imagePath?.let { path ->
        with(density) { LocalImages.current.url(path, width.toPx(), heightDp.toPx()) }
    }

    Column(modifier = modifier.width(width)) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(aspect.ratio)
                .pressScale(interaction)
                .graphicsLayer {
                    scaleX = scale
                    scaleY = scale
                }
                .then(
                    if (focused) {
                        Modifier
                            .shadow(MultiplexTokens.Focus.GlowRadius, shape, ambientColor = MultiplexTokens.Focus.GlowColor, spotColor = MultiplexTokens.Focus.GlowColor)
                            .border(MultiplexTokens.Focus.OutlineWidth, MultiplexTokens.Focus.OutlineColor, shape)
                    } else {
                        Modifier
                    },
                )
                .clip(shape)
                .hoverable(interaction)
                .combinedClickable(
                    interactionSource = interaction,
                    indication = null,
                    onClickLabel = onClickLabel,
                    onLongClickLabel = onLongClickLabel,
                    onLongClick = onLongClick,
                    onClick = onClick,
                ),
        ) {
            Surface(color = Multiplex.palette.surface3, modifier = Modifier.matchParentSize()) {}
            MultiplexArtwork(url, aspect, contentDescription = title, modifier = Modifier.matchParentSize())
            overlay?.invoke(this)
            badge?.let { Box(Modifier.align(Alignment.TopStart)) { it() } }
            menu?.let { Box(Modifier.align(Alignment.TopEnd)) { it() } }
            progress?.let { TileProgress(it, Modifier.align(Alignment.BottomCenter)) }
            // Specular hairline so dark artwork never melts into the canvas.
            Box(Modifier.matchParentSize().border(Dp.Hairline, Multiplex.palette.textPrimary.copy(alpha = Multiplex.HAIRLINE_ALPHA), shape))
        }
        Spacer(Modifier.height(Multiplex.spacing.half))
        // softWrap off ellipsizes mid-word (`The Fresh Prince of…`), never after a dangling space.
        Text(tileTitle(title), style = MaterialTheme.typography.labelLarge, color = Multiplex.palette.textPrimary, maxLines = 1, softWrap = false, overflow = TextOverflow.Ellipsis)
        lines.forEach {
            Text(it, style = MaterialTheme.typography.labelMedium, color = Multiplex.palette.textSecondary, maxLines = 1, softWrap = false, overflow = TextOverflow.Ellipsis)
        }
    }
}

/** Plex's trailing year disambiguator, `86 Eighty-Six (2021)`. */
private val TRAILING_YEAR = Regex("""\s*\(\d{4}\)$""")

/**
 * A tile caption without Plex's trailing `(YYYY)` disambiguator: under a poster the year is either
 * the subtitle already or noise that pushes the real title into an ellipsis.
 */
fun tileTitle(title: String): String = title.replace(TRAILING_YEAR, "").ifEmpty { title }

/** How dark the artwork gets behind the resume bar, and the bar's own track. */
private const val PROGRESS_SCRIM_ALPHA = 0.6f
private const val PROGRESS_TRACK_ALPHA = 0.4f

/** Resume progress along the poster's bottom edge, over a short fade so the bar reads on any artwork. */
@Composable
internal fun TileProgress(progress: Float, modifier: Modifier = Modifier) {
    val scrim = Multiplex.darkPalette
    Column(modifier.fillMaxWidth()) {
        Box(
            Modifier.fillMaxWidth().height(Multiplex.spacing.gutter * 2)
                .background(Brush.verticalGradient(listOf(scrim.canvas.copy(alpha = 0f), scrim.canvas.copy(alpha = PROGRESS_SCRIM_ALPHA)))),
            contentAlignment = Alignment.BottomStart,
        ) {
            Box(Modifier.fillMaxWidth().height(MultiplexTokens.Primitive.TransportScrubberHeightPx.dp).background(scrim.canvas.copy(alpha = PROGRESS_TRACK_ALPHA))) {
                Box(Modifier.fillMaxHeight().fillMaxWidth(progress.coerceIn(0f, 1f)).background(scrim.accent))
            }
        }
    }
}

/** The least posters a page held upright has side by side. */
private const val MIN_COLUMNS = 3

/** How wide a poster is at least on a tablet held upright, which shows more of them instead of larger ones. */
private val LeastTabletPoster = 132.dp

/** Posters side by side on a page held upright: three on phones, and as many as fit on a tablet. */
@Composable
internal fun portraitColumns(): Int {
    val gap = Multiplex.spacing.half
    return maxOf(MIN_COLUMNS, ((Multiplex.viewport.width - Multiplex.spacing.gutter * 2 + gap) / (LeastTabletPoster + gap)).toInt())
}

/** Share of a phone's width a still or a photo takes, which needs more than a poster to be as legible. */
private const val WIDE_TILE_FRACTION = 0.574f
private val MaxWideTile = 252.dp

/** The one width of posters, in shelves as in grids: on a page held upright whole columns, so that a shelf shows the edge of one more, and the tier's poster on wide screens. */
@Composable
fun posterWidth(aspect: MultiplexAspect = MultiplexTokens.Primitive.TilePoster): Dp {
    val viewport = Multiplex.viewport
    if (viewport.isExpanded) return viewport.logical(Multiplex.env.caps.posterHeight) * aspect.ratio
    if (aspect.ratio > 1f) return minOf(viewport.width * WIDE_TILE_FRACTION, MaxWideTile)
    val columns = portraitColumns()
    return (viewport.width - Multiplex.spacing.gutter * 2 - Multiplex.spacing.half * (columns - 1)) / columns
}
