package gg.multiplex.android.ui.tv

import android.graphics.Bitmap
import androidx.compose.animation.Crossfade
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.tween
import androidx.compose.animation.core.updateTransition
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Star
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.graphics.BlendMode
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.CompositingStrategy
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import coil3.SingletonImageLoader
import coil3.compose.AsyncImage
import coil3.request.ImageRequest
import coil3.request.SuccessResult
import coil3.request.allowHardware
import coil3.toBitmap
import gg.multiplex.android.ui.LocalKnownServers
import gg.multiplex.android.ui.primitives.LocalReturns
import gg.multiplex.android.ui.primitives.MultiplexBadge
import gg.multiplex.android.ui.primitives.ServerPicture
import gg.multiplex.android.ui.primitives.SkeletonLine
import gg.multiplex.android.ui.screens.timeLeft
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.PictureAddress
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

/** What a page is about right now: its title block, and the artwork behind it. */
internal data class TvStage(
    val server: VerifiedServer?,
    val title: String,
    val subtitle: String? = null,
    /** Server path of the title drawn as art. */
    val titleArt: String? = null,
    val facts: List<String> = emptyList(),
    val rating: String? = null,
    val summary: String? = null,
    val art: String? = null,
    /** Shown only on a title's own page, where there is room for them. */
    val score: String? = null,
    val credit: String? = null,
    /** From where down names stand on the artwork, which is dimmed there. Null where they stand below it. */
    val namesFrom: Dp? = null,
) {
    companion object {
        fun of(server: VerifiedServer, item: MediaItem, page: Boolean = false): TvStage {
            val left = timeLeft(item)
            val runtime = item.duration?.takeIf { it > 0 }?.let(MediaFormat::duration)
            return TvStage(
                server = server,
                title = MediaFacts.title(item),
                subtitle = MediaFacts.secondaryTitle(item),
                titleArt = MediaFacts.titleArt(item),
                facts = MediaFacts.facts(item).filterNot { it == item.contentRating }.map { if (it == runtime && left != null) left else it } +
                    if (page) listOf(item.genres.take(MAX_GENRES).joinToString { it.tag }).filter(String::isNotBlank) else emptyList(),
                rating = item.contentRating,
                summary = item.summary?.takeIf(String::isNotBlank),
                art = MediaFacts.backdrop(item),
                score = if (page) MediaFacts.score(item) else null,
                credit = if (page) MediaFacts.directedBy(item) else null,
            )
        }

        private const val MAX_GENRES = 2
    }
}

private const val SUMMARY_LINES = 3
private const val TITLE_LINES = 2

/** How tall title art may be, as a share of the block it sits in. */
private const val TITLE_ART_FRACTION = 0.3f

/** Tabs take the top of the block, so what is under them gives a little. */
private const val COMPACT_ART_FRACTION = 0.2f

/**
 * The page's title block, top left: title art or the title, one line of facts, then the summary.
 * It keeps clear of the first shelf whatever it holds.
 */
@Composable
internal fun TvTitleBlock(stage: TvStage, modifier: Modifier = Modifier, compact: Boolean = false) {
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    Column(modifier.widthIn(max = Tv.copyWidth), verticalArrangement = Arrangement.spacedBy(Tv.half)) {
        StageTitle(stage, compact)
        stage.subtitle?.let { Text(it, style = type.titleMedium, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
        if (stage.facts.isNotEmpty() || stage.rating != null || stage.score != null) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Tv.half + Tv.quarter)) {
                stage.facts.forEach { Text(it, style = type.bodyMedium, color = palette.textSecondary, maxLines = 1) }
                stage.rating?.let { MultiplexBadge(it, filled = false) }
                stage.score?.let { score ->
                    Row(Modifier.semantics(mergeDescendants = true) { contentDescription = "Rated $score" }, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Tv.quarter / 2)) {
                        Icon(Icons.Default.Star, null, Modifier.size(Tv.gap - Tv.quarter), tint = palette.textPrimary)
                        Text(score, style = type.bodyMedium, color = palette.textPrimary, maxLines = 1)
                    }
                }
            }
        }
        stage.summary?.let { Text(it, style = type.bodyMedium, color = palette.textPrimary, maxLines = SUMMARY_LINES, overflow = TextOverflow.Ellipsis) }
        stage.credit?.let { Text(it, style = type.bodyMedium, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
    }
}

/** The title block of a page whose first card is still on its way. */
@Composable
internal fun TitleBlockSkeleton(modifier: Modifier = Modifier) {
    val type = MaterialTheme.typography
    Column(modifier.width(Tv.copyWidth).clearAndSetSemantics {}, Arrangement.spacedBy(Tv.half)) {
        SkeletonLine(type.displaySmall, Modifier.fillMaxWidth(TITLE_WIDTH))
        SkeletonLine(type.bodyMedium, Modifier.fillMaxWidth(TITLE_WIDTH / 2))
        Column {
            SkeletonLine(type.bodyMedium, Modifier.fillMaxWidth())
            SkeletonLine(type.bodyMedium, Modifier.fillMaxWidth(1 - TITLE_WIDTH / 2))
        }
    }
}

private const val TITLE_WIDTH = 0.5f

@Composable
private fun StageTitle(stage: TvStage, compact: Boolean) {
    val style = MaterialTheme.typography.displaySmall
    val server = stage.server?.let { LocalKnownServers.current[it.machineIdentifier] ?: it }
    val path = stage.titleArt
    var failed by remember(path, LocalReturns.current) { mutableStateOf(false) }
    val height = Tv.shelfTop * if (compact) COMPACT_ART_FRACTION else TITLE_ART_FRACTION
    val width = Multiplex.viewport.width * (MultiplexTokens.Primitive.HeroLogoMaxWidthPct / 100f)
    val url = if (server == null || path == null) null else with(LocalDensity.current) { LibraryClient.titleArtUrl(server, path, width.toPx(), height.toPx()) }
    if (url == null || failed) {
        Text(stage.title, style = style, color = Multiplex.palette.textPrimary, maxLines = if (compact && stage.subtitle != null) 1 else TITLE_LINES, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
        return
    }
    AsyncImage(
        model = url,
        contentDescription = stage.title,
        contentScale = ContentScale.Fit,
        alignment = Alignment.BottomStart,
        onError = { failed = true },
        // The box keeps its height while the art loads, so nothing below it moves.
        modifier = Modifier.padding(bottom = Tv.quarter).height(height).widthIn(max = width).semantics { heading() },
    )
}

/** Where artwork starts to fade, across from its left edge and down from its top. */
private const val FADE_ACROSS = 0.45f
private const val FADE_DOWN = 0.55f

private const val SAMPLE_WIDTH = 32
private const val SAMPLE_HEIGHT = 18

/**
 * The artwork behind a page: top right, gone into the canvas on the left and below, with the
 * canvas itself tinted by its color. It settles before it changes, so holding a direction does not
 * flicker through every title on the way.
 */
@Composable
internal fun TvBackdrop(stage: TvStage?) {
    val server = stage?.server?.let { LocalKnownServers.current[it.machineIdentifier] ?: it }
    TvBackdrop(stage?.namesFrom, NAMES_SCRIM) { width, height -> stage?.art?.let { path -> server?.let { LibraryClient.backdropUrl(it, path, width, height) } } }
}

/** How far artwork dims under names, so that the year below them keeps a contrast of 4.5 even over plain white. */
internal const val NAMES_SCRIM = 0.7f

/** [picture] gives the address of the artwork for a size in pixels. From [dimmedFrom] down, where the page has text over it, it dims by [scrim]. */
@Composable
internal fun TvBackdrop(dimmedFrom: Dp?, scrim: Float, picture: (Float, Float) -> String?) {
    val palette = Multiplex.palette
    val still = Multiplex.env.reducedMotion
    val height = Multiplex.viewport.vh(MultiplexTokens.Primitive.HeroHeightVh)
    val width = height * MultiplexTokens.Primitive.HeroBackdrop.ratio
    val wanted = with(LocalDensity.current) { picture(width.toPx(), height.toPx()) }
    var shown by remember { mutableStateOf(wanted) }
    var tint by remember { mutableStateOf(palette.canvas) }
    val dim by animateFloatAsState(if (dimmedFrom == null) 0f else scrim, Multiplex.fadeSpec(), label = "dim")
    // It keeps its place while it fades out.
    var from by remember { mutableStateOf(dimmedFrom ?: height) }
    SideEffect { if (dimmedFrom != null) from = dimmedFrom }
    val ease = Tv.gap * 5
    val context = LocalContext.current
    LaunchedEffect(wanted) {
        delay(MultiplexTokens.Motion.SheetMs.toLong())
        shown = wanted
        val sample = picture(SAMPLE_WIDTH.toFloat(), SAMPLE_HEIGHT.toFloat())
        val result = sample?.let { SingletonImageLoader.get(context).execute(ImageRequest.Builder(context).data(it).allowHardware(false).build()) }
        tint = (result as? SuccessResult)?.let { withContext(Dispatchers.Default) { average(it.image.toBitmap()) } } ?: palette.canvas
    }
    val color by animateColorAsState(tint, if (still) snap() else tween(MultiplexTokens.Motion.SheetMs * 2), label = "ambient")
    val far = lerp(palette.canvas, color, MultiplexTokens.Primitive.FrameAmbientTint)
    val near = lerp(palette.canvas, color, MultiplexTokens.Primitive.FrameAmbientTint / 3)
    Box(Modifier.fillMaxSize().background(Brush.linearGradient(listOf(near, far)))) {
        // The address of a picture changes with its server, and the picture stays the same.
        updateTransition(shown, "backdrop").Crossfade(Modifier.align(Alignment.TopEnd).size(width, height), Multiplex.fadeSpec(), contentKey = { url -> url?.let { PictureAddress.parse(it)?.key ?: it } }) { url ->
            if (url != null) {
                ServerPicture(
                    url,
                    contentDescription = null,
                    alignment = Alignment.TopCenter,
                    modifier = Modifier.fillMaxSize()
                        // The mask needs its own layer: it erases the picture, not the tinted canvas under it.
                        .graphicsLayer { compositingStrategy = CompositingStrategy.Offscreen }
                        .drawWithContent {
                            drawContent()
                            val full = from.toPx()
                            drawRect(Brush.verticalGradient(listOf(palette.canvas.copy(alpha = 0f), palette.canvas.copy(alpha = dim)), full - ease.toPx(), full))
                            drawRect(Brush.horizontalGradient(0f to Color.Transparent, FADE_ACROSS to Color.Black), blendMode = BlendMode.DstIn)
                            drawRect(Brush.verticalGradient(FADE_DOWN to Color.Black, 1f to Color.Transparent), blendMode = BlendMode.DstIn)
                        },
                )
            }
        }
    }
}

/** The color of [bitmap], already tiny. */
internal fun average(bitmap: Bitmap): Color {
    val pixels = IntArray(bitmap.width * bitmap.height)
    bitmap.getPixels(pixels, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
    return averageOf(pixels) ?: Color.Transparent
}

/**
 * The mean of [pixels], each counting for as much as it is colorful. A plain mean of any film still
 * is gray; this is the color someone would name it by. Artwork with no color at all stays gray.
 */
internal fun averageOf(pixels: IntArray): Color? {
    if (pixels.isEmpty()) return null
    var red = 0f
    var green = 0f
    var blue = 0f
    var total = 0f
    for (pixel in pixels) {
        val r = (pixel shr 16 and 0xFF) / 255f
        val g = (pixel shr 8 and 0xFF) / 255f
        val b = (pixel and 0xFF) / 255f
        val weight = maxOf(r, g, b) - minOf(r, g, b) + LEAST_WEIGHT
        red += r * weight
        green += g * weight
        blue += b * weight
        total += weight
    }
    return Color(red / total, green / total, blue / total)
}

/** What a gray pixel counts for beside a colorful one. */
private const val LEAST_WEIGHT = 0.02f
