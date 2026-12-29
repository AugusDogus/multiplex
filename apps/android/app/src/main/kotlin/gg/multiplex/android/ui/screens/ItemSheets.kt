package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.PlaylistAdd
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.outlined.VideoFile
import androidx.compose.material3.Button
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.MultiplexBadge
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.InfoRow
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaReport
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistType
import gg.multiplex.core.media.StreamReport
import kotlinx.coroutines.launch

/** A sheet's title and what it is about. */
@Composable
internal fun SheetTitle(title: String, subtitle: String? = null, modifier: Modifier = Modifier) {
    Column(modifier.fillMaxWidth().padding(horizontal = Multiplex.spacing.gutter)) {
        Text(title, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, modifier = Modifier.semantics { heading() })
        subtitle?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary, maxLines = 2, overflow = TextOverflow.Ellipsis) }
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

/** Names a new playlist for [item], or picks one it can join. The sheet closes once the server has saved it. */
@Composable
internal fun AddToPlaylistSheet(item: MediaItem, viewModel: AppViewModel, onDismiss: () -> Unit) {
    val server = LocalServer.current
    val all by viewModel.playlists.collectAsStateWithLifecycle()
    val playlists = all[server.machineIdentifier] ?: Remote.Loading
    val scope = rememberCoroutineScope()
    var title by remember { mutableStateOf("") }
    // The playlist being saved to, or blank for a new one.
    var saving by remember { mutableStateOf<String?>(null) }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    LaunchedEffect(server) { viewModel.loadPlaylists(server) }
    fun save(key: String, work: suspend () -> Boolean) {
        if (saving != null) return
        saving = key
        scope.launch {
            if (work()) onDismiss()
            saving = null
        }
    }
    val create = { if (title.isNotBlank()) save("") { viewModel.createPlaylist(server, title, item) } }
    MultiplexSheet(onDismiss) {
        Column(Modifier.imePadding().verticalScroll(rememberScrollState()).padding(bottom = spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
            SheetTitle(ItemAction.AddToPlaylist.label, item.title)
            Row(Modifier.padding(horizontal = spacing.gutter), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                OutlinedTextField(
                    title,
                    onValueChange = { title = it },
                    placeholder = { Text("New playlist name") },
                    singleLine = true,
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
                    keyboardActions = KeyboardActions(onDone = { create() }),
                    modifier = Modifier.weight(1f),
                )
                Button(onClick = create, enabled = title.isNotBlank() && saving == null) { ButtonLabel("Create", Icons.Default.Add, busy = saving == "") }
            }
            val targets = playlistTargets(item, playlists).orEmpty()
            when {
                playlists is Remote.Failed -> Gutters { InlineMessage(playlists.error, onRetry = { viewModel.loadPlaylists(server) }) }
                playlists !is Remote.Loaded -> Box(Modifier.fillMaxWidth().padding(spacing.gutter), contentAlignment = Alignment.Center) {
                    BusySpinner(Modifier.size(SheetGlyph).semantics { contentDescription = "Loading playlists" })
                }
                targets.isEmpty() -> Gutters { InlineMessage("No playlists yet. Create one above.") }
                else -> targets.forEach { playlist ->
                    Row(
                        Modifier.fillMaxWidth().clickable(enabled = saving == null, role = Role.Button) { save(playlist.ratingKey) { viewModel.addToPlaylist(server, playlist, item) } }
                            .heightIn(min = SheetRowHeight).padding(horizontal = spacing.gutter),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(spacing.half),
                    ) {
                        if (saving == playlist.ratingKey) BusySpinner(Modifier.size(SheetGlyph)) else Icon(Icons.AutoMirrored.Filled.PlaylistAdd, null, Modifier.size(SheetGlyph), tint = palette.textSecondary)
                        Text(playlist.title, style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f))
                        playlist.leafCount?.let { Text(MediaFormat.itemCount(it), style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, maxLines = 1) }
                    }
                }
            }
        }
    }
}

private val SheetGlyph = 20.dp
internal val SheetRowHeight = 48.dp

/** Get Info: the media, its file, and every stream in it, from the full item. */
@Composable
internal fun MediaInfoSheet(item: MediaItem, viewModel: AppViewModel, onDismiss: () -> Unit) {
    val server = LocalServer.current
    val details by remember(server, item.ratingKey) { viewModel.catalog.details(server, item) }.collectAsStateWithLifecycle()
    // Rows in lists leave the streams out.
    var loading by remember(item.ratingKey) { mutableStateOf(true) }
    LaunchedEffect(server, item.ratingKey) {
        viewModel.loadDetails(server, item)
        loading = false
    }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val versions = MediaReport.of(details.item)
    MultiplexSheet(onDismiss) {
        SheetTitle(ItemAction.GetInfo.label, item.title, Modifier.padding(bottom = spacing.half))
        HorizontalDivider(color = palette.surface4)
        Column(Modifier.verticalScroll(rememberScrollState()).padding(spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.gutter)) {
            val hasStreams = versions.any { version -> version.parts.any { it.streams.isNotEmpty() } }
            when {
                loading && !hasStreams -> Box(Modifier.fillMaxWidth(), contentAlignment = Alignment.Center) { BusySpinner(Modifier.size(SheetGlyph).semantics { contentDescription = "Loading media info" }) }
                versions.isEmpty() -> InlineMessage(details.error?.message ?: "No media information is available for this item.", details = details.error?.details)
                else -> versions.forEach { version ->
                    Column(verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                        Text(version.label, style = MaterialTheme.typography.titleMedium, color = palette.textPrimary)
                        InfoRows(version.rows)
                        version.parts.forEach { part ->
                            part.file?.let { file ->
                                Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                                    Icon(Icons.Outlined.VideoFile, null, Modifier.size(SheetGlyph), tint = palette.textSecondary)
                                    Text(file, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
                                }
                            }
                            InfoRows(part.rows)
                            part.streams.forEach { StreamCard(it) }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun StreamCard(stream: StreamReport) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(
        Modifier.fillMaxWidth().clip(Multiplex.tileShape).background(palette.surface1).border(1.dp, palette.surface4, Multiplex.tileShape).padding(spacing.half + spacing.quarter),
        verticalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            MultiplexBadge(stream.kind.name)
            Text(stream.title, style = MaterialTheme.typography.titleSmall, color = palette.textPrimary)
        }
        InfoRows(stream.rows)
    }
}

@Composable
private fun InfoRows(rows: List<InfoRow>) {
    val columns = if (Multiplex.viewport.isExpanded) 3 else 2
    val spacing = Multiplex.spacing
    Column(verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
        rows.chunked(columns).forEach { line ->
            Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                line.forEach { row ->
                    Column(Modifier.weight(1f)) {
                        Text(row.label, style = MaterialTheme.typography.bodySmall, color = Multiplex.palette.textSecondary)
                        Text(row.value, style = MaterialTheme.typography.titleSmall, color = Multiplex.palette.textPrimary)
                    }
                }
                repeat(columns - line.size) { Box(Modifier.weight(1f)) }
            }
        }
    }
}
