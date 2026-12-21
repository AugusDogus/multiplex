package gg.multiplex.android.ui.screens

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.layout.onPlaced
import androidx.compose.ui.layout.positionInParent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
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
import kotlin.math.roundToInt
import kotlinx.coroutines.launch

/** Sections of the Library tab, in the order Plex lists them. */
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
         * The tabs a server can fill, from the [kinds] of its non-empty libraries; every library of a
         * kind (Movies, Anime, ...) shares that kind's tab. Live TV needs a tuner with channels, not
         * just a section, and Downloads needs a finished download.
         */
        fun available(kinds: Set<MediaKind>, hasLiveTv: Boolean, hasDownloads: Boolean): List<LibraryTab> = entries.filter { tab ->
            when (tab) {
                LiveTv -> hasLiveTv
                Downloads -> hasDownloads
                Movies, Tv, Music, Photos -> kinds.any { of(it) == tab }
            }
        }

        fun available(home: Home, hasDownloads: Boolean): List<LibraryTab> =
            available(home.libraries.filter { it.items.isNotEmpty() }.map { it.kind }.toSet(), home.liveTv?.channels?.isNotEmpty() == true, hasDownloads)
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

/** Gap between library tab labels. */
private val TabGap = 20.dp

/** Thickness of the active tab's underline. */
private val IndicatorHeight = 2.dp

/** The divider under the tab strip, over textPrimary: visible, unlike the specular hairline. */
private val DividerHeight = 1.dp
private const val DIVIDER_ALPHA = 0.1f

/**
 * Text tabs with a sliding underline, as on iOS: the active label bright with a 2dp textPrimary
 * bar under it, the rest muted, over a 1dp divider. The strip scrolls when the labels overflow and
 * keeps the active tab centred in view.
 */
@Composable
fun LibraryTabs(tabs: List<LibraryTab>, selected: LibraryTab?, onSelect: (LibraryTab) -> Unit, modifier: Modifier = Modifier) {
    val spacing = Multiplex.spacing
    val palette = Multiplex.palette
    val scroll = rememberScrollState()
    // Each label's x and width in px, in the padded strip's coordinates.
    val bounds = remember { mutableStateMapOf<LibraryTab, Pair<Float, Float>>() }
    val x = remember { Animatable(0f) }
    val width = remember { Animatable(0f) }
    val spec = Multiplex.liftSpec<Float>()
    val target = selected?.let { bounds[it] }
    val gutterPx = with(LocalDensity.current) { spacing.gutter.toPx() }
    LaunchedEffect(target) {
        val (tx, tw) = target ?: return@LaunchedEffect
        if (width.value == 0f) {
            // First placement: no slide in from the start edge.
            x.snapTo(tx)
            width.snapTo(tw)
        } else {
            launch { x.animateTo(tx, spec) }
            launch { width.animateTo(tw, spec) }
        }
        scroll.animateScrollTo((gutterPx + tx + tw / 2 - scroll.viewportSize / 2f).roundToInt().coerceAtLeast(0))
    }
    val indicator = palette.textPrimary
    Column(modifier.fillMaxWidth()) {
        Box(Modifier.fillMaxWidth().horizontalScroll(scroll)) {
            Box(
                Modifier
                    .padding(horizontal = spacing.gutter)
                    .drawBehind {
                        val h = IndicatorHeight.toPx()
                        if (width.value > 0f) drawRect(indicator, topLeft = Offset(x.value, size.height - h), size = Size(width.value, h))
                    },
            ) {
                Row(Modifier.selectableGroup(), horizontalArrangement = Arrangement.spacedBy(TabGap)) {
                    tabs.forEach { tab ->
                        LibraryTabLabel(
                            tab,
                            tab == selected,
                            onClick = { onSelect(tab) },
                            modifier = Modifier.onPlaced { bounds[tab] = it.positionInParent().x to it.size.width.toFloat() },
                        )
                    }
                }
            }
        }
        Box(Modifier.fillMaxWidth().height(DividerHeight).background(palette.textPrimary.copy(alpha = DIVIDER_ALPHA)))
    }
}

@Composable
private fun LibraryTabLabel(tab: LibraryTab, selected: Boolean, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val interaction = remember { MutableInteractionSource() }
    val content by animateColorAsState(if (selected) palette.textPrimary else palette.textSecondary, Multiplex.liftSpec(), label = "tabText")
    Text(
        tab.label,
        style = MaterialTheme.typography.bodyLarge,
        color = content,
        maxLines = 1,
        modifier = modifier
            .pressScale(interaction)
            .selectable(selected = selected, interactionSource = interaction, indication = null, role = Role.Tab, onClick = onClick)
            .padding(vertical = spacing.half + spacing.quarter),
    )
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
