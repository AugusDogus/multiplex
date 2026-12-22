package gg.multiplex.android.ui.primitives

import android.os.SystemClock
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.displayCutoutPadding
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.Forward10
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Replay10
import androidx.compose.material.icons.filled.SkipNext
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.LocalMinimumInteractiveComponentSize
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
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import coil3.compose.AsyncImage
import gg.multiplex.android.SyncStatus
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

/** The start inset of the arrow glyph inside its 48dp button, taken back so it lines up with the scrubber's start edge. */
private val BackGlyphInset = 14.dp

/** The player's top bar, as on Web: back, the title, then how a Watch Together room is doing ([sync] is null when solo). */
@Composable
fun MultiplexPlayerHeader(title: String, sync: SyncStatus?, onClose: () -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        modifier
            .fillMaxWidth()
            .background(Brush.verticalGradient(0f to palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity), 1f to palette.canvas.copy(alpha = 0f)))
            .statusBarsPadding()
            .displayCutoutPadding()
            .padding(start = spacing.gutter, top = spacing.half, end = spacing.gutter, bottom = spacing.gutter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        // Offset by the glyph's inset on both sides, so the title keeps its gap to the arrow.
        IconButton(onClick = onClose, modifier = Modifier.offset(x = -BackGlyphInset)) {
            Icon(Icons.AutoMirrored.Filled.ArrowBack, "Close player", tint = palette.textPrimary)
        }
        Text(
            title,
            style = MaterialTheme.typography.titleMedium,
            color = palette.textPrimary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f).offset(x = -BackGlyphInset),
        )
        if (sync != null) SyncStatusLabel(sync)
    }
}

@Composable
private fun ClockText(ms: Long) {
    Text(formatClock(ms), style = MaterialTheme.typography.labelMedium, color = Multiplex.palette.textSecondary, maxLines = 1, softWrap = false)
}

/**
 * Player transport: the scrubber between its elapsed and total times, centered skip and play
 * controls, then an even action bar, over a canvas scrim. The title is in [MultiplexPlayerHeader].
 */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun MultiplexTransport(
    status: PlaybackStatus.Active,
    onPlayPause: () -> Unit,
    onSeek: (Long) -> Unit,
    onScrubbing: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
    actions: @Composable RowScope.() -> Unit = {},
) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val target = LocalMinimumInteractiveComponentSize.current
    var scrubbing by remember { mutableStateOf<Float?>(null) }
    val duration = status.durationMs
    val skip = { direction: Skip -> status.skipTarget(direction, SystemClock.elapsedRealtime())?.let(onSeek) }
    Column(
        modifier
            .fillMaxWidth()
            .heightIn(min = Multiplex.viewport.vh(MultiplexTokens.Primitive.TransportBarHeightVh))
            .background(Brush.verticalGradient(0f to palette.canvas.copy(alpha = 0f), 1f to palette.canvas.copy(alpha = MultiplexTokens.Primitive.HeroScrimOpacity)))
            .displayCutoutPadding()
            .padding(start = spacing.gutter, top = spacing.half, end = spacing.gutter, bottom = spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        if (duration != null) {
            val slider = remember { SliderState() }
            val progress = (status.positionMs.toFloat() / duration).coerceIn(0f, 1f)
            val colors = SliderDefaults.colors(thumbColor = palette.accent, activeTrackColor = palette.accent, inactiveTrackColor = palette.surface4)
            SideEffect { if (scrubbing == null) slider.value = progress }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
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
                    track = { SliderDefaults.Track(sliderState = it, colors = colors, drawStopIndicator = null) },
                    modifier = Modifier.weight(1f),
                )
                ClockText(duration)
            }
        } else {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                if (status.nowPlaying.live) Text("LIVE", style = MaterialTheme.typography.labelMedium, color = palette.live)
                ClockText(status.positionMs)
            }
        }
        val canSkip = duration != null && !status.nowPlaying.live
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(spacing.gutter, Alignment.CenterHorizontally),
        ) {
            if (canSkip) {
                IconButton(onClick = { skip(Skip.Back) }, modifier = Modifier.size(target)) {
                    Icon(Icons.Default.Replay10, "Back 10 seconds", tint = palette.textPrimary)
                }
            }
            FilledIconButton(onClick = onPlayPause, modifier = Modifier.size(target + spacing.half)) {
                Icon(if (status.paused) Icons.Default.PlayArrow else Icons.Default.Pause, if (status.paused) "Play" else "Pause")
            }
            if (canSkip) {
                IconButton(onClick = { skip(Skip.Forward) }, modifier = Modifier.size(target)) {
                    Icon(Icons.Default.Forward10, "Forward 10 seconds", tint = palette.textPrimary)
                }
            }
        }
        // At most four actions show at once (speed is hidden in a room), so they fit a 360dp phone in full.
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceEvenly,
            content = actions,
        )
    }
}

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

/** Music mini-player docked above the navigation bar. */
@Composable
fun MultiplexMiniPlayer(
    status: PlaybackStatus.Active,
    onPlayPause: () -> Unit,
    onNext: () -> Unit,
    onExpand: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val height = Multiplex.viewport.vh(MultiplexTokens.Primitive.MiniPlayerHeightVh)
    val art = status.nowPlaying.artworkUrl
    Column(modifier.fillMaxWidth().clip(Multiplex.tileShape).background(palette.surface3).clickable(onClick = onExpand)) {
        Row(Modifier.height(height).padding(horizontal = spacing.half), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            Box(Modifier.fillMaxHeight().padding(vertical = spacing.quarter).aspectRatio(MultiplexTokens.Primitive.MiniPlayerArtwork.ratio).clip(Multiplex.tileShape).background(palette.surface4)) {
                if (art != null) AsyncImage(model = art, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize())
            }
            Column(Modifier.weight(1f)) {
                Text(status.nowPlaying.title, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                status.nowPlaying.subtitle?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.textSecondary, maxLines = 1) }
            }
            IconButton(onClick = onPlayPause) { Icon(if (status.paused) Icons.Default.PlayArrow else Icons.Default.Pause, if (status.paused) "Play" else "Pause", tint = palette.textPrimary) }
            if (status.hasNext) IconButton(onClick = onNext) { Icon(Icons.Default.SkipNext, "Next track", tint = palette.textPrimary) }
        }
        status.durationMs?.let { duration ->
            LinearProgressIndicator(
                progress = { (status.positionMs.toFloat() / duration).coerceIn(0f, 1f) },
                color = palette.accent,
                trackColor = palette.surface4,
                modifier = Modifier.fillMaxWidth().height(with(LocalDensity.current) { MultiplexTokens.Primitive.TransportScrubberHeightPx.dp }),
            )
        }
    }
}
