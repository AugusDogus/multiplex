package gg.multiplex.android.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.SkipNext
import androidx.compose.material.icons.filled.SkipPrevious
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.MultiplexScrubber
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.tokens.MultiplexTokens

/** The song that is playing, large, and what follows it, over the page the mini player is on. */
@Composable
internal fun MusicSheet(viewModel: AppViewModel, onDismiss: () -> Unit) {
    MultiplexSheet(onDismiss) {
        val status by viewModel.engine.status.collectAsStateWithLifecycle()
        val song = (status as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.track == MediaTrack.Audio }
        // The last song is over, or a video took its place.
        LaunchedEffect(song == null) { if (song == null) onDismiss() }
        if (song != null) {
            QueueList(viewModel) {
                SongPlayer(song, SongControls({ viewModel.setPaused(!song.paused, song.positionMs) }, viewModel.engine::skipPrevious, viewModel.engine::skipNext, viewModel::seek, viewModel::retryPlayback))
            }
        }
    }
}

/** What the large song player asks of the player. */
internal class SongControls(val onPlayPause: () -> Unit, val onPrevious: () -> Unit, val onNext: () -> Unit, val onSeek: (Long) -> Unit, val onRetry: () -> Unit)

private const val COVER_WIDTH = 0.56f
private const val COVER_HEIGHT = 0.3f
private val PlayGlyph = 36.dp
private val PlayTarget = 64.dp

/** Its cover and names, where it is, and Previous, Play and Next. */
@Composable
internal fun SongPlayer(song: PlaybackStatus.Active, controls: SongControls) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    val now = song.nowPlaying
    Column(Modifier.fillMaxWidth().padding(horizontal = spacing.gutter).padding(bottom = spacing.half), Arrangement.spacedBy(spacing.half), Alignment.CenterHorizontally) {
        val cover = minOf(Multiplex.viewport.width * COVER_WIDTH, Multiplex.viewport.height * COVER_HEIGHT)
        Box(Modifier.size(cover).clip(Multiplex.sheetShape).background(palette.surface3)) {
            MultiplexArtwork(now.artworkUrl, MultiplexTokens.Primitive.TileAlbum, contentDescription = null, modifier = Modifier.matchParentSize())
        }
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            Text(now.title, Modifier.semantics { heading() }, style = type.headlineSmall, color = palette.textPrimary, textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
            now.subtitle?.let { Text(it, style = type.bodyLarge, color = palette.textSecondary, textAlign = TextAlign.Center, maxLines = 1, overflow = TextOverflow.Ellipsis) }
        }
        song.error?.let { problem -> InlineMessage(problem.message(), controls.onRetry, song.errorDetails) }
        MultiplexScrubber(song, null, controls.onSeek, onScrubbing = {})
        Row(horizontalArrangement = Arrangement.spacedBy(spacing.gutter), verticalAlignment = Alignment.CenterVertically) {
            IconButton(controls.onPrevious) { Icon(Icons.Default.SkipPrevious, "Previous track", tint = palette.textPrimary) }
            FilledIconButton(controls.onPlayPause, Modifier.size(PlayTarget)) {
                if (song.buffering && song.error == null) {
                    BusySpinner(Modifier.size(PlayGlyph).semantics { contentDescription = "Buffering" })
                } else {
                    Icon(if (song.paused) Icons.Default.PlayArrow else Icons.Default.Pause, if (song.paused) "Play" else "Pause", Modifier.size(PlayGlyph))
                }
            }
            IconButton(controls.onNext, enabled = song.hasNext) { Icon(Icons.Default.SkipNext, "Next track") }
        }
    }
}

/** The queue beside the video it follows. */
@Composable
internal fun QueuePanel(viewModel: AppViewModel, onDismiss: () -> Unit, modifier: Modifier = Modifier) {
    BackHandler(onBack = onDismiss)
    Box(
        modifier
            .width(PanelWidth)
            .clip(Multiplex.sheetShape)
            .background(Multiplex.palette.surface2)
            // Touches in the gaps between rows belong to the panel, not the video under it.
            .pointerInput(Unit) { awaitPointerEventScope { while (true) awaitPointerEvent() } }
            .padding(vertical = Multiplex.spacing.half),
    ) {
        val status by viewModel.engine.status.collectAsStateWithLifecycle()
        val now = (status as? PlaybackStatus.Active)?.nowPlaying
        if (now != null) {
            QueueList(viewModel) {
                Heading("Now Playing")
                QueueRow(now)
            }
        }
    }
}

/** What plays [now] and what follows. A row plays when tapped; its button takes it out. */
@Composable
private fun QueueList(viewModel: AppViewModel, now: @Composable () -> Unit) {
    val upNext by viewModel.upNext.collectAsStateWithLifecycle()
    LazyColumn {
        item { Column { now() } }
        item { Heading("Up Next") }
        if (upNext.isEmpty()) item { InlineMessage("Nothing is queued. Add more with Play Next or Add to Queue in an item's menu.") }
        // The same title can be queued twice, so a row is its place in the queue.
        itemsIndexed(upNext) { offset, item ->
            QueueRow(item, onPlay = { viewModel.playQueued(offset) }) {
                IconButton(onClick = { viewModel.removeQueued(offset) }) {
                    Icon(Icons.Default.Close, "Remove ${item.title} from the queue", tint = Multiplex.palette.textSecondary)
                }
            }
        }
    }
}

@Composable
private fun Heading(text: String) = Text(
    text,
    style = MaterialTheme.typography.titleMedium,
    color = Multiplex.palette.textPrimary,
    modifier = Modifier.padding(horizontal = Multiplex.spacing.gutter, vertical = Multiplex.spacing.quarter).semantics { heading() },
)

private val ArtWidth = 48.dp
private val RowHeight = 64.dp

@Composable
private fun QueueRow(item: NowPlaying, onPlay: (() -> Unit)? = null, trailing: @Composable () -> Unit = {}) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    // Artwork is asked for square, so a video's poster is cropped to a tile beside songs' covers.
    val aspect = MultiplexTokens.Primitive.TileAlbum
    Row(
        Modifier.fillMaxWidth()
            .then(if (onPlay == null) Modifier else Modifier.clickable(onClickLabel = "Play now", onClick = onPlay))
            .heightIn(min = RowHeight)
            .padding(start = spacing.gutter, end = if (onPlay == null) spacing.gutter else spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Box(Modifier.width(ArtWidth).aspectRatio(aspect.ratio).clip(Multiplex.tileShape).background(palette.surface3)) {
            MultiplexArtwork(item.artworkUrl, aspect, contentDescription = null, modifier = Modifier.matchParentSize())
        }
        Column(Modifier.weight(1f)) {
            Text(item.title, style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            item.subtitle?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
        }
        trailing()
    }
}
