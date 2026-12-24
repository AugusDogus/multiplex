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
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Close
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/** The music queue, over the page the mini player is on. */
@Composable
internal fun QueueSheet(viewModel: AppViewModel, onDismiss: () -> Unit) {
    MultiplexSheet(onDismiss) { QueueList(viewModel) }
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
    ) { QueueList(viewModel) }
}

/** What plays now and what follows. A row plays when tapped; its button takes it out. */
@Composable
private fun QueueList(viewModel: AppViewModel) {
    val status by viewModel.engine.status.collectAsStateWithLifecycle()
    val upNext by viewModel.upNext.collectAsStateWithLifecycle()
    val now = (status as? PlaybackStatus.Active)?.nowPlaying ?: return
    LazyColumn {
        item { Heading("Now Playing") }
        item { QueueRow(now) }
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
