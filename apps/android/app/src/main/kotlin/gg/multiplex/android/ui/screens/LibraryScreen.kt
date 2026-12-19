package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalMinimumInteractiveComponentSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ui.primitives.MultiplexHero
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.MultiplexTile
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
fun LibraryScreen(
    kind: MediaKind,
    libraries: List<Library>,
    continueWatching: List<MediaItem>,
    viewModel: AppViewModel,
    onPlay: () -> Unit,
    onOpen: (MediaItem) -> Unit,
) {
    val ofKind = libraries.filter { it.kind == kind }
    val aspect = aspectFor(kind)
    val tileWidth = posterWidth(aspect)
    val bottom = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + Multiplex.viewport.vh(MultiplexTokens.Primitive.MiniPlayerHeightVh * 2)
    // Home (Movies) resumes everything; TV resumes episodes only.
    val resume = when (kind) {
        MediaKind.Movies -> continueWatching
        MediaKind.Tv -> continueWatching.filter { it.type == "episode" }
        else -> emptyList()
    }

    if (ofKind.isEmpty() && resume.isEmpty()) {
        LoadinglessEmpty("No ${kind.label} libraries on this server.")
        return
    }

    if (kind == MediaKind.Photos) {
        val photos = ofKind.flatMap { it.items }
        val top = WindowInsets.statusBars.asPaddingValues().calculateTopPadding() + LocalMinimumInteractiveComponentSize.current + Multiplex.spacing.half
        LazyVerticalGrid(
            columns = GridCells.Adaptive(tileWidth),
            contentPadding = PaddingValues(start = Multiplex.spacing.gutter, end = Multiplex.spacing.gutter, top = top, bottom = bottom),
            horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
            verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
            modifier = Modifier.fillMaxSize(),
        ) {
            items(photos, key = { it.ratingKey }) { item ->
                MultiplexTile(item.title, item.thumb, aspect, tileWidth, onClick = {
                    if (item.isPlayable) viewModel.open(item, photos) else onOpen(item)
                })
            }
        }
    } else {
        val all = ofKind.flatMap { it.items }
        val hero = all.firstOrNull { it.art != null } ?: all.firstOrNull()
        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = bottom), verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter)) {
            hero?.let { item ->
                item(key = "hero") {
                    MultiplexHero(item.title, item.art ?: item.thumb, summary = item.summary) {
                        Button(onClick = { if (item.isPlayable) { viewModel.open(item); onPlay() } else onOpen(item) }) {
                            Icon(Icons.Default.PlayArrow, null)
                            Text(if (item.isPlayable) "Play" else "Open")
                        }
                        FilledTonalButton(onClick = { onOpen(item) }) { Text("Details") }
                    }
                }
            }
            if (resume.isNotEmpty()) {
                item(key = "continue") {
                    ContinueWatchingShelf(resume, onResume = { item ->
                        viewModel.open(item)
                        onPlay()
                    })
                }
            }
            items(ofKind, key = { it.section.key }) { library ->
                MultiplexShelf(library.section.title, library.items, key = { it.ratingKey }) { item ->
                    MultiplexTile(item.title, item.thumb, aspect, tileWidth, onClick = { onOpen(item) }, subtitle = item.year?.toString() ?: item.parentTitle)
                }
            }
        }
    }
}

/** Server-wide Continue Watching: 16:9 stills with resume bars; a tap resumes immediately. */
@Composable
private fun ContinueWatchingShelf(items: List<MediaItem>, onResume: (MediaItem) -> Unit) {
    // A still spans two poster columns so the next one still peeks in.
    val width = posterWidth() * 2
    MultiplexShelf("Continue Watching", items, key = { it.ratingKey }) { item ->
        MultiplexTile(
            title = item.grandparentTitle ?: item.title,
            imagePath = item.thumb ?: item.art,
            aspect = MultiplexTokens.Primitive.TileStill,
            width = width,
            onClick = { onResume(item) },
            subtitle = episodeNumber(item)?.let { "$it · ${item.title}" } ?: item.year?.toString(),
            progress = item.progress,
        )
    }
}

/** `S1 · E3` for episodes; null for everything else. */
fun episodeNumber(item: MediaItem): String? {
    if (item.type != "episode") return null
    return listOfNotNull(item.parentIndex?.let { "S$it" }, item.index?.let { "E$it" }).joinToString(" · ").ifEmpty { null }
}

@Composable
private fun LoadinglessEmpty(message: String) {
    Column(Modifier.fillMaxSize().padding(Multiplex.spacing.gutter), verticalArrangement = Arrangement.Center) {
        Text(message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textSecondary)
    }
}
