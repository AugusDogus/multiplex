package gg.multiplex.android.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.LiveTv
import androidx.compose.material.icons.filled.Movie
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.PhotoLibrary
import androidx.compose.material.icons.filled.PushPin
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Tv
import androidx.compose.material.icons.filled.Warning
import androidx.compose.material.icons.outlined.PushPin
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.LocalNetwork
import gg.multiplex.android.PinnedLibraries
import gg.multiplex.android.Remote
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaKind

private val RowGlyph = 20.dp
private val RowHeight = 48.dp

/**
 * The library switcher: the libraries pinned in Plex, then, behind See All Libraries, every
 * server's. Pins are Plex's own, so pinning here pins in every Plex app.
 */
@Composable
internal fun LibrarySwitcher(viewModel: AppViewModel, shelves: List<ServerShelf>, current: LibrarySource.OnServer?, onDismiss: () -> Unit) {
    val nav = LocalNavigator.current
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    val pinned = LibrarySource.pinned(ServerShelf.libraries(shelves), pins.sources)
    // With nothing pinned the first view would be empty, so start on the full list.
    var all by remember { mutableStateOf(pinned.isEmpty()) }
    val spacing = Multiplex.spacing
    val palette = Multiplex.palette
    val open: (LibrarySource.OnServer) -> Unit = { source ->
        onDismiss()
        nav.openLibrary(source)
    }
    MultiplexSheet(onDismiss) {
        BackHandler(enabled = all && pinned.isNotEmpty()) { all = false }
        Row(Modifier.padding(horizontal = spacing.gutter).padding(bottom = spacing.half), verticalAlignment = Alignment.CenterVertically) {
            if (all && pinned.isNotEmpty()) IconButton(onClick = { all = false }) { Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back to pinned libraries") }
            Column {
                Text(if (all) "All Libraries" else "Pinned Libraries", style = MaterialTheme.typography.titleLarge, color = palette.textPrimary, modifier = Modifier.semantics { heading() })
                if (!all) Text("Quick access to the libraries you've pinned.", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
            }
        }
        HorizontalDivider(color = palette.surface4)
        Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()).padding(spacing.half)) {
            if (!all) {
                pinned.forEach { SourceRow(it, it == current, pins, viewModel, open) }
            } else {
                shelves.forEach { shelf -> Shelf(shelf, current, pins, viewModel, open) }
            }
        }
        if (!all) {
            FilledTonalButton(onClick = { all = true }, modifier = Modifier.fillMaxWidth().padding(horizontal = spacing.gutter, vertical = spacing.half)) { Text("See All Libraries") }
        }
    }
}

/** Which server's Live TV is open, for a viewer who has several. */
@Composable
internal fun LiveTvSwitcher(sources: List<LibrarySource.OnServer>, current: LibrarySource.OnServer?, onDismiss: () -> Unit) {
    val nav = LocalNavigator.current
    val spacing = Multiplex.spacing
    MultiplexSheet(onDismiss) {
        Text(MediaKind.LiveTv.label, Modifier.padding(horizontal = spacing.gutter).padding(bottom = spacing.half).semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary)
        HorizontalDivider(color = Multiplex.palette.surface4)
        Column(Modifier.weight(1f, fill = false).verticalScroll(rememberScrollState()).padding(spacing.half)) {
            sources.forEach { source ->
                SourceRow(source.place, glyph(source.kind), source == current, Modifier.fillMaxWidth()) {
                    onDismiss()
                    nav.liveTv = source
                }
            }
        }
    }
}

@Composable
private fun ServerHeading(name: String, trailing: @Composable () -> Unit = {}) {
    Row(Modifier.fillMaxWidth().heightIn(min = RowHeight).padding(horizontal = Multiplex.spacing.half), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half)) {
        Text(name, style = MaterialTheme.typography.titleSmall, color = Multiplex.palette.textSecondary, modifier = Modifier.weight(1f).semantics { heading() }, maxLines = 1, overflow = TextOverflow.Ellipsis)
        trailing()
    }
}

@Composable
private fun Shelf(shelf: ServerShelf, current: LibrarySource.OnServer?, pins: PinnedLibraries, viewModel: AppViewModel, onOpen: (LibrarySource.OnServer) -> Unit) {
    // Live TV has its own place.
    val libraries = shelf.libraries.let { all -> if (all is Remote.Loaded) Remote.Loaded(all.value.filter { it.kind != MediaKind.LiveTv }) else all }
    ServerHeading(shelf.name) {
        when (libraries) {
            Remote.Idle, Remote.Loading -> BusySpinner(Modifier.size(RowGlyph).semantics { contentDescription = "Connecting to ${shelf.name}" })
            is Remote.Failed -> {
                Icon(Icons.Default.Warning, null, Modifier.size(RowGlyph), tint = Multiplex.palette.warning)
                IconButton(onClick = { viewModel.retryShelf(shelf.id) }) { Icon(Icons.Default.Refresh, "Try ${shelf.name} again") }
            }
            is Remote.Loaded -> Unit
        }
    }
    when {
        libraries is Remote.Failed -> {
            val blocked by viewModel.homeBlocked.collectAsStateWithLifecycle()
            Note(LocalNetwork.silence(shelf.name, blocked))
            if (blocked) TextButton(onClick = viewModel::allowHome) { Text(LocalNetwork.ALLOW) }
        }
        libraries is Remote.Loaded && libraries.value.isEmpty() -> Note("No libraries found")
        libraries is Remote.Loaded -> libraries.value.forEach { SourceRow(it, it == current, pins, viewModel, onOpen) }
    }
}

@Composable
private fun Note(text: String) {
    Text(text, style = MaterialTheme.typography.bodySmall, color = Multiplex.palette.textSecondary, modifier = Modifier.padding(horizontal = Multiplex.spacing.half, vertical = Multiplex.spacing.quarter))
}

private fun glyph(kind: MediaKind): ImageVector = when (kind) {
    MediaKind.Movies -> Icons.Default.Movie
    MediaKind.Tv -> Icons.Default.Tv
    MediaKind.Music -> Icons.Default.MusicNote
    MediaKind.Photos -> Icons.Default.PhotoLibrary
    MediaKind.LiveTv -> Icons.Default.LiveTv
}

@Composable
private fun SourceRow(source: LibrarySource.OnServer, open: Boolean, pins: PinnedLibraries, viewModel: AppViewModel, onOpen: (LibrarySource.OnServer) -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        SourceRow(source.title, glyph(source.kind), open, Modifier.weight(1f)) { onOpen(source) }
        val pin = source.pin
        if (pin == null) {
            Box(Modifier.size(RowHeight))
        } else {
            val isPinned = pins.isPinned(pin.identity)
            IconButton(onClick = { viewModel.togglePinnedLibrary(source) }, enabled = !pins.isSaving(pin.identity)) {
                Icon(if (isPinned) Icons.Filled.PushPin else Icons.Outlined.PushPin, if (isPinned) "Unpin ${source.title}" else "Pin ${source.title}", Modifier.size(RowGlyph), tint = Multiplex.palette.textSecondary)
            }
        }
    }
}

@Composable
private fun SourceRow(name: String, icon: ImageVector, open: Boolean, modifier: Modifier, onOpen: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Row(
        modifier
            .heightIn(min = RowHeight)
            .clip(Multiplex.tileShape)
            .then(if (open) Modifier.background(palette.surface3) else Modifier)
            .semantics { selected = open }
            .clickable(role = Role.Button, onClick = onOpen)
            .padding(horizontal = spacing.half),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
    ) {
        Icon(icon, null, Modifier.size(RowGlyph), tint = palette.textPrimary)
        Text(name, style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}
