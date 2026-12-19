package gg.multiplex.android.ui.screens

import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.ErrorOutline
import androidx.compose.material.icons.filled.FastForward
import androidx.compose.material.icons.filled.SkipNext
import androidx.compose.material3.Button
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
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import gg.multiplex.android.playback.PlayerTracks
import gg.multiplex.android.playback.SubtitleCue
import gg.multiplex.android.playback.TrackOption
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.tokens.MultiplexTokens

/** Personal playback speeds; Watch Together hides the picker because SyncPlay owns the rate. */
val PlaybackSpeeds: List<Double> = listOf(0.5, 0.75, 1.0, 1.25, 1.5, 2.0)

fun speedLabel(rate: Double): String = if (rate == rate.toLong().toDouble()) "${rate.toLong()}x" else "${rate}x"

/** Floating Skip Intro / Skip Credits / Up Next pill. */
@Composable
fun PromptPill(prompt: PlayerPrompt, onSkipTo: (Long) -> Unit, onPlayNext: (MediaItem) -> Unit, modifier: Modifier = Modifier) {
    when (prompt) {
        PlayerPrompt.None -> Unit
        is PlayerPrompt.SkipIntro -> Button(onClick = { onSkipTo(prompt.marker.endTimeOffset) }, modifier = modifier) {
            Icon(Icons.Default.FastForward, null)
            Text("Skip Intro")
        }
        is PlayerPrompt.SkipCredits -> Button(onClick = { onSkipTo(prompt.marker.endTimeOffset) }, modifier = modifier) {
            Icon(Icons.Default.FastForward, null)
            Text("Skip Credits")
        }
        is PlayerPrompt.UpNext -> Button(onClick = { onPlayNext(prompt.next) }, modifier = modifier) {
            Icon(Icons.Default.SkipNext, null)
            Text(
                listOfNotNull("Up next:", episodeNumber(prompt.next), prompt.next.title).joinToString(" "),
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

/** Audio and subtitle picker over the player's selectable tracks (labeled from Plex streams when they match). */
@Composable
fun TrackSheet(tracks: PlayerTracks, onSelect: (TrackOption) -> Unit, onSubtitlesOff: () -> Unit, onDismiss: () -> Unit) {
    MultiplexSheet(onDismiss = onDismiss) {
        if (tracks.audio.isNotEmpty()) {
            SheetHeading("Audio")
            tracks.audio.forEach { option -> Choice(option.label, option.selected) { onSelect(option); onDismiss() } }
        }
        SheetHeading("Subtitles")
        Choice("Off", tracks.subtitlesOff) { onSubtitlesOff(); onDismiss() }
        tracks.subtitles.forEach { option -> Choice(option.label, option.selected) { onSelect(option); onDismiss() } }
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
 * Active subtitle cues drawn over the video: centered high-contrast monochrome text on a canvas
 * scrim, so lines stay legible over bright and dark frames alike.
 */
@Composable
fun SubtitleOverlay(lines: List<SubtitleCue>, modifier: Modifier = Modifier) {
    if (lines.isEmpty()) return
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(
        modifier.padding(horizontal = spacing.gutter),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        lines.forEach { cue ->
            cue.bitmap?.let { bitmap ->
                Image(
                    bitmap.asImageBitmap(),
                    contentDescription = null,
                    modifier = Modifier.heightIn(max = Multiplex.viewport.height / 3),
                )
            }
            val line = cue.text ?: return@forEach
            Text(
                line,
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

@Composable
private fun Choice(label: String, selected: Boolean, onClick: () -> Unit) {
    val palette = Multiplex.palette
    ListItem(
        onClick = onClick,
        trailingContent = if (selected) {
            { Icon(Icons.Default.Check, "Selected") }
        } else {
            null
        },
        colors = ListItemDefaults.colors(containerColor = palette.surface2, contentColor = palette.textPrimary, trailingContentColor = palette.textPrimary),
    ) { Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis) }
}
