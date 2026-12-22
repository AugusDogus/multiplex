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
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.ErrorOutline
import androidx.compose.material.icons.filled.FastForward
import androidx.compose.material.icons.filled.SkipNext
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import gg.multiplex.android.playback.CueLayout
import gg.multiplex.android.playback.SubtitleCue
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.playback.TrackRequest
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.tokens.MultiplexTokens
import kotlin.math.roundToInt

/** Personal playback speeds; Watch Together hides the picker because SyncPlay owns the rate. */
val PlaybackSpeeds: List<Double> = listOf(0.5, 0.75, 1.0, 1.25, 1.5, 2.0)

fun speedLabel(rate: Double): String = if (rate == rate.toLong().toDouble()) "${rate.toLong()}x" else "${rate}x"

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
                listOfNotNull("Up next:", episodeNumber(prompt.next), prompt.next.title).joinToString(" "),
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

/** Audio and subtitle picker over the item's Plex streams, or the player's tracks when it has none. */
@Composable
fun TrackSheet(menu: TrackMenu, onSelect: (TrackRequest) -> Unit, onSubtitlesOff: () -> Unit, onDismiss: () -> Unit) {
    MultiplexSheet(onDismiss = onDismiss) {
        if (menu.audio.isNotEmpty()) {
            SheetHeading("Audio")
            menu.audio.forEach { choice -> Choice(choice.label, choice.selected) { onSelect(choice.request); onDismiss() } }
        }
        SheetHeading("Subtitles")
        Choice("Off", menu.subtitlesOff) { onSubtitlesOff(); onDismiss() }
        menu.subtitles.forEach { choice -> Choice(choice.label, choice.selected) { onSelect(choice.request); onDismiss() } }
        Spacer(Modifier.height(Multiplex.spacing.gutter))
    }
}

@Composable
fun SpeedSheet(current: Float, onPick: (Double) -> Unit, onDismiss: () -> Unit) {
    MultiplexSheet(onDismiss = onDismiss) {
        SheetHeading("Playback speed")
        PlaybackSpeeds.forEach { rate -> Choice(speedLabel(rate), current.toDouble() == rate) { onPick(rate); onDismiss() } }
        Spacer(Modifier.height(Multiplex.spacing.gutter))
    }
}

/** Short transport label: "Original", or the capped resolution ("720p"). */
fun qualityLabel(quality: PlaybackQuality): String = quality.cap?.let { "${it.height}p" } ?: "Original"

/** Personal video quality; capped steps make PMS transcode at that bitrate from the current position. */
@Composable
fun QualitySheet(current: PlaybackQuality, serverName: String, onPick: (PlaybackQuality) -> Unit, onDismiss: () -> Unit) {
    MultiplexSheet(onDismiss = onDismiss) {
        SheetHeading("Quality")
        Text(
            "Original direct plays when this device can decode the file. Lower steps ask $serverName to transcode.",
            style = MaterialTheme.typography.bodyMedium,
            color = Multiplex.palette.textSecondary,
            modifier = Modifier.padding(horizontal = Multiplex.spacing.gutter),
        )
        PlaybackQuality.entries.forEach { quality -> Choice(quality.label, quality == current) { onPick(quality); onDismiss() } }
        Spacer(Modifier.height(Multiplex.spacing.gutter))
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

/** Playback failure over the video, with the two recoveries the message names. */
@Composable
fun PlaybackErrorBanner(message: String, canLowerQuality: Boolean, onRetry: () -> Unit, onLowerQuality: () -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(
        modifier
            .padding(spacing.gutter)
            .clip(Multiplex.sheetShape)
            .background(palette.surface2)
            .padding(spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Row(horizontalArrangement = Arrangement.spacedBy(spacing.half), verticalAlignment = Alignment.CenterVertically) {
            Icon(Icons.Default.ErrorOutline, null, tint = palette.warning)
            Text(message, style = MaterialTheme.typography.bodyMedium, color = palette.textPrimary)
        }
        Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            Button(onClick = onRetry) { Text("Retry") }
            if (canLowerQuality) FilledTonalButton(onClick = onLowerQuality) { Text("Lower quality") }
        }
    }
}

@Composable
private fun SheetHeading(title: String) {
    Text(title, style = MaterialTheme.typography.titleMedium, color = Multiplex.palette.textPrimary, modifier = Modifier.padding(horizontal = Multiplex.spacing.gutter, vertical = Multiplex.spacing.quarter))
}

/**
 * One picker row. The active row carries an accent check and a heavier label, so the current
 * choice reads at a glance without relying on color alone.
 */
@Composable
private fun Choice(label: String, selected: Boolean, onClick: () -> Unit) {
    val palette = Multiplex.palette
    ListItem(
        onClick = onClick,
        modifier = Modifier.semantics { this.selected = selected },
        trailingContent = if (selected) {
            { Icon(Icons.Default.Check, "Selected") }
        } else {
            null
        },
        colors = ListItemDefaults.colors(
            containerColor = palette.surface2,
            contentColor = if (selected) palette.textPrimary else palette.textSecondary,
            trailingContentColor = palette.accent,
        ),
    ) {
        Text(label, fontWeight = if (selected) FontWeight.SemiBold else null, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}
