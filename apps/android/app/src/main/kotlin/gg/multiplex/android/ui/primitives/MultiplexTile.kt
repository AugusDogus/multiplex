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
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import coil3.compose.AsyncImage
import coil3.compose.LocalPlatformContext
import coil3.request.ImageRequest
import coil3.request.allowHardware
import coil3.request.crossfade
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
    subtitle: String? = null,
    progress: Float? = null,
    badge: (@Composable () -> Unit)? = null,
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
            if (url != null) {
                AsyncImage(
                    model = ImageRequest.Builder(LocalPlatformContext.current)
                        .data(url)
                        .allowHardware(true)
                        .crossfade(MultiplexTokens.Motion.LiftMs)
                        .build(),
                    contentDescription = title,
                    contentScale = ContentScale.Crop,
                    modifier = Modifier.matchParentSize(),
                )
            }
            overlay?.invoke(this)
            badge?.let { Box(Modifier.align(Alignment.TopStart)) { it() } }
            progress?.let { TileProgress(it, Modifier.align(Alignment.BottomCenter)) }
            // Specular hairline so dark artwork never melts into the canvas.
            Box(Modifier.matchParentSize().border(Dp.Hairline, Multiplex.palette.textPrimary.copy(alpha = Multiplex.HAIRLINE_ALPHA), shape))
        }
        Spacer(Modifier.height(Multiplex.spacing.half))
        // softWrap off ellipsizes mid-word (`The Fresh Prince of…`), never after a dangling space.
        Text(tileTitle(title), style = MaterialTheme.typography.labelLarge, color = Multiplex.palette.textPrimary, maxLines = 1, softWrap = false, overflow = TextOverflow.Ellipsis)
        subtitle?.let {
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

/** Where the progress vignette reaches half strength, so the pill sits on a deep, even base. */
private const val PROGRESS_SCRIM_MID_STOP = 0.45f
private const val PROGRESS_SCRIM_MID_ALPHA = 0.55f
private const val PROGRESS_SCRIM_ALPHA = 0.9f

/** Unfilled track over the vignette: visible on any poster, still clearly quieter than the fill. */
private const val PROGRESS_TRACK_ALPHA = 0.32f

/**
 * Resume progress as a pill inset in the poster's bottom edge, over a deep vignette so the bright
 * fill reads on any artwork. The player scrubber's height, so it is legible at poster size.
 */
@Composable
private fun TileProgress(progress: Float, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Box(
        modifier
            .fillMaxWidth()
            .background(
                Brush.verticalGradient(
                    0f to Color.Transparent,
                    PROGRESS_SCRIM_MID_STOP to palette.canvas.copy(alpha = PROGRESS_SCRIM_MID_ALPHA),
                    1f to palette.canvas.copy(alpha = PROGRESS_SCRIM_ALPHA),
                ),
            )
            .padding(start = spacing.half, end = spacing.half, top = spacing.gutter + spacing.half, bottom = spacing.half),
    ) {
        Box(
            Modifier
                .fillMaxWidth()
                .height(MultiplexTokens.Primitive.TransportScrubberHeightPx.dp)
                .clip(CircleShape)
                .background(palette.textPrimary.copy(alpha = PROGRESS_TRACK_ALPHA)),
        ) {
            Box(Modifier.fillMaxHeight().fillMaxWidth(progress.coerceIn(0f, 1f)).clip(CircleShape).background(palette.accent))
        }
    }
}

/**
 * Poster width scaled to the viewport. On compact phones, sized so 3 crisp posters fit across
 * with a subtle peek of the 4th (matching high-density native media apps).
 */
@Composable
fun posterWidth(aspect: MultiplexAspect = MultiplexTokens.Primitive.TilePoster): Dp {
    val viewport = Multiplex.viewport
    if (!viewport.isExpanded && aspect == MultiplexTokens.Primitive.TilePoster) {
        val spacing = Multiplex.spacing
        val available = viewport.width - spacing.gutter * 2 - spacing.half * 2
        return (available / 3.12f).coerceAtLeast(viewport.logical(Multiplex.env.caps.posterHeight) * aspect.ratio * 0.65f)
    }
    val caps = Multiplex.env.caps
    return viewport.logical(caps.posterHeight) * aspect.ratio
}
