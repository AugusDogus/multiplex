package gg.multiplex.android.ui.primitives

import gg.multiplex.android.ui.LiveView
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Forward10
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Replay10
import androidx.compose.material.icons.filled.SkipNext
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.SliderState
import androidx.compose.runtime.SideEffect
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import coil3.compose.AsyncImage
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.playback.Skip
import gg.multiplex.tokens.MultiplexTokens

fun formatClock(ms: Long): String {
    val total = ms / 1_000
    val h = total / 3_600
    val m = (total % 3_600) / 60
    val s = total % 60
    return if (h > 0) "%d:%02d:%02d".format(h, m, s) else "%d:%02d".format(m, s)
}

@Composable
private fun ClockText(ms: Long) {
    Text(formatClock(ms), style = MaterialTheme.typography.labelMedium, color = Multiplex.palette.textPrimary, maxLines = 1, softWrap = false)
}

/**
 * The player's scrubber, from one edge of the screen to the other with the elapsed and total times
 * at its ends. A live stream has no end to scrub to, so it shows how far along its program is, from
 * the guide, and what is left of it.
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
internal fun MultiplexScrubber(status: PlaybackStatus.Active, live: LiveView?, onSeek: (Long) -> Unit, onScrubbing: (Boolean) -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    var scrubbing by remember { mutableStateOf<Float?>(null) }
    val duration = status.durationMs
    Row(modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
        if (duration == null) {
            if (!status.nowPlaying.live) {
                ClockText(status.positionMs)
                return@Row
            }
            Text(live?.label ?: "LIVE", style = MaterialTheme.typography.labelMedium, color = palette.live, maxLines = 1, softWrap = false)
            live?.fraction?.let { fraction ->
                Box(Modifier.weight(1f).height(ScrubberTrack).clip(CircleShape).background(palette.textPrimary.copy(alpha = TRACK_ALPHA)).semantics { contentDescription = "Program progress" }) {
                    Box(Modifier.fillMaxWidth(fraction.coerceIn(0f, 1f)).fillMaxHeight().background(palette.live))
                }
            }
            live?.left?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.textPrimary, maxLines = 1, softWrap = false) }
            return@Row
        }
        val slider = remember { SliderState() }
        val progress = (status.positionMs.toFloat() / duration).coerceIn(0f, 1f)
        val colors = SliderDefaults.colors(thumbColor = palette.accent, activeTrackColor = palette.accent, inactiveTrackColor = palette.textPrimary.copy(alpha = TRACK_ALPHA))
        SideEffect { if (scrubbing == null) slider.value = progress }
        // While dragging, the elapsed time previews where the playhead will land.
        ClockText(scrubbing?.let { (it * duration).toLong() } ?: status.positionMs)
        Slider(
            state = slider,
            onValueChange = {
                onScrubbing(true)
                scrubbing = it
                slider.value = it
            },
            onValueChangeFinished = {
                scrubbing?.let { onSeek((it * duration).toLong()) }
                scrubbing = null
                onScrubbing(false)
            },
            colors = colors,
            // Material's end stop dot reads as a stray mark on a video scrubber.
            track = { SliderDefaults.Track(sliderState = it, modifier = Modifier.height(ScrubberTrack), colors = colors, drawStopIndicator = null, thumbTrackGapSize = 0.dp) },
            thumb = { SliderDefaults.Thumb(remember { MutableInteractionSource() }, colors = colors, thumbSize = ScrubberThumb) },
            modifier = Modifier.weight(1f).semantics { contentDescription = "Position" },
        )
        ClockText(duration)
    }
}

private val ScrubberTrack = 6.dp
private val ScrubberThumb = DpSize(14.dp, 14.dp)

/** The part of the scrubber not played yet, over any video. */
private const val TRACK_ALPHA = 0.32f

/** Brief confirmation of a double-tap skip, shown over the half of the video that was tapped. */
@Composable
fun MultiplexSkipFlash(skip: Skip, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val forward = skip == Skip.Forward
    Row(
        modifier
            .clip(Multiplex.sheetShape)
            .background(palette.canvas.copy(alpha = MultiplexTokens.Primitive.SheetScrimOpacity))
            .padding(horizontal = spacing.half, vertical = spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        Icon(if (forward) Icons.Default.Forward10 else Icons.Default.Replay10, null, tint = palette.textPrimary)
        Text(
            if (forward) "+${Skip.STEP_MS / 1_000}s" else "−${Skip.STEP_MS / 1_000}s",
            style = MaterialTheme.typography.labelLarge,
            color = palette.textPrimary,
            maxLines = 1,
            softWrap = false,
        )
    }
}

/** What plays behind the pages, docked above the navigation bar. A video has [onClose]; music goes on to its next song. */
@Composable
fun MultiplexMiniPlayer(
    status: PlaybackStatus.Active,
    onPlayPause: () -> Unit,
    onNext: () -> Unit,
    onExpand: () -> Unit,
    modifier: Modifier = Modifier,
    onClose: (() -> Unit)? = null,
) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val height = Multiplex.viewport.vh(MultiplexTokens.Primitive.MiniPlayerHeightVh)
    val art = status.nowPlaying.artworkUrl
    Column(modifier.fillMaxWidth().clip(Multiplex.tileShape).background(palette.surface3).clickable(onClick = onExpand)) {
        // Large text needs more than the token's height, and the artwork's room beside three buttons.
        Row(Modifier.heightIn(min = height).padding(horizontal = spacing.half, vertical = spacing.quarter), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            if (!Multiplex.largeText) {
                Box(Modifier.height(height - spacing.half).aspectRatio(MultiplexTokens.Primitive.MiniPlayerArtwork.ratio).clip(Multiplex.tileShape).background(palette.surface4)) {
                    if (art != null) AsyncImage(model = art, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize())
                }
            }
            Column(Modifier.weight(1f)) {
                val subtitle = status.nowPlaying.subtitle
                Text(
                    status.nowPlaying.title,
                    style = MaterialTheme.typography.labelLarge,
                    color = palette.textPrimary,
                    maxLines = if (Multiplex.largeText && subtitle == null) 2 else 1,
                    overflow = TextOverflow.Ellipsis,
                )
                subtitle?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
            }
            IconButton(onClick = onPlayPause) { Icon(if (status.paused) Icons.Default.PlayArrow else Icons.Default.Pause, if (status.paused) "Play" else "Pause", tint = palette.textPrimary) }
            if (status.hasNext) IconButton(onClick = onNext) { Icon(Icons.Default.SkipNext, "Next track", tint = palette.textPrimary) }
            if (onClose != null) IconButton(onClick = onClose) { Icon(Icons.Default.Close, "Close player", tint = palette.textPrimary) }
        }
        status.durationMs?.let { duration ->
            LinearProgressIndicator(
                progress = { (status.positionMs.toFloat() / duration).coerceIn(0f, 1f) },
                color = palette.accent,
                trackColor = palette.surface4,
                drawStopIndicator = {},
                modifier = Modifier.fillMaxWidth().height(with(LocalDensity.current) { MultiplexTokens.Primitive.TransportScrubberHeightPx.dp }),
            )
        }
    }
}
