package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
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
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.style.TextOverflow
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ui.primitives.MultiplexHero
import gg.multiplex.android.ui.primitives.MultiplexSheet
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

fun aspectFor(kind: MediaKind): MultiplexAspect = when (kind) {
    MediaKind.Movies, MediaKind.Tv -> MultiplexTokens.Primitive.TilePoster
    MediaKind.LiveTv -> MultiplexTokens.Primitive.TileChannel
    MediaKind.Music -> MultiplexTokens.Primitive.TileAlbum
    MediaKind.Photos -> MultiplexTokens.Primitive.TilePhoto
}

/** Hero + shelves for Movies, TV and Music; a photo grid for Photos. Tapping a tile opens details. */
@Composable
fun LibraryScreen(kind: MediaKind, libraries: List<Library>, viewModel: AppViewModel, onPlay: () -> Unit) {
    val ofKind = libraries.filter { it.kind == kind }
    var details by remember(kind) { mutableStateOf<MediaItem?>(null) }
    val aspect = aspectFor(kind)
    val tileWidth = posterWidth(aspect)
    val bottom = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + Multiplex.viewport.vh(MultiplexTokens.Primitive.MiniPlayerHeightVh * 2)

    if (ofKind.isEmpty()) {
        LoadinglessEmpty("No ${kind.label} libraries on this server.")
        return
    }

    if (kind == MediaKind.Photos) {
        val photos = ofKind.flatMap { it.items }
        LazyVerticalGrid(
            columns = GridCells.Adaptive(tileWidth),
            contentPadding = PaddingValues(start = Multiplex.spacing.gutter, end = Multiplex.spacing.gutter, top = Multiplex.spacing.gutter, bottom = bottom),
            horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
            verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
            modifier = Modifier.fillMaxSize(),
        ) {
            items(photos, key = { it.ratingKey }) { item ->
                MultiplexTile(item.title, item.thumb, aspect, tileWidth, onClick = {
                    if (item.isPlayable) viewModel.open(item, photos) else details = item
                })
            }
        }
    } else {
        val all = ofKind.flatMap { it.items }
        val hero = all.firstOrNull { it.art != null } ?: all.firstOrNull()
        val resume = all.filter { it.progress != null }
        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = bottom), verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter)) {
            hero?.let { item ->
                item(key = "hero") {
                    MultiplexHero(item.title, item.art ?: item.thumb, overline = kind.label, summary = item.summary) {
                        Button(onClick = { if (item.isPlayable) { viewModel.open(item); onPlay() } else details = item }) {
                            Icon(Icons.Default.PlayArrow, null)
                            Text(if (item.isPlayable) "Play" else "Open")
                        }
                        FilledTonalButton(onClick = { details = item }) { Text("Details") }
                    }
                }
            }
            if (resume.isNotEmpty()) {
                item(key = "resume") {
                    MultiplexShelf("Continue", resume, key = { it.ratingKey }) { item ->
                        MultiplexTile(item.title, item.thumb, aspect, tileWidth, onClick = { details = item }, progress = item.progress)
                    }
                }
            }
            items(ofKind, key = { it.section.key }) { library ->
                MultiplexShelf(library.section.title, library.items, key = { it.ratingKey }) { item ->
                    MultiplexTile(item.title, item.thumb, aspect, tileWidth, onClick = { details = item }, subtitle = item.year?.toString() ?: item.parentTitle)
                }
            }
        }
    }

    details?.let { item ->
        DetailsSheet(item, viewModel, onDismiss = { details = null }, onPlay = {
            details = null
            onPlay()
        })
    }
}

@Composable
private fun LoadinglessEmpty(message: String) {
    Column(Modifier.fillMaxSize().padding(Multiplex.spacing.gutter), verticalArrangement = Arrangement.Center) {
        Text(message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textSecondary)
    }
}

/**
 * Details in a native sheet. Containers (show, season, artist, album, photo album) drill down
 * through `/children`; playables offer Play, Resume and Watch Together.
 */
@Composable
private fun DetailsSheet(root: MediaItem, viewModel: AppViewModel, onDismiss: () -> Unit, onPlay: () -> Unit) {
    var stack by remember(root.ratingKey) { mutableStateOf(listOf(root)) }
    val item = stack.last()
    var children by remember(item.ratingKey) { mutableStateOf<List<MediaItem>?>(null) }
    LaunchedEffect(item.ratingKey) { if (!item.isPlayable) children = viewModel.children(item) }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing

    MultiplexSheet(onDismiss = { if (stack.size > 1) stack = stack.dropLast(1) else onDismiss() }) {
        Column(Modifier.padding(horizontal = spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
            item.grandparentTitle?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = palette.accent) }
            Text(item.title, style = MaterialTheme.typography.titleLarge, color = palette.textPrimary)
            item.summary?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = 6, overflow = TextOverflow.Ellipsis) }
            if (item.isPlayable) {
                Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                    Button(onClick = { viewModel.open(item, children ?: listOf(item)); onPlay() }) {
                        Icon(Icons.Default.PlayArrow, null)
                        Text(item.viewOffset?.let { "Resume ${formatClock(it)}" } ?: "Play")
                    }
                    if (item.type != "track" && item.type != "photo") {
                        FilledTonalButton(onClick = { viewModel.startWatchTogether(item); onDismiss() }) {
                            Icon(Icons.Default.Groups, null)
                            Text("Watch Together")
                        }
                    }
                }
            }
        }
        val list = children.orEmpty()
        LazyColumn(Modifier.fillMaxWidth(), contentPadding = PaddingValues(vertical = spacing.half)) {
            items(list, key = { it.ratingKey }) { child ->
                ListItem(
                    onClick = {
                        if (child.isPlayable && child.type != "photo") {
                            viewModel.open(child, list)
                            onPlay()
                        } else if (child.isPlayable) {
                            viewModel.open(child, list)
                        } else {
                            stack = stack + child
                        }
                    },
                    supportingContent = child.index?.let { index -> { Text(if (child.type == "episode") "Episode $index" else "#$index") } },
                    trailingContent = child.duration?.let { d -> { Text(formatClock(d)) } },
                    colors = ListItemDefaults.colors(containerColor = palette.surface2, contentColor = palette.textPrimary, supportingContentColor = palette.textSecondary, trailingContentColor = palette.textTertiary),
                ) { Text(child.title, maxLines = 1, overflow = TextOverflow.Ellipsis) }
            }
        }
        Spacer(Modifier.height(spacing.gutter))
    }
}
