package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.PlaylistAdd
import androidx.compose.material.icons.filled.BookmarkAdd
import androidx.compose.material.icons.filled.BookmarkAdded
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.DownloadDone
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.MoreHoriz
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItem
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomRequest
import gg.multiplex.android.Watchlist
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.HeroGlassButton
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.withWatched
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistType
import kotlinx.coroutines.launch

/**
 * Details in a native sheet. Containers (season, artist, album, photo album) drill down through
 * `/children`; shows hand off to the full Show screen; playables offer Play, Resume and Watch Together.
 */
@Composable
fun DetailsSheet(root: MediaItem, viewModel: AppViewModel, onDismiss: () -> Unit, onPlay: () -> Unit, onOpenShow: (MediaItem) -> Unit) {
    var stack by remember(root.ratingKey) { mutableStateOf(listOf(root)) }
    val item = stack.last()
    val version by viewModel.progressVersion.collectAsStateWithLifecycle()
    var children by remember(item.ratingKey) { mutableStateOf<List<MediaItem>?>(null) }
    LaunchedEffect(item.ratingKey, version) { if (!item.isPlayable) children = viewModel.children(item) }
    val roomRequest by viewModel.roomRequest.collectAsStateWithLifecycle()
    val replace: (MediaItem) -> Unit = { fresh -> stack = stack.map { if (it.ratingKey == fresh.ratingKey) fresh else it } }
    // The tapped tile may be older than the server: shelves, hubs and search keep their own copies.
    LaunchedEffect(item.ratingKey, version) { if (WatchedActions.canMark(item)) viewModel.latest(item)?.let(replace) }
    val downloads = LocalDownloads.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing

    MultiplexSheet(onDismiss = { if (stack.size > 1) stack = stack.dropLast(1) else onDismiss() }) {
        Column(Modifier.padding(horizontal = spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
            Column(verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
                item.grandparentTitle?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.accent) }
                Text(item.title, style = MaterialTheme.typography.titleLarge, color = palette.textPrimary)
                detailsMeta(item)?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.textSecondary) }
            }
            item.summary?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = 6, overflow = TextOverflow.Ellipsis) }
            // One row on most phones; narrow ones or large text wrap the two icon buttons, together, under
            // the pills. Touch targets already pad the pills vertically, so rows sit closer than columns.
            FlowRow(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(spacing.half),
                verticalArrangement = Arrangement.spacedBy(spacing.quarter),
                itemVerticalAlignment = Alignment.CenterVertically,
            ) {
                if (item.isPlayable) {
                    Button(onClick = { viewModel.open(item, children ?: listOf(item)); onPlay() }, contentPadding = PillPadding, modifier = Modifier.weight(1f)) {
                        ButtonLabel(if (timeLeft(item) != null) "Resume" else "Play", Icons.Default.PlayArrow)
                    }
                    if (item.type != "track" && item.type != "photo") {
                        // The sheet stays up under the friend picker; the shell closes it once the room opens.
                        FilledTonalButton(onClick = { viewModel.pickFriends(item) }, contentPadding = PillPadding) {
                            ButtonLabel("Watch Together", Icons.Default.Groups, busy = roomRequest == RoomRequest.Starting(item.ratingKey))
                        }
                    }
                }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    if (item.isPlayable && item.type in DOWNLOADABLE) {
                        DownloadAction(downloads[item.ratingKey], item.title, onDownload = { viewModel.download(item) }, onDelete = { viewModel.deleteDownload(item) }, tonal = true)
                    }
                    OverflowActions(item, viewModel, onWatchedChange = { replace(item.withWatched(it)) }, onDismiss)
                }
            }
            (downloads[item.ratingKey] as? DownloadState.Failed)?.let { failed ->
                Text(failed.error.message, style = MaterialTheme.typography.bodyMedium, color = palette.warning)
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

/** Tighter than Material's 24dp, so both pills and the icon buttons share one row on a phone. */
private val PillPadding = PaddingValues(horizontal = 16.dp)

/** What the details overflow is showing. */
private enum class OverflowStage { Closed, Actions, Playlists, NewPlaylist }

/**
 * Everything beyond the main actions, behind one `…` button as on Web: watched state, the Watchlist
 * toggle, Add to Playlist, Remove from Continue Watching, and Delete for an open playlist. Each
 * shows only when it applies to [item], and the button spins while a change is saving.
 */
@Composable
private fun OverflowActions(item: MediaItem, viewModel: AppViewModel, onWatchedChange: (Boolean) -> Unit, onDismiss: () -> Unit) {
    val playlists by viewModel.playlists.collectAsStateWithLifecycle()
    val watchlist by viewModel.watchlist.collectAsStateWithLifecycle()
    val scope = rememberCoroutineScope()
    var stage by remember(item.ratingKey) { mutableStateOf(OverflowStage.Closed) }
    var removed by remember(item.ratingKey) { mutableStateOf(false) }
    var marking by remember(item.ratingKey) { mutableStateOf(false) }
    val watched = WatchedActions.of(item)
    val toggle = WatchlistToggle.of(item, watchlist)
    val targets = playlistTargets(item, playlists)
    val removable = canRemoveFromContinueWatching(item) && !removed
    val openPlaylist = (playlists as? Remote.Loaded)?.value?.firstOrNull { item.type == Playlist.TYPE && it.ratingKey == item.ratingKey }
    if (!watched.any && toggle == null && targets == null && !removable && openPlaylist == null) return
    val close = { stage = OverflowStage.Closed }
    val busy = marking || toggle?.saving == true
    Box {
        FilledTonalIconButton(onClick = { stage = OverflowStage.Actions }, enabled = !busy) {
            if (busy) BusySpinner(Modifier.size(ButtonDefaults.IconSize)) else Icon(Icons.Default.MoreHoriz, "More actions for ${item.title}")
        }
        DropdownMenu(expanded = stage == OverflowStage.Actions, onDismissRequest = close) {
            WatchedMenuActions(watched) { mark ->
                close()
                marking = true
                scope.launch {
                    if (viewModel.setWatched(item, mark)) onWatchedChange(mark)
                    marking = false
                }
            }
            if (toggle != null) {
                MenuAction(toggle.label, if (toggle.onList) Icons.Default.BookmarkAdded else Icons.Default.BookmarkAdd) {
                    close()
                    viewModel.toggleWatchlist(toggle.entry)
                }
            }
            if (targets != null) MenuAction(ADD_TO_PLAYLIST, Icons.AutoMirrored.Filled.PlaylistAdd) { stage = OverflowStage.Playlists }
            if (removable) {
                RemoveFromContinueWatchingAction {
                    close()
                    removed = true
                    viewModel.removeFromContinueWatching(item)
                }
            }
            if (openPlaylist != null) DeletePlaylistAction(openPlaylist) { viewModel.deletePlaylist(openPlaylist); onDismiss() }
        }
        DropdownMenu(expanded = stage == OverflowStage.Playlists, onDismissRequest = close) {
            targets.orEmpty().forEach { playlist ->
                DropdownMenuItem(text = { Text(playlist.title) }, onClick = { viewModel.addToPlaylist(playlist, item); close() })
            }
            DropdownMenuItem(text = { Text("New playlist") }, onClick = { stage = OverflowStage.NewPlaylist })
        }
    }
    if (stage == OverflowStage.NewPlaylist) NewPlaylistDialog(onCreate = { viewModel.createPlaylist(it, item); close() }, onDismiss = close)
}

const val ADD_TO_PLAYLIST = "Add to Playlist"

@Composable
private fun NewPlaylistDialog(onCreate: (String) -> Unit, onDismiss: () -> Unit) {
    var title by remember { mutableStateOf("") }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("New playlist") },
        text = { OutlinedTextField(value = title, onValueChange = { title = it }, singleLine = true, label = { Text("Name") }) },
        confirmButton = { TextButton(onClick = { onCreate(title) }, enabled = title.isNotBlank()) { Text("Create") } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } },
    )
}

/** Delete asks for a second tap, as deleting a download does; closing the menu forgets the first. */
@Composable
private fun DeletePlaylistAction(playlist: Playlist, onDelete: () -> Unit) {
    var confirm by remember(playlist.ratingKey) { mutableStateOf(false) }
    val color = if (confirm) Multiplex.palette.warning else Multiplex.palette.textPrimary
    DropdownMenuItem(
        text = { Text(deletePlaylistLabel(confirm), color = color) },
        leadingIcon = { Icon(Icons.Default.Delete, null, tint = color) },
        onClick = { if (confirm) onDelete() else confirm = true },
    )
}

/** Add to / Remove from Watchlist as a glass hero pill, for the Show screen. Taps while a save is pending are ignored. */
@Composable
fun HeroWatchlistButton(item: MediaItem, viewModel: AppViewModel) {
    val watchlist by viewModel.watchlist.collectAsStateWithLifecycle()
    val toggle = WatchlistToggle.of(item, watchlist) ?: return
    HeroGlassButton(toggle.label, if (toggle.onList) Icons.Default.BookmarkAdded else Icons.Default.BookmarkAdd) {
        if (!toggle.saving) viewModel.toggleWatchlist(toggle.entry)
    }
}

fun deletePlaylistLabel(confirming: Boolean): String = if (confirming) "Tap again to delete" else "Delete playlist"

/** Only an item with a resume point is on Continue Watching. */
fun canRemoveFromContinueWatching(item: MediaItem): Boolean = (item.viewOffset ?: 0L) > 0L

/** The Watchlist toggle for an item: whether it is on the list, and whether a tap on it is saving. */
data class WatchlistToggle(val entry: WatchlistItem, val onList: Boolean, val saving: Boolean) {
    val label: String get() = label(onList)

    companion object {
        fun label(onList: Boolean): String = if (onList) "Remove from Watchlist" else "Add to Watchlist"

        /** Null when Discover cannot hold [item] or the Watchlist has not loaded, so no toggle shows. */
        fun of(item: MediaItem, watchlist: Remote<Watchlist>): WatchlistToggle? {
            val list = (watchlist as? Remote.Loaded)?.value ?: return null
            val entry = WatchlistItem.of(item) ?: return null
            return WatchlistToggle(entry, list.contains(entry.ratingKey), list.isSaving(entry.ratingKey))
        }
    }
}

/**
 * The regular playlists [item] can join, matching its type; smart playlists fill themselves.
 * Null when the item cannot go in any playlist, so no Add to Playlist action shows.
 */
fun playlistTargets(item: MediaItem, playlists: Remote<List<Playlist>>): List<Playlist>? {
    val type = PlaylistType.forItem(item) ?: return null
    return (playlists as? Remote.Loaded)?.value.orEmpty().filter { it.type == type && !it.smart }
}

/** Item types whose original file can be kept offline. */
val DOWNLOADABLE = setOf("movie", "episode", "track")

/**
 * Download control for one item: download, progress with cancel, then a downloaded mark that
 * asks for a second tap before deleting the offline copy. A failed download offers a retry.
 * [tonal] fills the button, so it holds its own beside filled pills.
 */
@Composable
fun DownloadAction(state: DownloadState?, title: String, onDownload: () -> Unit, onDelete: () -> Unit, tonal: Boolean = false) {
    val palette = Multiplex.palette
    var confirmDelete by remember(state is DownloadState.Done) { mutableStateOf(false) }

    @Composable
    fun Control(onClick: () -> Unit, content: @Composable () -> Unit) =
        if (tonal) FilledTonalIconButton(onClick = onClick, content = content) else IconButton(onClick = onClick, content = content)

    when (state) {
        null -> Control(onDownload) { Icon(Icons.Default.Download, "Download $title", tint = palette.textPrimary) }
        is DownloadState.Failed -> Control(onDownload) { Icon(Icons.Default.Download, "Retry download of $title", tint = palette.warning) }
        is DownloadState.Running -> Control(onDelete) {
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
        is DownloadState.Done -> Control({ if (confirmDelete) onDelete() else confirmDelete = true }) {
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
