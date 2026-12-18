package gg.multiplex.android.ui.primitives

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.hoverable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.interaction.collectIsHoveredAsState
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.material3.LinearProgressIndicator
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
 * focus (D-pad, keyboard), a softer lift on hover and press. Motion snaps under reduced motion.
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
) {
    val interaction = remember { MutableInteractionSource() }
    val focused by interaction.collectIsFocusedAsState()
    val hovered by interaction.collectIsHoveredAsState()
    val pressed by interaction.collectIsPressedAsState()
    val target = when {
        focused -> MultiplexTokens.Focus.Scale
        hovered || pressed -> MultiplexTokens.Focus.HoverScale
        else -> 1f
    }
    val scale by animateFloatAsState(target, Multiplex.liftSpec(), label = "lift")
    val shape = Multiplex.tileShape
    val density = LocalDensity.current
    val heightDp = width / aspect.ratio
    val url = imagePath?.let { path ->
        with(density) { LocalImages.current.url(path, width.toPx(), heightDp.toPx()) }
    }

    Column(
        modifier = modifier.width(width),
        verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter),
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(aspect.ratio)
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
                .clickable(interactionSource = interaction, indication = null, onClick = onClick),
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
            badge?.let { Box(Modifier.align(Alignment.TopStart)) { it() } }
            progress?.let {
                LinearProgressIndicator(
                    progress = { it },
                    color = Multiplex.palette.accent,
                    trackColor = Multiplex.palette.surface4,
                    modifier = Modifier.align(Alignment.BottomCenter).fillMaxWidth().height(MultiplexTokens.Primitive.TransportScrubberHeightPx.dp),
                )
            }
        }
        Text(title, style = MaterialTheme.typography.labelLarge, color = Multiplex.palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        subtitle?.let {
            Text(it, style = MaterialTheme.typography.labelMedium, color = Multiplex.palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
    }
}

/** Poster height from the tier's poster token, scaled to the viewport. */
@Composable
fun posterWidth(aspect: MultiplexAspect = MultiplexTokens.Primitive.TilePoster): Dp {
    val caps = Multiplex.env.caps
    return Multiplex.viewport.logical(caps.posterHeight) * aspect.ratio
}
