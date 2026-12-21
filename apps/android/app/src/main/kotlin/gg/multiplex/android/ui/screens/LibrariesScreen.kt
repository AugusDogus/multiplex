package gg.multiplex.android.ui.screens

import androidx.compose.animation.animateColorAsState
import androidx.compose.foundation.background
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.semantics.Role
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.primitives.pressScale
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.tokens.MultiplexTokens

/** Sections of the Libraries tab, in the order Plex lists them. */
enum class LibraryTab(val label: String) {
    Movies(MediaKind.Movies.label),
    Tv(MediaKind.Tv.label),
    Music(MediaKind.Music.label),
    LiveTv(MediaKind.LiveTv.label),
    Photos(MediaKind.Photos.label),
    Downloads("Downloads"),
    ;

    companion object {
        fun of(kind: MediaKind): LibraryTab = when (kind) {
            MediaKind.Movies -> Movies
            MediaKind.Tv -> Tv
            MediaKind.Music -> Music
            MediaKind.LiveTv -> LiveTv
            MediaKind.Photos -> Photos
        }

        /**
         * The tabs a server can fill, from its library [kinds]; every library of a kind (Movies,
         * Anime, ...) shares that kind's tab. Live TV needs a tuner with channels, not just a section.
         */
        fun available(kinds: Set<MediaKind>, hasLiveTv: Boolean, hasDownloads: Boolean): List<LibraryTab> = entries.filter { tab ->
            when (tab) {
                LiveTv -> hasLiveTv
                Downloads -> hasDownloads
                Movies, Tv, Music, Photos -> kinds.any { of(it) == tab }
            }
        }

        fun available(home: Home, hasDownloads: Boolean): List<LibraryTab> =
            available(home.libraries.map { it.kind }.toSet(), home.liveTv?.channels?.isNotEmpty() == true, hasDownloads)
    }
}

/** Whether the profile has finished downloads to browse offline. */
@Composable
fun hasDownloads(): Boolean = LocalDownloads.current.values.any { it is DownloadState.Done }

/** Every Plex library on the server, one tab per kind; the tab strip lives in the top chrome. */
@Composable
fun LibrariesScreen(
    tab: LibraryTab?,
    home: Home,
    viewModel: AppViewModel,
    onPlay: () -> Unit,
    onOpen: (MediaItem) -> Unit,
    onTune: (EpgAiring, Channel?) -> Unit,
) {
    val library: @Composable (MediaKind) -> Unit = { kind ->
        LibraryScreen(kind, home.libraries, home.continueWatching, viewModel, onPlay = onPlay, onOpen = onOpen)
    }
    when (tab) {
        LibraryTab.Movies -> library(MediaKind.Movies)
        LibraryTab.Tv -> library(MediaKind.Tv)
        LibraryTab.Music -> library(MediaKind.Music)
        LibraryTab.Photos -> library(MediaKind.Photos)
        LibraryTab.LiveTv -> LiveTvScreen(home.liveTv, onTune)
        LibraryTab.Downloads -> DownloadsGrid(viewModel, onPlay)
        null -> LoadinglessEmpty("No libraries on ${home.server.name} yet.")
    }
}

/** Quiet text tabs; the active one sits in the same soft pill as the active navigation item. */
@Composable
fun LibraryTabs(tabs: List<LibraryTab>, selected: LibraryTab?, onSelect: (LibraryTab) -> Unit, modifier: Modifier = Modifier) {
    val spacing = Multiplex.spacing
    LazyRow(
        modifier,
        contentPadding = PaddingValues(horizontal = spacing.gutter - spacing.half),
        horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
    ) {
        items(tabs, key = { it.name }) { tab -> LibraryTabPill(tab, tab == selected) { onSelect(tab) } }
    }
}

@Composable
private fun LibraryTabPill(tab: LibraryTab, selected: Boolean, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val interaction = remember { MutableInteractionSource() }
    val container by animateColorAsState(
        if (selected) palette.textPrimary.copy(alpha = Multiplex.SELECTION_ALPHA) else Color.Transparent,
        Multiplex.liftSpec(),
        label = "tab",
    )
    val content by animateColorAsState(if (selected) palette.textPrimary else palette.textSecondary, Multiplex.liftSpec(), label = "tabText")
    Box(
        Modifier
            .pressScale(interaction)
            .clip(CircleShape)
            .background(container)
            .selectable(selected = selected, interactionSource = interaction, indication = null, role = Role.Tab, onClick = onClick)
            .padding(horizontal = spacing.half + spacing.quarter, vertical = spacing.half),
    ) {
        Text(tab.label, style = MaterialTheme.typography.titleSmall, color = content, maxLines = 1)
    }
}

/** Finished downloads as a poster grid; they play from the local copy. */
@Composable
private fun DownloadsGrid(viewModel: AppViewModel, onPlay: () -> Unit) {
    val spacing = Multiplex.spacing
    val items = LocalDownloads.current.values.filterIsInstance<DownloadState.Done>().map { it.item }
    val width = posterWidth()
    LazyVerticalGrid(
        columns = GridCells.Adaptive(width),
        contentPadding = PaddingValues(
            start = spacing.gutter,
            end = spacing.gutter,
            top = LocalChromePadding.current.calculateTopPadding(),
            bottom = bottomClearance(),
        ),
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
        verticalArrangement = Arrangement.spacedBy(spacing.gutter),
        modifier = Modifier.fillMaxSize(),
    ) {
        items(items, key = { it.ratingKey }) { item ->
            MultiplexTile(
                item.grandparentTitle ?: item.title,
                if (item.type == "episode") item.grandparentThumb ?: item.thumb else item.thumb,
                if (item.type == "track") MultiplexTokens.Primitive.TileAlbum else MultiplexTokens.Primitive.TilePoster,
                width,
                onClick = { viewModel.open(item); if (item.type != "track") onPlay() },
                subtitle = episodeNumber(item) ?: item.year?.toString() ?: "Available offline",
            )
        }
    }
}
