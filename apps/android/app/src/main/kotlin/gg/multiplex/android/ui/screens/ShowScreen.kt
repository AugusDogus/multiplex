package gg.multiplex.android.ui.screens

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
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
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.RadioButtonUnchecked
import androidx.compose.material3.Button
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
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.primitives.pressScale
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexHero
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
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
    // Resume the episode in progress, else the first unwatched one, else start from the top.
    val upNext = list?.firstOrNull { it.progress != null && !it.isWatched } ?: list?.firstOrNull { !it.isWatched } ?: list?.firstOrNull()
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
                            Icon(Icons.Default.PlayArrow, null)
                            Text(listOfNotNull(if (episode.progress != null) "Resume" else "Play", episodeNumber(episode)).joinToString(" "))
                        }
                    }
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
                        onWatchTogether = { viewModel.startWatchTogether(episode) },
                        onToggleWatched = { watched -> viewModel.setWatched(episode, watched) },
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
    onWatchTogether: () -> Unit,
    onToggleWatched: suspend (Boolean) -> Boolean,
    onDownload: () -> Unit,
    onDeleteDownload: () -> Unit,
) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val scope = rememberCoroutineScope()
    var pending by remember(episode.ratingKey) { mutableStateOf(false) }
    val width = posterWidth()
    val aspect = MultiplexTokens.Primitive.TileStill
    val height = width / aspect.ratio
    val url = episode.thumb?.let { path -> with(LocalDensity.current) { LocalImages.current.url(path, width.toPx(), height.toPx()) } }
    val watched = episode.isWatched

    Row(
        Modifier.fillMaxWidth().clickable(onClick = onPlay).padding(horizontal = spacing.gutter, vertical = spacing.quarter),
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Box(Modifier.width(width).aspectRatio(aspect.ratio).clip(Multiplex.tileShape).background(palette.surface3)) {
            if (url != null) AsyncImage(model = url, contentDescription = null, contentScale = ContentScale.Crop, modifier = Modifier.matchParentSize())
            episode.progress?.takeIf { !watched }?.let { progress ->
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
            val remaining = episode.duration?.let { total -> episode.viewOffset?.let { total - it } }
            Text(
                listOfNotNull(
                    episode.duration?.let(::formatClock),
                    when {
                        watched -> "Watched"
                        remaining != null -> "${formatClock(remaining)} left"
                        else -> null
                    },
                ).joinToString(" · "),
                style = MaterialTheme.typography.labelMedium,
                color = palette.textSecondary,
            )
            episode.summary?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = palette.textTertiary, maxLines = 2, overflow = TextOverflow.Ellipsis) }
            Row(verticalAlignment = Alignment.CenterVertically) {
                FilledTonalIconButton(onClick = onPlay) { Icon(Icons.Default.PlayArrow, "Play ${episode.title}") }
                IconButton(onClick = onWatchTogether) { Icon(Icons.Default.Groups, "Watch ${episode.title} together", tint = palette.textPrimary) }
                IconButton(
                    enabled = !pending,
                    onClick = {
                        pending = true
                        scope.launch {
                            onToggleWatched(!watched)
                            pending = false
                        }
                    },
                ) {
                    Icon(
                        if (watched) Icons.Default.CheckCircle else Icons.Default.RadioButtonUnchecked,
                        if (watched) "Mark unwatched" else "Mark watched",
                        tint = if (watched) palette.textPrimary else palette.textTertiary,
                    )
                }
                DownloadAction(download, episode.title, onDownload = onDownload, onDelete = onDeleteDownload)
            }
        }
    }
}
