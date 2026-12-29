package gg.multiplex.android.ui.screens

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ErrorOutline
import androidx.compose.material.icons.filled.FastForward
import androidx.compose.material.icons.filled.SkipNext
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.IntOffset
import gg.multiplex.android.playback.CueLayout
import gg.multiplex.android.playback.SubtitleCue
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.tokens.MultiplexTokens
import kotlin.math.roundToInt

/** Personal playback speeds; Watch Together hides the picker because SyncPlay owns the rate. */
val PlaybackSpeeds: List<Double> = listOf(0.5, 0.75, 1.0, 1.25, 1.5, 1.75, 2.0)

fun speedLabel(rate: Double): String = when (rate) {
    1.0 -> "Normal"
    rate.toLong().toDouble() -> "${rate.toLong()}x"
    else -> "${rate}x"
}

/** Short label: "Original", or the capped resolution ("720p"). */
fun qualityLabel(quality: PlaybackQuality): String = quality.cap?.let { "${it.height}p" } ?: "Original"

/** Floating Skip Intro / Skip Credits / Up Next pill. */
@Composable
fun PromptPill(prompt: PlayerPrompt, onSkipTo: (Long) -> Unit, onPlayNext: (MediaItem) -> Unit, modifier: Modifier = Modifier) {
    when (prompt) {
        PlayerPrompt.None -> Unit
        is PlayerPrompt.SkipIntro -> Button(onClick = { onSkipTo(prompt.marker.endTimeOffset) }, modifier = modifier) {
            ButtonLabel("Skip Intro", Icons.Default.FastForward)
        }
        is PlayerPrompt.SkipCredits -> Button(onClick = { onSkipTo(prompt.marker.endTimeOffset) }, modifier = modifier) {
            ButtonLabel("Skip Credits", Icons.Default.FastForward)
        }
        is PlayerPrompt.UpNext -> Button(onClick = { onPlayNext(prompt.next) }, modifier = modifier) {
            Icon(Icons.Default.SkipNext, null)
            Spacer(Modifier.width(ButtonDefaults.IconSpacing))
            Text(
                listOfNotNull("Up Next:", episodeNumber(prompt.next), prompt.next.title).joinToString(" "),
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

/**
 * Active text cues drawn over the video: centered high-contrast monochrome text on a canvas
 * scrim, so lines stay legible over bright and dark frames alike. Image cues are drawn by
 * [ImageSubtitles] inside the video frame.
 */
@Composable
fun SubtitleOverlay(lines: List<SubtitleCue>, modifier: Modifier = Modifier) {
    val texts = lines.filterIsInstance<SubtitleCue.Text>()
    if (texts.isEmpty()) return
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(
        modifier.padding(horizontal = spacing.gutter),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        texts.forEach { cue ->
            Text(
                cue.text,
                style = MaterialTheme.typography.titleMedium,
                color = palette.textPrimary,
                textAlign = TextAlign.Center,
                modifier = Modifier
                    .clip(Multiplex.tileShape)
                    .background(palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity))
                    .padding(horizontal = spacing.half, vertical = spacing.quarter),
            )
        }
    }
}

/**
 * Image cues (PGS, VobSub, DVB) scaled with the aspect-fitted video frame and placed where the
 * cue says, never outside the picture, so portrait and letterboxed layouts keep them on the video.
 */
@Composable
fun ImageSubtitles(cues: List<SubtitleCue>, videoAspectRatio: Float?, modifier: Modifier = Modifier) {
    val images = cues.filterIsInstance<SubtitleCue.Image>()
    if (images.isEmpty()) return
    val density = LocalDensity.current
    val inset = with(density) { Multiplex.spacing.gutter.toPx() }
    BoxWithConstraints(modifier) {
        val frame = CueLayout.videoFrame(constraints.maxWidth.toFloat(), constraints.maxHeight.toFloat(), videoAspectRatio)
        images.forEach { cue ->
            val rect = CueLayout.place(cue.geometry, cue.bitmap.width, cue.bitmap.height, frame, inset)
            Image(
                cue.bitmap.asImageBitmap(),
                contentDescription = null,
                contentScale = ContentScale.FillBounds,
                modifier = Modifier
                    .offset { IntOffset(rect.left.roundToInt(), rect.top.roundToInt()) }
                    .size(with(density) { rect.width.toDp() }, with(density) { rect.height.toDp() }),
            )
        }
    }
}

private val BannerWidth = 480.dp

/** Playback failure over the video, with the two recoveries the message names. */
@Composable
fun PlaybackErrorBanner(message: String, details: String?, canLowerQuality: Boolean, onRetry: () -> Unit, onLowerQuality: () -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(
        modifier
            .padding(spacing.gutter)
            .widthIn(max = BannerWidth)
            .clip(Multiplex.sheetShape)
            .background(palette.surface2)
            .padding(spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Row(horizontalArrangement = Arrangement.spacedBy(spacing.half), verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Default.ErrorOutline, null, tint = palette.warning)
            Text(message, style = MaterialTheme.typography.bodyMedium, color = palette.textPrimary)
        }
        ErrorActions(details) {
            Button(onClick = onRetry) { Text("Try Again") }
            if (canLowerQuality) FilledTonalButton(onClick = onLowerQuality) { Text("Lower Quality") }
        }
    }
}
