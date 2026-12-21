package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.DownloadDone
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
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
import androidx.compose.ui.text.style.TextOverflow
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem

/**
 * Details in a native sheet. Containers (season, artist, album, photo album) drill down through
 * `/children`; shows hand off to the full Show screen; playables offer Play, Resume and Watch Together.
 */
@Composable
fun DetailsSheet(root: MediaItem, viewModel: AppViewModel, onDismiss: () -> Unit, onPlay: () -> Unit, onOpenShow: (MediaItem) -> Unit) {
    var stack by remember(root.ratingKey) { mutableStateOf(listOf(root)) }
    val item = stack.last()
    var children by remember(item.ratingKey) { mutableStateOf<List<MediaItem>?>(null) }
    LaunchedEffect(item.ratingKey) { if (!item.isPlayable) children = viewModel.children(item) }
    val downloads = LocalDownloads.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing

    MultiplexSheet(onDismiss = { if (stack.size > 1) stack = stack.dropLast(1) else onDismiss() }) {
        Column(Modifier.padding(horizontal = spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
            item.grandparentTitle?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.accent) }
            Text(item.title, style = MaterialTheme.typography.titleLarge, color = palette.textPrimary)
            detailsMeta(item)?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.textSecondary) }
            item.summary?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = 6, overflow = TextOverflow.Ellipsis) }
            if (item.isPlayable) {
                Row(horizontalArrangement = Arrangement.spacedBy(spacing.half), verticalAlignment = Alignment.CenterVertically) {
                    Button(onClick = { viewModel.open(item, children ?: listOf(item)); onPlay() }) {
                        Icon(Icons.Default.PlayArrow, null)
                        Text(if (timeLeft(item) != null) "Resume" else "Play")
                    }
                    if (item.type != "track" && item.type != "photo") {
                        FilledTonalButton(onClick = { viewModel.startWatchTogether(item); onDismiss() }) {
                            Icon(Icons.Default.Groups, null)
                            Text("Watch Together")
                        }
                    }
                    if (item.type in DOWNLOADABLE) {
                        DownloadAction(downloads[item.ratingKey], item.title, onDownload = { viewModel.download(item) }, onDelete = { viewModel.deleteDownload(item) })
                    }
                }
                (downloads[item.ratingKey] as? DownloadState.Failed)?.let { failed ->
                    Text(failed.error.message, style = MaterialTheme.typography.bodyMedium, color = palette.warning)
                }
            }
        }
        val list = children.orEmpty()
        LazyColumn(Modifier.fillMaxWidth(), contentPadding = PaddingValues(vertical = spacing.half)) {
            items(list, key = { it.ratingKey }) { child ->
                ListItem(
                    onClick = {
                        when {
                            child.type == "show" -> onOpenShow(child)
                            child.isPlayable && child.type != "photo" -> {
                                viewModel.open(child, list)
                                onPlay()
                            }
                            child.isPlayable -> viewModel.open(child, list)
                            else -> stack = stack + child
                        }
                    },
                    supportingContent = child.index?.let { index -> { Text(if (child.type == "episode") "Episode $index" else "#$index") } },
                    trailingContent = {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            if (child.isWatched) {
                                Icon(Icons.Default.CheckCircle, "Watched", tint = palette.textSecondary)
                            } else {
                                child.duration?.takeIf { it > 0 }?.let { Text(MediaFormat.duration(it)) }
                            }
                            if (child.type in DOWNLOADABLE) {
                                DownloadAction(downloads[child.ratingKey], child.title, onDownload = { viewModel.download(child) }, onDelete = { viewModel.deleteDownload(child) })
                            }
                        }
                    },
                    colors = ListItemDefaults.colors(containerColor = palette.surface2, contentColor = palette.textPrimary, supportingContentColor = palette.textSecondary, trailingContentColor = palette.textTertiary),
                ) { Text(child.title, maxLines = 1, overflow = TextOverflow.Ellipsis) }
            }
        }
        Spacer(Modifier.height(spacing.gutter))
    }
}

/** Item types whose original file can be kept offline. */
val DOWNLOADABLE = setOf("movie", "episode", "track")

/**
 * Download control for one item: download, progress with cancel, then a downloaded mark that
 * asks for a second tap before deleting the offline copy. A failed download offers a retry.
 */
@Composable
fun DownloadAction(state: DownloadState?, title: String, onDownload: () -> Unit, onDelete: () -> Unit) {
    val palette = Multiplex.palette
    var confirmDelete by remember(state is DownloadState.Done) { mutableStateOf(false) }
    when (state) {
        null -> IconButton(onClick = onDownload) { Icon(Icons.Default.Download, "Download $title", tint = palette.textPrimary) }
        is DownloadState.Failed -> IconButton(onClick = onDownload) { Icon(Icons.Default.Download, "Retry download of $title", tint = palette.warning) }
        is DownloadState.Running -> IconButton(onClick = onDelete) {
            Box(contentAlignment = Alignment.Center) {
                val fraction = state.fraction
                if (fraction == null) {
                    CircularProgressIndicator(color = palette.accent, trackColor = palette.surface4)
                } else {
                    CircularProgressIndicator(progress = { fraction }, color = palette.accent, trackColor = palette.surface4)
                }
                Icon(Icons.Default.Close, "Cancel download of $title", tint = palette.textPrimary)
            }
        }
        is DownloadState.Done -> IconButton(onClick = { if (confirmDelete) onDelete() else confirmDelete = true }) {
            if (confirmDelete) {
                Icon(Icons.Default.Delete, "Delete download of $title", tint = palette.warning)
            } else {
                Icon(Icons.Default.DownloadDone, "$title is downloaded; tap again to delete", tint = palette.textPrimary)
            }
        }
    }
}

/** `S1 · E3 · 12m left` or `2019 · 1h 36m`: the details sheet's one metadata line, in the shared formats. */
fun detailsMeta(item: MediaItem): String? = listOfNotNull(
    episodeNumber(item) ?: item.year?.toString(),
    timeLeft(item) ?: item.duration?.takeIf { it > 0 && item.type != "photo" }?.let(MediaFormat::duration),
).joinToString(" · ").ifEmpty { null }
