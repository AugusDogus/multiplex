package gg.multiplex.android.ui.tv

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.tv.material3.Border
import androidx.tv.material3.ClickableSurfaceDefaults
import androidx.tv.material3.Glow
import androidx.tv.material3.Surface
import gg.multiplex.android.ui.LocalKnownServers
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.TileProgress
import gg.multiplex.android.ui.primitives.skeletonLabel
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

/** The shapes artwork comes in on television. */
internal enum class CardShape(val aspect: MultiplexAspect) {
    Poster(MultiplexTokens.Primitive.TilePoster),
    Still(MultiplexTokens.Primitive.TileStill),
    Square(MultiplexTokens.Primitive.TileAlbum),
    Photo(MultiplexTokens.Primitive.TilePhoto),
    Person(MultiplexTokens.Primitive.TileAlbum),
    ;

    val width: Dp
        @Composable get() = when (this) {
            Poster, Square -> Tv.poster
            Still -> Tv.still
            Photo -> Tv.poster / Poster.aspect.ratio
            Person -> Tv.avatar
        }

    companion object {
        /** The shape [type] is drawn in; an episode among other titles is drawn as its show. */
        fun of(type: String): CardShape = when (type) {
            "artist", "album", "track" -> Square
            "photo", "photoalbum" -> Photo
            "clip" -> Still
            else -> Poster
        }
    }
}

/** [path] on [server], sized for this screen. */
@Composable
internal fun serverImage(server: VerifiedServer?, path: String?, width: Dp, height: Dp): String? {
    val density = LocalDensity.current
    val reached = server?.let { LocalKnownServers.current[it.machineIdentifier] ?: it }
    return remember(reached, path, width, height, density) {
        if (reached == null || path == null) null else with(density) { LibraryClient.imageUrl(reached, path, width.toPx(), height.toPx()) }
    }
}

/**
 * Artwork that can be focused: it lifts, with an outline and a glow. A long press or the Menu key
 * opens its options.
 */
@Composable
internal fun TvCard(
    spot: FocusSpot,
    label: String,
    shape: CardShape,
    image: String?,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    width: Dp = shape.width,
    lines: List<String> = emptyList(),
    /** Whether [label] and [lines] are drawn under the artwork, rather than left to the page's title block. */
    captioned: Boolean = false,
    progress: Float? = null,
    watched: Boolean = false,
    onOptions: (() -> Unit)? = null,
    overlay: (@Composable BoxScope.() -> Unit)? = null,
) {
    val palette = Multiplex.palette
    val outline: Shape = if (shape == CardShape.Person) CircleShape else Tv.tileShape
    val lift = if (Multiplex.env.reducedMotion) 1f else MultiplexTokens.Focus.Scale
    Column(modifier.width(width), verticalArrangement = Arrangement.spacedBy(Tv.half)) {
        Surface(
            onClick = onClick,
            onLongClick = onOptions,
            modifier = Modifier
                .fillMaxWidth()
                .aspectRatio(shape.aspect.ratio)
                .onMenuKey(onOptions)
                .focusSpot(spot.row, spot.item)
                .semantics { contentDescription = (listOf(label) + lines).joinToString() },
            shape = ClickableSurfaceDefaults.shape(outline),
            colors = ClickableSurfaceDefaults.colors(containerColor = palette.surface2, focusedContainerColor = palette.surface2, pressedContainerColor = palette.surface2, contentColor = palette.textPrimary, focusedContentColor = palette.textPrimary, pressedContentColor = palette.textPrimary),
            scale = ClickableSurfaceDefaults.scale(focusedScale = lift),
            border = ClickableSurfaceDefaults.border(focusedBorder = Border(BorderStroke(MultiplexTokens.Focus.OutlineWidth, MultiplexTokens.Focus.OutlineColor), shape = outline)),
            glow = ClickableSurfaceDefaults.glow(focusedGlow = Glow(MultiplexTokens.Focus.GlowColor, MultiplexTokens.Focus.GlowRadius)),
        ) {
            MultiplexArtwork(image, shape.aspect, contentDescription = null, modifier = Modifier.matchParentSize())
            overlay?.invoke(this)
            if (watched) WatchedMark(Modifier.align(Alignment.TopEnd))
            if (progress != null) TileProgress(progress, Modifier.align(Alignment.BottomCenter))
        }
        if (captioned) {
            Column(Modifier.fillMaxWidth().padding(top = Tv.quarter)) {
                val align = if (shape == CardShape.Person) TextAlign.Center else TextAlign.Start
                Text(label, Modifier.fillMaxWidth(), style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = align)
                lines.forEach { Text(it, Modifier.fillMaxWidth(), style = MaterialTheme.typography.labelMedium, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis, textAlign = align) }
            }
        }
    }
}

/** The Menu key does what a long press does, for remotes that have one. */
internal fun Modifier.onMenuKey(action: (() -> Unit)?): Modifier = if (action == null) this else onPreviewKeyEvent { event ->
    if (event.key != Key.Menu) return@onPreviewKeyEvent false
    if (event.type == KeyEventType.KeyUp) action()
    true
}

@Composable
private fun WatchedMark(modifier: Modifier) {
    val palette = Multiplex.palette
    Box(modifier.padding(Tv.quarter).size(Tv.gap).background(palette.canvas.copy(alpha = MultiplexTokens.Primitive.SheetScrimOpacity), CircleShape), contentAlignment = Alignment.Center) {
        Icon(Icons.Default.Check, "Watched", Modifier.size(Tv.half + Tv.quarter), tint = palette.textPrimary)
    }
}

/** A card-shaped placeholder that can hold focus while what it stands for loads. */
@Composable
internal fun TvSkeletonCard(spot: FocusSpot, shape: CardShape, label: String) {
    TvPlaceholder(spot, label, Modifier.width(shape.width).aspectRatio(shape.aspect.ratio))
}

@Composable
internal fun TvPlaceholder(spot: FocusSpot, label: String, modifier: Modifier) {
    val palette = Multiplex.palette
    val said = skeletonLabel(label)
    Surface(
        onClick = {},
        modifier = modifier.focusSpot(spot.row, spot.item).semantics { contentDescription = said },
        shape = ClickableSurfaceDefaults.shape(Tv.tileShape),
        colors = ClickableSurfaceDefaults.colors(containerColor = palette.surface2, focusedContainerColor = palette.surface2, pressedContainerColor = palette.surface2),
        scale = ClickableSurfaceDefaults.scale(focusedScale = 1f),
        border = ClickableSurfaceDefaults.border(focusedBorder = Border(BorderStroke(MultiplexTokens.Focus.OutlineWidth, palette.textTertiary), shape = Tv.tileShape)),
    ) { Skeleton(Modifier.matchParentSize()) }
}
