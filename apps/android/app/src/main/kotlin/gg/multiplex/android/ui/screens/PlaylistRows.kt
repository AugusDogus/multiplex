package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.gestures.scrollBy
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.DragHandle
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.semantics.CustomAccessibilityAction
import androidx.compose.ui.semantics.customActions
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.zIndex
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ItemDetails
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.TileProgress
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Playlist
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens

/** The shape of the picture before [item] in a playlist of videos: a poster, or a still of an episode. Null for a song. */
internal fun rowAspect(item: MediaItem): MultiplexAspect? = when (item.type) {
    "movie" -> MultiplexTokens.Primitive.TilePoster
    "episode", "clip" -> MultiplexTokens.Primitive.TileStill
    else -> null
}

internal fun rowPicture(item: MediaItem): String? = if (item.type == "movie") MediaFacts.poster(item) else item.thumb ?: MediaFacts.backdrop(item)

/** The picture at [url] with how far [item] was watched along its bottom. */
@Composable
internal fun BoxScope.RowPicture(item: MediaItem, aspect: MultiplexAspect, url: String?) {
    Box(Modifier.matchParentSize().background(Multiplex.palette.surface3))
    MultiplexArtwork(url, aspect, contentDescription = null, modifier = Modifier.matchParentSize())
    item.progress?.takeIf { it > 0f }?.let { TileProgress(it, Modifier.align(Alignment.BottomCenter)) }
}

/** What stands under the title of [item] in a playlist: the show and number of an episode, the year of a film, who a song is by. */
internal fun rowLine(item: MediaItem): String? =
    (if (item.type == "episode") listOfNotNull(item.grandparentTitle, MediaFormat.episodeCode(item.parentIndex, item.index)) else MediaFacts.cardLines(item)).joinToString(" · ").takeIf(String::isNotBlank)

/** How long [item] is, and how much of it is left or that nothing is. */
private fun rowLength(item: MediaItem): String? =
    listOfNotNull(lengthOf(item), timeLeft(item) ?: "Watched".takeIf { item.isWatched }).joinToString(" · ").takeIf(String::isNotBlank)

/** The lines under the title of [item], the last of which ends in [extra]. */
internal fun linesWith(item: MediaItem, extra: String?): List<String> =
    MediaFacts.cardLines(item).let { it.dropLast(1) + (it.takeLast(1) + listOfNotNull(extra)).joinToString(" · ") }.filter(String::isNotEmpty)

/** Whether [details] is of a playlist of films or episodes, which is listed row by row. */
internal fun isFilmList(details: ItemDetails): Boolean = details.item.type == Playlist.TYPE && details.children.orEmpty().any { rowAspect(it) != null }

/** Whether the viewer can move and remove what is in [playlist]. One that fills itself does both by itself. */
internal fun canArrange(playlist: MediaItem): Boolean = playlist.type == Playlist.TYPE && playlist.smart == false

private fun rowKey(id: Long) = "entry/$id"

/** A row on its way to another place in the list that [state] scrolls. The server hears of it once it is let go. */
@Stable
internal class RowDrag(private val state: LazyListState) {
    var held by mutableStateOf<Long?>(null)
        private set

    /** The order on screen, from when a row is picked up until the page has the new one. */
    var order by mutableStateOf<List<MediaItem>?>(null)
        private set

    /** How far the row is from the place it has in [order] by now. */
    var offset by mutableFloatStateOf(0f)
        private set

    /** Where the last step put the row, until it is laid out there. */
    private var next: Int? = null

    fun start(id: Long, items: List<MediaItem>) {
        held = id
        order = items
        offset = 0f
        next = null
    }

    /** Follows the finger by [change], and changes places with the row it is over. */
    fun by(change: Float) {
        offset += change
        val id = held ?: return
        val rows = state.layoutInfo.visibleItemsInfo
        val row = rows.firstOrNull { it.key == rowKey(id) } ?: return
        if (next != null && row.index != next) return
        next = null
        val middle = (row.offset + offset + row.size / 2).toInt()
        val over = rows.firstOrNull { it.key != row.key && middle in it.offset..<it.offset + it.size } ?: return
        val items = order ?: return
        val from = items.indexOfFirst { it.playlistItemID == id }
        val to = items.indexOfFirst { item -> item.playlistItemID?.let(::rowKey) == over.key }
        if (from < 0 || to < 0) return
        // The list holds on to its first row by key, and would scroll along with it.
        if (row.index == state.firstVisibleItemIndex || over.index == state.firstVisibleItemIndex) state.requestScrollToItem(state.firstVisibleItemIndex, state.firstVisibleItemScrollOffset)
        order = items.toMutableList().apply { add(to, removeAt(from)) }
        offset += row.offset - if (to > from) over.offset + over.size - row.size else over.offset
        next = over.index
    }

    /** Scrolls while the row is held at the edge of what is free between [top] and [bottom]. */
    suspend fun scrollAtEdges(top: Int, bottom: Int) {
        while (held != null) {
            withFrameNanos {}
            val row = state.layoutInfo.visibleItemsInfo.firstOrNull { it.key == held?.let(::rowKey) } ?: continue
            val start = row.offset + offset
            val over = minOf(0f, start - state.layoutInfo.viewportStartOffset - top) + maxOf(0f, start + row.size - state.layoutInfo.viewportEndOffset + bottom)
            if (over != 0f) by(state.scrollBy((over * EDGE_SPEED).coerceIn(-row.size * EDGE_LIMIT, row.size * EDGE_LIMIT)))
        }
    }

    /** Lets go. Gives what the row is behind now, or nothing when it is where it was in [items]. */
    fun drop(items: List<MediaItem>): Drop? {
        val id = held ?: return null
        val now = order.orEmpty()
        held = null
        offset = 0f
        if (now.map { it.playlistItemID } == items.map { it.playlistItemID }) {
            order = null
            return null
        }
        return Drop(now.getOrNull(now.indexOfFirst { it.playlistItemID == id } - 1)?.playlistItemID)
    }

    /** The page has a new order of its own. */
    fun settled() {
        if (held == null) order = null
    }

    /** Behind which entry a row was dropped; null for the top. */
    data class Drop(val after: Long?)

    private companion object {
        const val EDGE_SPEED = 0.15f
        const val EDGE_LIMIT = 0.25f
    }
}

private val FilmHeight = 64.dp
private val StillWidth = 80.dp
private val HandleWidth = 40.dp

/** How much larger the pictures are where there is more room. */
private const val WIDE_SCALE = 1.25f

/** The films and episodes of a playlist, from top to bottom: number, picture, names, length and how far each was watched. */
internal fun LazyListScope.filmRows(details: ItemDetails, viewModel: AppViewModel, drag: RowDrag, gap: Dp) {
    val playlist = details.item
    val children = details.children.orEmpty()
    val items = drag.order ?: children
    val canArrange = canArrange(playlist)
    item(key = "contents") { Box(Modifier.padding(top = gap, bottom = Multiplex.spacing.half)) { ContentsHeading(listSummary(items)) } }
    itemsIndexed(items, key = { index, item -> item.playlistItemID?.let(::rowKey) ?: "row/$index/${item.ratingKey}" }) { index, item ->
        val server = LocalServer.current
        val id = item.playlistItemID.takeIf { canArrange }
        val held = id != null && drag.held == id
        val moved = if (held) Modifier.zIndex(1f).graphicsLayer { translationY = drag.offset } else Modifier.animateItem(fadeInSpec = null, fadeOutSpec = null)
        FilmRow(
            index,
            item,
            items,
            viewModel,
            moved,
            held,
            drag = id?.let { { RowHandle(item, id, children, drag) { after -> viewModel.movePlaylistItem(server, playlist, item, after) } } },
            onRemove = id?.let { { viewModel.removePlaylistItem(server, playlist, item) } },
            onStep = id?.let {
                { step ->
                    val rest = children - item
                    val to = children.indexOf(item) + step
                    if (to in children.indices) viewModel.movePlaylistItem(server, playlist, item, rest.getOrNull(to - 1)?.playlistItemID)
                }
            },
        )
    }
}

@Composable
private fun FilmRow(index: Int, item: MediaItem, siblings: List<MediaItem>, viewModel: AppViewModel, modifier: Modifier, held: Boolean, drag: (@Composable () -> Unit)?, onRemove: (() -> Unit)?, onStep: ((Int) -> Unit)?) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    val scale = if (Multiplex.viewport.isExpanded) WIDE_SCALE else 1f
    var menu by remember(item.playlistItemID ?: item.ratingKey) { mutableStateOf(false) }
    val steps = if (onStep == null) emptyList() else listOfNotNull(
        CustomAccessibilityAction("Move Up") { onStep(-1); true }.takeIf { index > 0 },
        CustomAccessibilityAction("Move Down") { onStep(1); true }.takeIf { index < siblings.lastIndex },
    )
    Row(
        modifier.fillMaxWidth().padding(horizontal = spacing.half).clip(Multiplex.tileShape).background(if (held) palette.surface3 else Color.Transparent)
            .combinedClickable(onLongClickLabel = MORE_ACTIONS, onLongClick = { menu = true }) { nav.open(server, item, siblings) }
            .semantics { customActions = steps }
            .heightIn(min = FilmHeight * scale + spacing.half)
            .padding(start = spacing.half, top = spacing.quarter, bottom = spacing.quarter),
        Arrangement.spacedBy(spacing.half),
        Alignment.CenterVertically,
    ) {
        Text((index + 1).toString(), Modifier.widthIn(min = spacing.gutter + spacing.quarter), style = type.bodyMedium, color = palette.textSecondary, textAlign = TextAlign.Center, maxLines = 1)
        val stills = remember(siblings) { siblings.any { rowAspect(it) == MultiplexTokens.Primitive.TileStill } }
        val film = FilmHeight * scale * MultiplexTokens.Primitive.TilePoster.ratio
        Box(Modifier.width(if (stills) StillWidth * scale else film), Alignment.Center) { SmallPicture(item, if (item.type == "movie") film else StillWidth * scale) }
        Column(Modifier.weight(1f)) {
            Text(item.title, style = type.bodyLarge, color = palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
            listOfNotNull(rowLine(item), rowLength(item)).forEach { Text(it, style = type.bodySmall, color = palette.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis) }
        }
        Row(verticalAlignment = Alignment.CenterVertically) {
            Box {
                IconButton(onClick = { menu = true }) { Icon(Icons.Default.MoreVert, "More actions for ${item.title}", tint = palette.textSecondary) }
                ItemMenu(item, viewModel, menu, onDismiss = { menu = false }, onRemove = onRemove)
            }
            drag?.invoke()
        }
    }
}

@Composable
private fun SmallPicture(item: MediaItem, width: Dp) {
    val aspect = rowAspect(item) ?: MultiplexTokens.Primitive.TilePoster
    val url = rowPicture(item)?.let { path -> with(LocalDensity.current) { LocalImages.current.url(path, width.toPx(), (width / aspect.ratio).toPx()) } }
    Box(Modifier.width(width).aspectRatio(aspect.ratio).clip(Multiplex.tileShape)) { RowPicture(item, aspect, url) }
}

/** The end of a row that picks it up at a touch, without the long press the rest of it keeps for its menu. */
@Composable
private fun RowHandle(item: MediaItem, id: Long, children: List<MediaItem>, drag: RowDrag, onDrop: (Long?) -> Unit) {
    val listed by rememberUpdatedState(children)
    val drop by rememberUpdatedState(onDrop)
    val haptic = LocalHapticFeedback.current
    // A row that goes away under the finger, as when another device removes it, lets go by itself.
    DisposableEffect(id) { onDispose { if (drag.held == id) drag.drop(emptyList()); drag.settled() } }
    Box(
        Modifier.width(HandleWidth).height(MenuTarget).pointerInput(id) {
            detectVerticalDragGestures(
                onDragStart = {
                    haptic.performHapticFeedback(HapticFeedbackType.GestureThresholdActivate)
                    drag.start(id, listed)
                },
                onDragEnd = { drag.drop(listed)?.let { drop(it.after) } },
                onDragCancel = { drag.drop(listed)?.let { drop(it.after) } },
            ) { change, amount ->
                change.consume()
                drag.by(amount)
            }
        },
        Alignment.Center,
    ) { Icon(Icons.Default.DragHandle, null, tint = Multiplex.palette.textSecondary) }
}
