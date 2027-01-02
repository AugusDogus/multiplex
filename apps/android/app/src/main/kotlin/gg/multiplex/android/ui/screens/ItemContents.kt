package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material3.FilledIconButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ItemDetails
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.ShelvesSkeleton
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.SkeletonLine
import gg.multiplex.android.ui.primitives.SkeletonStack
import gg.multiplex.android.ui.primitives.SkeletonText
import gg.multiplex.android.ui.primitives.TileSkeleton
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.primitives.TileProgress
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.Cast
import gg.multiplex.core.media.InfoRow
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Tag
import gg.multiplex.tokens.MultiplexTokens

@Composable
private fun Titled(title: String?, content: @Composable () -> Unit) {
    Column(verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half)) {
        if (title != null) ContentsHeading(title)
        content()
    }
}

@Composable
private fun ContentsHeading(title: String) {
    Text(title, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, modifier = Modifier.padding(horizontal = Multiplex.spacing.gutter).semantics { heading() })
}

/** The summary, on phones. */
@Composable
internal fun About(summary: String) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    Column(
        Modifier.fillMaxWidth().clip(Multiplex.sheetShape).background(palette.surface1).border(1.dp, palette.surface3, Multiplex.sheetShape).padding(spacing.gutter),
        verticalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        Text("About", style = MaterialTheme.typography.titleMedium, color = palette.textPrimary, modifier = Modifier.semantics { heading() })
        Text(summary, style = MaterialTheme.typography.bodyLarge, color = palette.textPrimary)
    }
}

/** Video, Audio and Subtitles: stacked on phones, side by side on wide screens. */
@Composable
internal fun TechnicalStrip(rows: List<InfoRow>) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val card = Modifier.padding(horizontal = spacing.gutter).fillMaxWidth().clip(Multiplex.sheetShape).background(palette.surface1).border(1.dp, palette.surface3, Multiplex.sheetShape).padding(spacing.gutter)

    @Composable
    fun Cell(label: String, value: String, modifier: Modifier = Modifier) = Column(modifier) {
        Text(label, style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary)
        Text(value, style = MaterialTheme.typography.titleSmall, color = palette.textPrimary)
    }
    if (Multiplex.viewport.isExpanded) {
        Row(card, horizontalArrangement = Arrangement.spacedBy(spacing.gutter)) { rows.forEach { Cell(it.label, it.value, Modifier.weight(1f)) } }
    } else {
        Column(card, verticalArrangement = Arrangement.spacedBy(spacing.half)) { rows.forEach { Cell(it.label, it.value) } }
    }
}

internal val HOLDS_ITEMS = setOf("show", "season", "artist", "album", "collection", "playlist", "photoalbum")

/** What is inside the item: seasons, episodes, albums, tracks, or a collection's or playlist's titles. With [waits] its server has to be back for them. */
internal fun LazyListScope.itemContents(details: ItemDetails, viewModel: AppViewModel, waits: Boolean, drag: RowDrag, gap: Dp) {
    val item = details.item
    val children = details.children
    if (item.type !in HOLDS_ITEMS) return
    if (children == null) {
        if (details.error == null || waits) item(key = "loading") { ContentsSkeleton(item) }
        return
    }
    if (children.isEmpty()) return item(key = "empty") { Gutters { InlineMessage("Nothing in ${item.title} yet.") } }
    val seasons = children.filter { it.type == "season" }
    val episodes = children.filter { it.type == "episode" }
    when {
        isFilmList(details) -> filmRows(details, viewModel, drag, gap)
        item.type == "playlist" -> rows(null, children, viewModel, numbered = false, showArt = true)
        item.type == "album" -> rows(listSummary(children), children, viewModel, numbered = true, showArt = false)
        seasons.isNotEmpty() -> item(key = "seasons") { Seasons(seasons) }
        episodes.isNotEmpty() -> episodes(episodes, viewModel)
        // How many titles a collection has stands under its own.
        else -> posters(MediaFormat.count(children).takeIf { item.type != "collection" }, children, viewModel)
    }
}

/** What [item] holds, in the shapes it will have, down past the bottom of the window. */
@Composable
private fun ContentsSkeleton(item: MediaItem) {
    val spacing = Multiplex.spacing
    val label = "Loading ${item.title}"
    if (item.type == "show") ShelvesSkeleton(label) else Column(verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        // A collection and a playlist say how much they hold at the top of the page.
        if (item.type != "collection" && item.type != "playlist") SkeletonLine(MaterialTheme.typography.titleLarge, Modifier.padding(horizontal = spacing.gutter).width(posterWidth()))
        ContentsRows(item, label)
    }
}

@Composable
private fun ContentsRows(item: MediaItem, label: String) {
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    when (item.type) {
        "season" -> {
            val still = Multiplex.viewport.width * STILL_FRACTION
            SkeletonStack(label, still / MultiplexTokens.Primitive.TileStill.ratio, Modifier.padding(horizontal = spacing.gutter), spacing.half + spacing.quarter) {
                Row(horizontalArrangement = Arrangement.spacedBy(spacing.half), verticalAlignment = Alignment.CenterVertically) {
                    Skeleton(Modifier.width(still).aspectRatio(MultiplexTokens.Primitive.TileStill.ratio))
                    SkeletonText(type.bodyLarge, type.bodySmall)
                }
            }
        }
        "album", "playlist" -> SkeletonStack(label, MenuTarget, Modifier.padding(horizontal = spacing.gutter), spacing.half) {
            Row(Modifier.heightIn(min = MenuTarget), Arrangement.spacedBy(spacing.half), Alignment.CenterVertically) {
                if (item.type == "playlist") Skeleton(Modifier.width(RowArt).aspectRatio(MultiplexTokens.Primitive.TilePoster.ratio))
                SkeletonText(type.bodyLarge, type.bodySmall.takeIf { item.type == "playlist" })
            }
        }
        else -> {
            val width = gridTileWidth()
            SkeletonStack(label, width / MultiplexTokens.Primitive.TilePoster.ratio, Modifier.padding(horizontal = spacing.gutter), spacing.gutter) {
                Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) { repeat(contentColumns(width)) { TileSkeleton(width, aspectForType(if (item.type == "artist") "album" else "movie")) } }
            }
        }
    }
}

@Composable
private fun Seasons(seasons: List<MediaItem>) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val spacing = Multiplex.spacing
    val width = posterWidth()
    Column(verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        ContentsHeading("Seasons")
        LazyRow(contentPadding = PaddingValues(horizontal = spacing.gutter, vertical = spacing.quarter), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
            items(seasons, key = { it.ratingKey }) { season ->
                val leaves = season.leafCount?.takeIf { it > 0 }
                MultiplexTile(
                    season.title,
                    MediaFacts.poster(season),
                    MultiplexTokens.Primitive.TilePoster,
                    width,
                    onClick = { nav.open(server, season) },
                    lines = listOfNotNull(leaves?.let(MediaFacts::episodeCount)),
                    progress = leaves?.let { (season.viewedLeafCount ?: 0).toFloat() / it }?.takeIf { it > 0f },
                )
            }
        }
    }
}

private fun LazyListScope.episodes(episodes: List<MediaItem>, viewModel: AppViewModel) {
    item(key = "episodes") {
        val spacing = Multiplex.spacing
        // Phones list them with the still on the side; wide screens set three stills in a row.
        val columns = if (Multiplex.viewport.isExpanded) 3 else 1
        Titled(MediaFacts.episodeCount(episodes.size)) {
            Column(Modifier.padding(horizontal = spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter)) {
                episodes.chunked(columns).forEach { row ->
                    Row(horizontalArrangement = Arrangement.spacedBy(spacing.gutter)) {
                        row.forEach { episode -> EpisodeCard(episode, viewModel, stacked = columns > 1, Modifier.weight(1f)) }
                        repeat(columns - row.size) { Box(Modifier.weight(1f)) }
                    }
                }
            }
        }
    }
}

private const val STILL_FRACTION = 0.36f
private val PlayDisc = 44.dp

@Composable
private fun EpisodeCard(episode: MediaItem, viewModel: AppViewModel, stacked: Boolean, modifier: Modifier) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val spacing = Multiplex.spacing
    var menu by remember(episode.ratingKey) { mutableStateOf(false) }
    val still = Multiplex.viewport.width * STILL_FRACTION
    Box(modifier) {
        val open = Modifier.clip(Multiplex.tileShape).combinedClickable(onLongClickLabel = MORE_ACTIONS, onLongClick = { menu = true }, onClickLabel = "Open details") { nav.open(server, episode) }
        if (stacked) {
            Column(open, verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                Still(episode, still, Modifier.fillMaxWidth()) { nav.play(server, episode) }
                EpisodeText(episode)
            }
        } else {
            Row(open, horizontalArrangement = Arrangement.spacedBy(spacing.half), verticalAlignment = Alignment.CenterVertically) {
                Still(episode, still, Modifier.width(still)) { nav.play(server, episode) }
                EpisodeText(episode, Modifier.weight(1f))
            }
        }
        ItemMenu(episode, viewModel, menu, onDismiss = { menu = false })
    }
}

@Composable
private fun Still(episode: MediaItem, width: Dp, modifier: Modifier, onPlay: () -> Unit) {
    val aspect = MultiplexTokens.Primitive.TileStill
    val scrim = Multiplex.darkPalette
    val url = episode.thumb?.let { path -> with(LocalDensity.current) { LocalImages.current.url(path, width.toPx(), (width / aspect.ratio).toPx()) } }
    Box(modifier.aspectRatio(aspect.ratio).clip(Multiplex.tileShape).background(Multiplex.palette.surface3)) {
        MultiplexArtwork(url, aspect, contentDescription = null, modifier = Modifier.matchParentSize())
        episode.progress?.takeIf { it > 0f && !episode.isWatched }?.let { TileProgress(it, Modifier.align(Alignment.BottomCenter)) }
        if (episode.isWatched) {
            Box(Modifier.align(Alignment.TopEnd).padding(Multiplex.spacing.quarter).background(scrim.canvas.copy(alpha = 0.6f), Multiplex.tileShape).padding(2.dp)) {
                Icon(Icons.Default.Check, "Watched", Modifier.size(16.dp), tint = scrim.textPrimary)
            }
        }
        if (episode.isPlayable) {
            FilledIconButton(onClick = onPlay, modifier = Modifier.align(Alignment.Center).size(PlayDisc)) { Icon(Icons.Default.PlayArrow, "Play ${episode.title}") }
        }
    }
}

@Composable
private fun EpisodeText(episode: MediaItem, modifier: Modifier = Modifier) {
    val palette = Multiplex.palette
    val type = MaterialTheme.typography
    Column(modifier, verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter / 2)) {
        Text(episode.title, style = type.labelLarge, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
        Text(MediaFacts.episodeLine(episode), style = type.bodySmall, color = palette.textSecondary)
        episode.summary?.takeIf(String::isNotBlank)?.let { Text(it, style = type.bodySmall, color = palette.textSecondary, maxLines = 2, overflow = TextOverflow.Ellipsis) }
    }
}

/** Albums, a collection's titles or an album of photos: two across on phones, more on wide screens. */
private fun LazyListScope.posters(title: String?, children: List<MediaItem>, viewModel: AppViewModel) {
    item(key = "posters") {
        val nav = LocalNavigator.current
        val server = LocalServer.current
        val spacing = Multiplex.spacing
        val width = gridTileWidth()
        val columns = contentColumns(width)
        Titled(title) {
            Column(Modifier.padding(horizontal = spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.gutter)) {
                children.chunked(columns).forEach { row ->
                    Row(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                        row.forEach { child -> ItemTile(child, viewModel, width = width, onClick = { nav.open(server, child, children) }) }
                    }
                }
            }
        }
    }
}

/** The page's share of a wide screen, beside the rail and inside the gutters. */
private const val WIDE_CONTENT_FRACTION = 0.88f

/** How many tiles of [width] a page has next to each other. */
@Composable
private fun contentColumns(width: Dp): Int {
    val viewport = Multiplex.viewport
    val room = if (viewport.isExpanded) viewport.width * WIDE_CONTENT_FRACTION else viewport.width - Multiplex.spacing.gutter
    return (room / (width + Multiplex.spacing.half)).toInt().coerceAtLeast(2)
}

/** An album's tracks or a playlist's titles, in order. A tap plays from there on. */
private fun LazyListScope.rows(title: String?, children: List<MediaItem>, viewModel: AppViewModel, numbered: Boolean, showArt: Boolean) {
    item(key = "contents") {
        Titled(title) {
            Column(Modifier.padding(horizontal = Multiplex.spacing.half)) {
                children.forEachIndexed { index, child -> ItemRow(child, children, viewModel, if (numbered) child.index ?: (index + 1) else null, showArt) }
            }
        }
    }
}

private val RowArt = 40.dp

/** A row's length: to the second for a song, as in every music app, and in minutes for a film or an episode. */
internal fun lengthOf(item: MediaItem): String? = item.duration?.takeIf { it > 0 }?.let { if (item.type == "track") formatClock(it) else MediaFormat.duration(it) }

@Composable
private fun ItemRow(item: MediaItem, siblings: List<MediaItem>, viewModel: AppViewModel, number: Int?, showArt: Boolean) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    var menu by remember(item.ratingKey) { mutableStateOf(false) }
    Row(
        Modifier.fillMaxWidth().clip(Multiplex.tileShape)
            .combinedClickable(onLongClickLabel = MORE_ACTIONS, onLongClick = { menu = true }) { nav.open(server, item, siblings) }
            .padding(start = spacing.half, top = spacing.quarter, bottom = spacing.quarter),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(spacing.half),
    ) {
        if (number != null) Text(number.toString(), style = type.bodyMedium, color = palette.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.width(spacing.gutter + spacing.quarter))
        if (showArt) Poster(item, RowArt)
        Column(Modifier.weight(1f)) {
            Text(MediaFacts.title(item), style = type.bodyLarge, color = palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            // On an album every song would only repeat the name at the top of the page.
            MediaFacts.cardLines(item).takeIf { it.isNotEmpty() && number == null }?.let { Text(it.joinToString(" · "), style = type.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
        }
        lengthOf(item)?.let { Text(it, style = type.bodySmall, color = palette.textSecondary) }
        Box {
            IconButton(onClick = { menu = true }) { Icon(Icons.Default.MoreVert, "More actions for ${item.title}", tint = palette.textSecondary) }
            ItemMenu(item, viewModel, menu, onDismiss = { menu = false }, siblings = siblings)
        }
    }
}

private const val MAX_CAST = 18
private const val CAST_FRACTION = 0.32f
private val CastPhoto = 80.dp

/** Faces, or initials for people without a photo, with who they play. Each leads to what else they are in. */
@Composable
internal fun CastRow(roles: List<Tag>) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val width = if (Multiplex.viewport.isExpanded) CastPhoto + spacing.gutter * 2 else Multiplex.viewport.width * CAST_FRACTION
    Column(verticalArrangement = Arrangement.spacedBy(spacing.half)) {
        ContentsHeading("Cast & Crew")
        LazyRow(contentPadding = PaddingValues(horizontal = spacing.half)) {
            items(roles.take(MAX_CAST)) { role ->
                val open = Cast.idOf(role)?.let { id -> Modifier.clip(Multiplex.tileShape).clickable(onClickLabel = "Open") { nav.push(Page.Person(server, id, role.tag, role.thumb)) } }
                Column(Modifier.width(width).then(open ?: Modifier).padding(horizontal = spacing.quarter), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(spacing.quarter)) {
                    Avatar(role.tag, personPhoto(role.thumb, CastPhoto), CastPhoto)
                    Box(Modifier.height(spacing.quarter))
                    Text(role.tag, style = MaterialTheme.typography.labelLarge, color = palette.textPrimary, textAlign = TextAlign.Center, maxLines = 2, overflow = TextOverflow.Ellipsis)
                    role.role?.takeIf(String::isNotBlank)?.let { Text(it, style = MaterialTheme.typography.bodySmall, color = palette.textSecondary, textAlign = TextAlign.Center, maxLines = 3, overflow = TextOverflow.Ellipsis) }
                }
            }
        }
    }
}
