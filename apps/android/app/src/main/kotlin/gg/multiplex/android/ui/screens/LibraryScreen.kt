package gg.multiplex.android.ui.screens

import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.LiveTv
import androidx.compose.material.icons.filled.PhotoLibrary
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.AssistChip
import androidx.compose.material3.AssistChipDefaults
import androidx.compose.material3.Button
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexHero
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.primitives.pressScale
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

/** Which Continue Watching entries a tab resumes: Movies only movies, TV only episodes, Home everything. */
fun resumeFor(kind: MediaKind?, continueWatching: List<MediaItem>): List<MediaItem> = when (kind) {
    null -> continueWatching
    MediaKind.Movies -> continueWatching.filter { it.type == "movie" }
    MediaKind.Tv -> continueWatching.filter { it.type == "episode" }
    MediaKind.LiveTv, MediaKind.Music, MediaKind.Photos -> emptyList()
}

/**
 * Bottom content padding that clears the floating navigation bar, mini-player and the system
 * navigation bar, so the last shelf always scrolls fully above the chrome.
 */
@Composable
private fun bottomClearance(): Dp {
    val chrome = LocalChromePadding.current.calculateBottomPadding()
    val system = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()
    return maxOf(chrome, system) + Multiplex.spacing.gutter
}

/**
 * Home: a hero, quick access to Live TV and Photos right under it, unified Continue Watching
 * across Movies and TV, offline downloads, then a shelf per Movies, TV and Music library.
 */
@Composable
fun HomeScreen(home: Home, viewModel: AppViewModel, onPlay: () -> Unit, onOpen: (MediaItem) -> Unit, onLiveTv: () -> Unit, onPhotos: () -> Unit) {
    val downloads = LocalDownloads.current
    val offline = downloads.values.filterIsInstance<DownloadState.Done>().map { it.item }
    val shelves = home.libraries.filter { it.kind == MediaKind.Movies || it.kind == MediaKind.Tv || it.kind == MediaKind.Music }
    val featured = home.libraries.filter { it.kind == MediaKind.Movies || it.kind == MediaKind.Tv }.flatMap { it.items }
    val hero = featured.firstOrNull { it.art != null } ?: featured.firstOrNull()
    val resume = resumeFor(null, home.continueWatching)
    val spacing = Multiplex.spacing

    LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = bottomClearance()), verticalArrangement = Arrangement.spacedBy(spacing.gutter)) {
        if (hero != null) {
            item(key = "hero") { Hero(hero, viewModel, onPlay, onOpen) }
        } else {
            item(key = "top") { Spacer(Modifier.height(LocalChromePadding.current.calculateTopPadding())) }
        }
        // Secondary libraries sit with the hero, matching iOS and Web, never stranded by the nav bar.
        item(key = "kinds") {
            LazyRow(contentPadding = PaddingValues(horizontal = spacing.gutter), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                item(key = "live") { KindChip(MediaKind.LiveTv.label, Icons.Default.LiveTv, onLiveTv) }
                item(key = "photos") { KindChip(MediaKind.Photos.label, Icons.Default.PhotoLibrary, onPhotos) }
            }
        }
        if (resume.isNotEmpty()) {
            item(key = "continue") { ContinueWatchingShelf(resume, onResume = { viewModel.open(it); onPlay() }) }
        }
        if (offline.isNotEmpty()) {
            item(key = "downloads") {
                val width = posterWidth()
                MultiplexShelf("Downloaded", offline, key = { it.ratingKey }) { item ->
                    MultiplexTile(
                        item.grandparentTitle ?: item.title,
                        if (item.type == "episode") item.grandparentThumb ?: item.thumb else item.thumb,
                        if (item.type == "track") MultiplexTokens.Primitive.TileAlbum else MultiplexTokens.Primitive.TilePoster,
                        width,
                        onClick = { viewModel.open(item); if (item.type != "track") onPlay() },
                        subtitle = episodeNumber(item)?.let { "$it · ${item.title}" } ?: "Available offline",
                    )
                }
            }
        }
        items(shelves, key = { it.section.key }) { library -> LibraryShelf(library, onOpen) }
    }
}

@Composable
private fun KindChip(label: String, icon: ImageVector, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val interaction = remember { MutableInteractionSource() }
    AssistChip(
        onClick = onClick,
        label = { Text(label) },
        leadingIcon = { Icon(icon, null) },
        colors = AssistChipDefaults.assistChipColors(containerColor = palette.surface2, labelColor = palette.textPrimary, leadingIconContentColor = palette.textPrimary),
        interactionSource = interaction,
        modifier = Modifier.pressScale(interaction),
    )
}

@Composable
private fun Hero(item: MediaItem, viewModel: AppViewModel, onPlay: () -> Unit, onOpen: (MediaItem) -> Unit) {
    val play = remember { MutableInteractionSource() }
    val details = remember { MutableInteractionSource() }
    MultiplexHero(item.title, item.art ?: item.thumb, overline = heroMetadata(item), summary = item.summary) {
        Button(
            onClick = { if (item.isPlayable) { viewModel.open(item); onPlay() } else onOpen(item) },
            interactionSource = play,
            modifier = Modifier.pressScale(play),
        ) {
            Icon(Icons.Default.PlayArrow, null)
            Text(if (item.isPlayable) "Play" else "Open")
        }
        FilledTonalButton(onClick = { onOpen(item) }, interactionSource = details, modifier = Modifier.pressScale(details)) { Text("Details") }
    }
}

@Composable
private fun LibraryShelf(library: Library, onOpen: (MediaItem) -> Unit) {
    val aspect = aspectFor(library.kind)
    val width = posterWidth(aspect)
    MultiplexShelf(library.section.title, library.items, key = { it.ratingKey }) { item ->
        MultiplexTile(item.title, item.thumb, aspect, width, onClick = { onOpen(item) }, subtitle = item.year?.toString() ?: item.parentTitle)
    }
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
    val chrome = LocalChromePadding.current
    val bottom = bottomClearance()
    val resume = resumeFor(kind, continueWatching)

    if (ofKind.isEmpty() && resume.isEmpty()) {
        LoadinglessEmpty("No ${kind.label} libraries on this server.")
        return
    }

    if (kind == MediaKind.Photos) {
        val photos = ofKind.flatMap { it.items }
        LazyVerticalGrid(
            columns = GridCells.Adaptive(tileWidth),
            contentPadding = PaddingValues(start = Multiplex.spacing.gutter, end = Multiplex.spacing.gutter, top = chrome.calculateTopPadding(), bottom = bottom),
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
            if (hero != null) {
                item(key = "hero") { Hero(hero, viewModel, onPlay, onOpen) }
            } else {
                item(key = "top") { Spacer(Modifier.height(chrome.calculateTopPadding())) }
            }
            if (resume.isNotEmpty()) {
                item(key = "continue") {
                    ContinueWatchingShelf(resume, onResume = { item ->
                        viewModel.open(item)
                        onPlay()
                    })
                }
            }
            items(ofKind, key = { it.section.key }) { library -> LibraryShelf(library, onOpen) }
        }
    }
}

/** Continue Watching: 16:9 stills with resume bars; a tap resumes immediately. */
@Composable
private fun ContinueWatchingShelf(items: List<MediaItem>, onResume: (MediaItem) -> Unit) {
    // A still spans two poster columns so the next one still peeks in.
    val width = posterWidth() * 2
    MultiplexShelf("Continue Watching", items, key = { it.ratingKey }) { item ->
        MultiplexTile(
            title = item.grandparentTitle ?: item.title,
            imagePath = continueWatchingArt(item),
            aspect = MultiplexTokens.Primitive.TileStill,
            width = width,
            onClick = { onResume(item) },
            subtitle = episodeNumber(item)?.let { "$it · ${item.title}" } ?: item.year?.toString(),
            progress = item.progress,
        )
    }
}

/** PMS movie thumbs and series thumbs are posters. Only episodes have a still in thumb. */
fun continueWatchingArt(item: MediaItem): String? =
    if (item.type == "episode") item.thumb?.takeUnless { it == item.grandparentThumb } ?: item.art ?: item.grandparentArt
    else item.art

fun heroMetadata(item: MediaItem): String? {
    val parts = if (item.type == "episode") {
        val number = listOfNotNull(
            item.parentIndex?.let { "S${it.toString().padStart(2, '0')}" },
            item.index?.let { "E${it.toString().padStart(2, '0')}" },
        ).joinToString("").ifEmpty { null }
        listOfNotNull(item.grandparentTitle, number)
    } else {
        listOfNotNull(item.year?.toString(), item.duration?.takeIf { it >= 60_000 }?.let { "${it / 60_000} min" })
    }
    return parts.joinToString(" · ").ifEmpty { null }
}

/** `S1 · E3` for episodes; null for everything else. */
fun episodeNumber(item: MediaItem): String? {
    if (item.type != "episode") return null
    return listOfNotNull(item.parentIndex?.let { "S$it" }, item.index?.let { "E$it" }).joinToString(" · ").ifEmpty { null }
}

@Composable
private fun LoadinglessEmpty(message: String) {
    val chrome = LocalChromePadding.current
    Column(
        Modifier.fillMaxSize().padding(chrome).padding(Multiplex.spacing.gutter),
        verticalArrangement = Arrangement.Center,
    ) {
        Text(message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textSecondary)
    }
}
