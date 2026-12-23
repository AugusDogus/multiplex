package gg.multiplex.android.ui.tv

import android.graphics.Bitmap
import androidx.compose.animation.Crossfade
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.width
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Star
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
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
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import coil3.SingletonImageLoader
import coil3.compose.AsyncImage
import coil3.request.ImageRequest
import coil3.request.SuccessResult
import coil3.request.allowHardware
import coil3.toBitmap
import gg.multiplex.android.ui.primitives.MultiplexBadge
import gg.multiplex.android.ui.screens.timeLeft
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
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

/**
 * The page's title block, top left: title art or the title, one line of facts, then the summary.
 * It keeps clear of the first shelf whatever it holds.
 */
@Composable
internal fun TvTitleBlock(stage: TvStage, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    Column(modifier.widthIn(max = Tv.copyWidth), verticalArrangement = Arrangement.spacedBy(Tv.half)) {
        StageTitle(stage)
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

@Composable
private fun StageTitle(stage: TvStage) {
    val style = MaterialTheme.typography.displaySmall
    val server = stage.server
    val path = stage.titleArt
    var failed by remember(path) { mutableStateOf(false) }
    val height = Tv.shelfTop * TITLE_ART_FRACTION
    val width = Multiplex.viewport.width * (MultiplexTokens.Primitive.HeroLogoMaxWidthPct / 100f)
    val url = if (server == null || path == null) null else with(LocalDensity.current) { LibraryClient.titleArtUrl(server, path, width.toPx(), height.toPx()) }
    if (url == null || failed) {
        Text(stage.title, style = style, color = Multiplex.palette.textPrimary, maxLines = TITLE_LINES, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
        return
    }
    AsyncImage(
        model = url,
        contentDescription = stage.title,
        contentScale = ContentScale.Fit,
        alignment = Alignment.BottomStart,
        onError = { failed = true },
        // The box keeps its height while the art loads, so nothing below it moves.
        modifier = Modifier.height(height).widthIn(max = width).semantics { heading() },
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
internal fun TvBackdrop(stage: TvStage?, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val still = Multiplex.env.reducedMotion
    val height = Multiplex.viewport.vh(MultiplexTokens.Primitive.HeroHeightVh)
    val width = height * MultiplexTokens.Primitive.HeroBackdrop.ratio
    val wanted = serverImage(stage?.server, stage?.art, width, height)
    var shown by remember { mutableStateOf(wanted) }
    var tint by remember { mutableStateOf(palette.canvas) }
    val context = LocalContext.current
    LaunchedEffect(wanted) {
        delay(MultiplexTokens.Motion.SheetMs.toLong())
        shown = wanted
        val sample = stage?.server?.let { server -> stage.art?.let { LibraryClient.imageUrl(server, it, SAMPLE_WIDTH.toFloat(), SAMPLE_HEIGHT.toFloat()) } }
        val result = sample?.let { SingletonImageLoader.get(context).execute(ImageRequest.Builder(context).data(it).allowHardware(false).build()) }
        tint = (result as? SuccessResult)?.let { withContext(Dispatchers.Default) { average(it.image.toBitmap()) } } ?: palette.canvas
    }
    val color by animateColorAsState(tint, if (still) snap() else tween(MultiplexTokens.Motion.SheetMs * 2), label = "ambient")
    val far = lerp(palette.canvas, color, MultiplexTokens.Primitive.FrameAmbientTint)
    val near = lerp(palette.canvas, color, MultiplexTokens.Primitive.FrameAmbientTint / 3)
    Box(modifier.fillMaxSize().background(Brush.linearGradient(listOf(near, far)))) {
        Crossfade(shown, Modifier.align(Alignment.TopEnd).size(width, height), Multiplex.fadeSpec(), label = "backdrop") { url ->
            if (url != null) {
                AsyncImage(
                    model = url,
                    contentDescription = null,
                    contentScale = ContentScale.Crop,
                    alignment = Alignment.TopCenter,
                    modifier = Modifier.fillMaxSize()
                        // The mask needs its own layer: it erases the picture, not the tinted canvas under it.
                        .graphicsLayer { compositingStrategy = CompositingStrategy.Offscreen }
                        .drawWithContent {
                            drawContent()
                            drawRect(Brush.horizontalGradient(0f to Color.Transparent, FADE_ACROSS to Color.Black), blendMode = BlendMode.DstIn)
                            drawRect(Brush.verticalGradient(FADE_DOWN to Color.Black, 1f to Color.Transparent), blendMode = BlendMode.DstIn)
                        },
                )
            }
        }
    }
}

/** The mean color of [bitmap], already tiny. */
internal fun average(bitmap: Bitmap): Color {
    val pixels = IntArray(bitmap.width * bitmap.height)
    bitmap.getPixels(pixels, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
    return averageOf(pixels) ?: Color.Transparent
}

internal fun averageOf(pixels: IntArray): Color? {
    if (pixels.isEmpty()) return null
    fun channel(shift: Int) = pixels.sumOf { (it shr shift and 0xFF).toLong() }.toFloat() / pixels.size / 0xFF
    return Color(channel(16), channel(8), channel(0))
}
