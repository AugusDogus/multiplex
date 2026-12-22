package gg.multiplex.android.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.ExperimentalMaterial3ExpressiveApi
import androidx.compose.material3.FilledTonalIconButton
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.LoadingIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import coil3.compose.AsyncImage
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.RoomRequest
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.isWithin
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.pressScale
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexHero
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.android.withWatched
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.launch

/** What a show's children turned out to be: seasons to pick from, or (skip-seasons shows) episodes directly. */
private sealed interface ShowLayout {
    data object Loading : ShowLayout
    data class Seasons(val seasons: List<MediaItem>) : ShowLayout
    data class Flat(val episodes: List<MediaItem>) : ShowLayout
}

/**
 * Full-screen TV show: backdrop hero, season pills, and a vertical episode list with stills,
 * duration, resume progress, watched state, Play and Watch Together. Lists reload whenever watch
 * state changes on the server (playback stops, scrobbles, manual toggles).
 */
@OptIn(ExperimentalMaterial3ExpressiveApi::class)
@Composable
fun ShowScreen(show: MediaItem, viewModel: AppViewModel, onBack: () -> Unit, onPlay: () -> Unit) {
    BackHandler(onBack = onBack)
    val version by viewModel.progressVersion.collectAsStateWithLifecycle()
    val downloads = LocalDownloads.current
    var layout by remember(show.ratingKey) { mutableStateOf<ShowLayout>(ShowLayout.Loading) }
    var selected by rememberSaveable(show.ratingKey) { mutableStateOf<String?>(null) }
    var episodes by remember(show.ratingKey) { mutableStateOf<List<MediaItem>?>(null) }
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing

    LaunchedEffect(show.ratingKey, version) {
        val children = viewModel.children(show)
        val seasons = children.filter { it.type == "season" }
        layout = if (seasons.isEmpty()) ShowLayout.Flat(children.filter { it.type == "episode" }) else ShowLayout.Seasons(seasons)
        if (selected == null) selected = (seasons.firstOrNull { !it.isWatched } ?: seasons.firstOrNull())?.ratingKey
    }
    val current = layout
    LaunchedEffect(current, selected, version) {
        episodes = when (current) {
            ShowLayout.Loading -> null
            is ShowLayout.Flat -> current.episodes
            is ShowLayout.Seasons -> current.seasons.firstOrNull { it.ratingKey == selected }?.let { viewModel.children(it) }
        }
    }
    val list = episodes
    // The loaded seasons or episodes are newer than the show this screen was opened with.
    val showActions = when (current) {
        is ShowLayout.Seasons -> WatchedActions.ofAll(current.seasons)
        is ShowLayout.Flat -> if (current.episodes.isEmpty()) WatchedActions.of(show) else WatchedActions.ofAll(current.episodes)
        ShowLayout.Loading -> WatchedActions.of(show)
    }
    // Shows an accepted mark at once; the reload it triggers then brings the server's own counts.
    val setWatched: suspend (MediaItem, Boolean) -> Unit = { marked, watched ->
        if (viewModel.setWatched(marked, watched)) {
            val update = { items: List<MediaItem> -> items.map { if (it.isWithin(marked.ratingKey)) it.withWatched(watched) else it } }
            layout = when (val shown = layout) {
                ShowLayout.Loading -> shown
                is ShowLayout.Seasons -> ShowLayout.Seasons(update(shown.seasons))
                is ShowLayout.Flat -> ShowLayout.Flat(update(shown.episodes))
            }
            episodes = episodes?.let(update)
        }
    }
    val roomRequest by viewModel.roomRequest.collectAsStateWithLifecycle()
    // Resume the episode in progress, else the first unwatched one, else start from the top.
    val upNext = list?.firstOrNull { timeLeft(it) != null && !it.isWatched } ?: list?.firstOrNull { !it.isWatched } ?: list?.firstOrNull()
    val play: (MediaItem) -> Unit = { episode ->
        viewModel.open(episode, list ?: listOf(episode))
        onPlay()
    }

    Box(Modifier.fillMaxSize().background(palette.canvas)) {
        LazyColumn(
            Modifier.fillMaxSize(),
            contentPadding = PaddingValues(bottom = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding() + spacing.gutter),
            verticalArrangement = Arrangement.spacedBy(spacing.half),
        ) {
            item(key = "hero") {
                MultiplexHero(show.title, show.art ?: show.thumb, overline = heroMetadata(show), summary = show.summary) {
                    upNext?.let { episode ->
                        val press = remember { MutableInteractionSource() }
                        Button(onClick = { play(episode) }, interactionSource = press, modifier = Modifier.pressScale(press)) {
                            ButtonLabel(listOfNotNull(if (timeLeft(episode) != null) "Resume" else "Play", episodeNumber(episode)).joinToString(" "), Icons.Default.PlayArrow)
                        }
                    }
                    HeroWatchlistButton(show, viewModel)
                }
            }
            item(key = "show-watched") {
                FlowRow(
                    Modifier.fillMaxWidth().padding(horizontal = spacing.gutter),
                    horizontalArrangement = Arrangement.spacedBy(spacing.half),
                    verticalArrangement = Arrangement.spacedBy(spacing.half),
                ) {
                    WatchedActionButtons(show.ratingKey, showActions) { setWatched(show, it) }
                }
            }
            if (current is ShowLayout.Seasons) {
                item(key = "seasons") {
                    LazyRow(contentPadding = PaddingValues(horizontal = spacing.gutter), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                        items(current.seasons, key = { it.ratingKey }) { season ->
                            FilterChip(
                                selected = season.ratingKey == selected,
                                onClick = { selected = season.ratingKey },
                                label = { Text(season.title) },
                                leadingIcon = if (season.isWatched) {
                                    { Icon(Icons.Default.CheckCircle, "Watched", Modifier.height(FilterChipDefaults.IconSize)) }
                                } else {
                                    null
                                },
                                colors = FilterChipDefaults.filterChipColors(
                                    containerColor = palette.surface2,
                                    labelColor = palette.textSecondary,
                                    selectedContainerColor = palette.accent,
                                    selectedLabelColor = palette.onAccent,
                                    selectedLeadingIconColor = palette.onAccent,
                                ),
                            )
                        }
                    }
                }
            }
            when {
                list == null -> item(key = "loading") {
                    Box(Modifier.fillMaxWidth().padding(spacing.gutter), contentAlignment = Alignment.Center) { LoadingIndicator() }
                }
                list.isEmpty() -> item(key = "empty") {
                    Text("No episodes in this season.", style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, modifier = Modifier.padding(horizontal = spacing.gutter))
                }
                else -> items(list, key = { it.ratingKey }) { episode ->
                    EpisodeRow(
                        episode = episode,
                        download = downloads[episode.ratingKey],
                        onPlay = { play(episode) },
                        startingRoom = roomRequest == RoomRequest.Starting(episode.ratingKey),
                        onWatchTogether = { viewModel.startWatchTogether(episode) },
                        onSetWatched = { watched -> setWatched(episode, watched) },
                        onDownload = { viewModel.download(episode) },
                        onDeleteDownload = { viewModel.deleteDownload(episode) },
                    )
                }
            }
        }
        FilledTonalIconButton(onClick = onBack, modifier = Modifier.statusBarsPadding().padding(spacing.half)) {
            Icon(Icons.AutoMirrored.Filled.ArrowBack, "Back")
        }
    }
}

@Composable
private fun EpisodeRow(
    episode: MediaItem,
    download: DownloadState?,
    onPlay: () -> Unit,
    startingRoom: Boolean,
    onWatchTogether: () -> Unit,
    onSetWatched: suspend (Boolean) -> Unit,
    onDownload: () -> Unit,
    onDeleteDownload: () -> Unit,
) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val scope = rememberCoroutineScope()
    var saving by remember(episode.ratingKey) { mutableStateOf(false) }
    var menu by remember(episode.ratingKey) { mutableStateOf(false) }
    val width = posterWidth()
    val aspect = MultiplexTokens.Primitive.TileStill
    val height = width / aspect.ratio
    val url = episode.thumb?.let { path -> with(LocalDensity.current) { LocalImages.current.url(path, width.toPx(), height.toPx()) } }
    val watched = episode.isWatched

    Row(
        Modifier.fillMaxWidth().combinedClickable(onLongClickLabel = MORE_ACTIONS, onLongClick = { menu = true }, onClick = onPlay).padding(horizontal = spacing.gutter, vertical = spacing.quarter),
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Box(Modifier.width(width).aspectRatio(aspect.ratio).clip(Multiplex.tileShape).background(palette.surface3)) {
            if (url != null) AsyncImage(model = url, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize())
            episode.progress?.takeIf { !watched && it > 0f }?.let { progress ->
                LinearProgressIndicator(
                    progress = { progress },
                    color = palette.accent,
                    trackColor = palette.surface4,
                    modifier = Modifier.align(Alignment.BottomCenter).fillMaxWidth().height(MultiplexTokens.Primitive.TransportScrubberHeightPx.dp),
                )
            }
        }
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
            Text(
                listOfNotNull(episode.index?.let { "$it." }, episode.title).joinToString(" "),
                style = MaterialTheme.typography.titleMedium,
                color = palette.textPrimary,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
            Text(
                listOfNotNull(
                    episode.duration?.takeIf { it > 0 }?.let(MediaFormat::duration),
                    if (watched) "Watched" else timeLeft(episode),
                ).joinToString(" · "),
                style = MaterialTheme.typography.labelMedium,
                color = palette.textSecondary,
            )
            episode.summary?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = palette.textTertiary, maxLines = 2, overflow = TextOverflow.Ellipsis) }
            Row(verticalAlignment = Alignment.CenterVertically) {
                FilledTonalIconButton(onClick = onPlay) { Icon(Icons.Default.PlayArrow, "Play ${episode.title}") }
                IconButton(onClick = onWatchTogether) {
                    if (startingRoom) BusySpinner(Modifier.size(ButtonDefaults.IconSize)) else Icon(Icons.Default.Groups, "Watch ${episode.title} together", tint = palette.textPrimary)
                }
                DownloadAction(download, episode.title, onDownload = onDownload, onDelete = onDeleteDownload)
                // Named actions in a menu: two more bare glyphs would overflow narrow phones and guess at their meaning.
                Box {
                    IconButton(onClick = { menu = true }, enabled = !saving) {
                        if (saving) BusySpinner(Modifier.size(ButtonDefaults.IconSize)) else Icon(Icons.Default.MoreVert, "More actions for ${episode.title}", tint = palette.textPrimary)
                    }
                    WatchedMenu(menu, WatchedActions.of(episode), onDismiss = { menu = false }, onSetWatched = { mark ->
                        saving = true
                        scope.launch {
                            onSetWatched(mark)
                            saving = false
                        }
                    })
                }
            }
        }
    }
}
