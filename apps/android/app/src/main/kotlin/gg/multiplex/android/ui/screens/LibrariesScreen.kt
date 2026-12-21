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
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.layout.onPlaced
import androidx.compose.ui.layout.positionInParent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.SectionExtras
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.primitives.pressScale
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.PinnedSource
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Section as PlexSection
import gg.multiplex.tokens.MultiplexTokens
import kotlin.math.roundToInt
import kotlinx.coroutines.launch

/**
 * One tab of the Library destination: every non-empty Plex library section on its own (Movies,
 * Anime and TV Shows are three tabs), then Live TV and Downloads when the server can fill them.
 */
sealed interface LibraryTab {
    /** Stable across recompositions and process death, for `rememberSaveable`. */
    val id: String
    val label: String

    data class Section(val section: PlexSection, val kind: MediaKind) : LibraryTab {
        override val id: String get() = "section:${section.key}"
        override val label: String get() = section.title
    }

    data object LiveTv : LibraryTab {
        override val id = "live-tv"
        override val label = MediaKind.LiveTv.label
    }

    data object Downloads : LibraryTab {
        override val id = "downloads"
        override val label = "Downloads"
    }

    companion object {
        /**
         * The tabs a server can fill: its non-empty library sections, those pinned in Plex's synced
         * sidebar first in exact pin order, the rest in the order Plex lists them. Live TV needs a
         * tuner with channels, not just a section, and Downloads needs a finished download.
         */
        fun available(
            libraries: List<Library>,
            machineIdentifier: String,
            pins: List<PinnedSource>,
            hasLiveTv: Boolean,
            hasDownloads: Boolean,
        ): List<LibraryTab> {
            val sections = libraries.filter { it.items.isNotEmpty() && it.kind != MediaKind.LiveTv }
            val pinned = pinnedLibraries(sections, machineIdentifier, pins)
            val ordered = pinned + sections.filterNot { it in pinned }
            return ordered.map { Section(it.section, it.kind) } +
                listOfNotNull(LiveTv.takeIf { hasLiveTv }, Downloads.takeIf { hasDownloads })
        }

        fun available(home: Home, pins: List<PinnedSource>, hasDownloads: Boolean): List<LibraryTab> =
            available(home.libraries, home.server.machineIdentifier, pins, home.liveTv?.channels?.isNotEmpty() == true, hasDownloads)

        /** The [libraries] of server [machineIdentifier] that are pinned, in pin order. */
        fun pinnedLibraries(libraries: List<Library>, machineIdentifier: String, pins: List<PinnedSource>): List<Library> =
            pins.mapNotNull { pin ->
                val id = pin.identity
                if (id.machineIdentifier != machineIdentifier || id.providerIdentifier != PinnedSource.LIBRARY_PROVIDER) return@mapNotNull null
                libraries.firstOrNull { it.section.key == id.directoryID }
            }.distinct()
    }
}

/** The Pin or Unpin action for the open library section. */
data class LibraryPin(val title: String, val pinned: Boolean, val saving: Boolean, val onToggle: () -> Unit) {
    val label: String get() = label(pinned)

    companion object {
        fun label(pinned: Boolean): String = if (pinned) "Unpin" else "Pin"
    }
}

/** Whether the profile has finished downloads to browse offline. */
@Composable
fun hasDownloads(): Boolean = LocalDownloads.current.values.any { it is DownloadState.Done }

/** One Plex library per tab; the tab strip lives in the top chrome. */
@Composable
fun LibrariesScreen(
    tab: LibraryTab?,
    home: Home,
    viewModel: AppViewModel,
    onPlay: () -> Unit,
    onOpen: (MediaItem) -> Unit,
    onTune: (EpgAiring, Channel?) -> Unit,
) {
    val pins by viewModel.pinnedLibraries.collectAsStateWithLifecycle()
    when (tab) {
        is LibraryTab.Section -> key(tab.id) {
            val library = home.libraries.firstOrNull { it.section.key == tab.section.key }
            val source = PinnedSource.of(home.server, tab.section)
            val pin = LibraryPin(
                tab.section.title,
                pinned = pins.isPinned(source.identity),
                saving = pins.isSaving(source.identity),
                onToggle = { viewModel.togglePinnedLibrary(tab.section) },
            )
            var extras by remember { mutableStateOf(SectionExtras.Empty) }
            LaunchedEffect(home.scope) { extras = viewModel.sectionExtras(tab.section) }
            val playlists by viewModel.playlists.collectAsStateWithLifecycle()
            LibraryScreen(
                tab.kind,
                listOfNotNull(library),
                home.continueWatching,
                viewModel,
                onPlay = onPlay,
                onOpen = onOpen,
                pin = pin,
                extras = extras,
                playlists = sectionPlaylists(tab.kind, playlists),
            )
        }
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
    val bounds = remember { mutableStateMapOf<String, Pair<Float, Float>>() }
    val x = remember { Animatable(0f) }
    val width = remember { Animatable(0f) }
    val spec = Multiplex.liftSpec<Float>()
    val target = selected?.let { bounds[it.id] }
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
                        key(tab.id) {
                            LibraryTabLabel(
                                tab,
                                tab.id == selected?.id,
                                onClick = { onSelect(tab) },
                                modifier = Modifier.onPlaced { bounds[tab.id] = it.positionInParent().x to it.size.width.toFloat() },
                            )
                        }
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
