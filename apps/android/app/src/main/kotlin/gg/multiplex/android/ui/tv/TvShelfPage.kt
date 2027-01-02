package gg.multiplex.android.ui.tv

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.KeyboardArrowUp
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.Late
import gg.multiplex.android.ui.primitives.rememberListAhead
import gg.multiplex.android.ui.primitives.rememberSettled
import gg.multiplex.android.ui.screens.roomsWaiting
import gg.multiplex.android.ui.screens.watchlistMissing
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError

/** Tells the shell what the page on screen is about, for the artwork behind it. */
internal val LocalStage = staticCompositionLocalOf<(TvStage?) -> Unit> { {} }

@Composable
internal fun OnStage(stage: TvStage?, namesFrom: Dp? = null) {
    val set = LocalStage.current
    SideEffect { set(stage?.copy(namesFrom = namesFrom)) }
}

/** What [find] says focus is on. While focus is beside it, on tabs or letters, that is what focus was on before. */
@Composable
internal fun <T> lastFocused(focus: TvFocus, find: (FocusSpot) -> T?): T? {
    val here = focus.current
    var last by remember(focus) { mutableStateOf<FocusSpot?>(null) }
    val found = here?.let(find)
    SideEffect { if (found != null) last = here }
    return found ?: last?.let(find)
}

/** The tabs of a page, which is open, and the [name] of what they are of where the page does not say it. */
internal data class TvTabSet(val tabs: List<TvTab>, val selected: String, val name: String? = null, val onSelect: (String) -> Unit)

/** Where a page's title block starts: under its tabs, or near the top without any. */
@Composable
internal fun titleTop(tabbed: Boolean): Dp = if (tabbed) Tv.safeY + Tv.tab + Tv.gap + Tv.quarter else Tv.safeY * 2 + Tv.half

@Composable
internal fun PageTabs(tabs: TvTabSet?) {
    if (tabs == null || tabs.tabs.isEmpty()) return
    Row(Modifier.padding(start = Tv.inset, top = Tv.safeY + Tv.quarter, end = Tv.safeX), Arrangement.spacedBy(Tv.gap), Alignment.CenterVertically) {
        if (tabs.name != null) Text(tabs.name, Modifier.widthIn(max = Tv.menuWidth).semantics { heading() }, style = MaterialTheme.typography.titleLarge, color = Multiplex.palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        TvTabs(tabs.tabs, tabs.selected, tabs.onSelect, Modifier.weight(1f, fill = false))
    }
}

/** Pages that open the menu on the way out to the left, and lead up to the notice if there is one. */
internal fun menuEdge(nav: TvNavigator): (Direction) -> Unit = {
    if (it == Direction.Left) nav.openMenu()
    if (it == Direction.Up && nav.hasNotice) nav.onNotice = true
}

/** Play on the remote starts what is focused, unless something is playing already, which it then controls. */
internal fun playKey(event: KeyEvent, viewModel: AppViewModel, play: () -> Unit): Boolean {
    if ((event.key != Key.MediaPlay && event.key != Key.MediaPlayPause) || viewModel.engine.status.value is PlaybackStatus.Active) return false
    if (event.type == KeyEventType.KeyUp) play()
    return true
}

/** What pressing [card] does. */
internal fun TvNavigator.openCard(card: TvCardModel, viewModel: AppViewModel) {
    when (card) {
        is TvCardModel.Title -> open(card.server, card.item, card.siblings)
        is TvCardModel.OpenRoom -> if (card.joined) push(TvPage.Lobby) else viewModel.joinRoom(card.room)
        is TvCardModel.Listed -> card.owned?.let { open(card.server, it) } ?: viewModel.notify(watchlistMissing(card.entry, card.server.name))
        is TvCardModel.OnAir -> if (awaiting == null) tune(card.server, card.dvr, card.airing, card.channel)
        is TvCardModel.Unfinished -> openPanel(TvPanel.Unfinished(card.ticket.key))
        is TvCardModel.Person -> card.page?.let(::push)
        is TvCardModel.More -> push(TvPage.Grid(card.server, card.title, card.path))
    }
}

internal fun TvNavigator.openOptions(card: TvCardModel) {
    when (card) {
        is TvCardModel.Title -> openPanel(TvPanel.Options(card.server, card.item, onPage = false))
        is TvCardModel.Listed -> card.owned?.let { openPanel(TvPanel.Options(card.server, it, onPage = false)) }
        is TvCardModel.OpenRoom -> openPanel(TvPanel.Room(card.room.id, card.label))
        else -> Unit
    }
}

private val PLAYS = setOf("movie", "episode", "clip", "track")

internal fun plays(item: MediaItem): Boolean = item.type in PLAYS

/** A page of shelves under the title block, which describes the focused card. */
@Composable
internal fun TvShelfPage(
    focus: TvFocus,
    active: Boolean,
    /** Null while they load. */
    shelves: List<TvShelf>?,
    nav: TvNavigator,
    viewModel: AppViewModel,
    tabs: TvTabSet? = null,
    /** Said when there is nothing to show, and what trying again does if that can help. */
    empty: String = "",
    onRetry: (() -> Unit)? = null,
    /** Why nothing could be loaded. While the notice says so, the page keeps its skeleton. */
    error: PlexError? = null,
    /** Whether nothing is known because the server is gone, though nothing failed. */
    isAway: Boolean = false,
    /** What a screen reader says of the page while it loads. */
    label: String = "Loading",
    /** The shape of the first shelf, where that is known before it loads. */
    lead: CardShape = CardShape.Poster,
) {
    val list = key(focus, tabs?.selected) { rememberListAhead() }
    val fresh = remember(shelves) { shelves.orEmpty().filter { it.cards.isNotEmpty() } }
    val cards = rememberSettled(fresh, list, key = { it.key }, stays = { it.fromServer }, late = { if (it.inFront) Late.InFront else Late.Below })
    val waits = cards.isEmpty() && (isAway || isSaid(error))
    val content = when {
        shelves == null || waits -> waitingRows(waits)
        cards.isEmpty() -> MessageRows
        else -> focusRows(cards, focus.current?.row)
    }
    // On the tabs, the block keeps describing the shelf they lead down to.
    val shelf = cards.firstOrNull { it.key == focus.current?.row } ?: cards.firstOrNull()
    val card = shelf?.let { s -> s.cards.firstOrNull { it.key == focus.itemIn(s.key) } ?: s.cards.first() }
    val stage = card?.stage
    OnStage(stage)
    TvFocusScope(
        focus,
        listOfNotNull(tabs?.takeIf { it.tabs.isNotEmpty() }?.let { tabsRow(it.tabs) }) + content,
        active,
        Modifier.fillMaxSize(),
        onEdge = menuEdge(nav),
        onKey = { event ->
            val title = (card as? TvCardModel.Title)?.takeIf { focus.current?.row == shelf.key && plays(it.item) }
            title != null && playKey(event, viewModel) { nav.play(title.server, title.item, title.siblings) }
        },
    ) {
        PageTabs(tabs)
        if (stage != null) TvTitleBlock(stage, Modifier.padding(start = Tv.inset, top = titleTop(tabs != null)), compact = tabs != null)
        // A message has the whole page to itself, and stands in the middle of it.
        val isMessage = cards.isEmpty() && shelves != null || waits && LocalTvAway.current != null
        if (stage == null && !isMessage) TitleBlockSkeleton(Modifier.padding(start = Tv.inset, top = titleTop(tabs != null)))
        Box(Modifier.fillMaxSize().padding(top = if (isMessage) titleTop(tabs != null) else Tv.shelfTop)) {
            when {
                shelves == null || waits -> TvWaiting(waits) { Box(Modifier.padding(top = if (isMessage) Tv.shelfTop - titleTop(tabs != null) else Dp.Hairline)) { TvShelvesSkeleton(label, lead = lead) } }
                cards.isEmpty() -> TvMessage(error?.message ?: empty, onRetry)
                else -> TvColumn(cards.map { it.key }, state = list) { shelves(cards, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions) }
            }
        }
        val rooms = cards.firstOrNull()?.takeIf { it.inFront }
        val row = focus.current?.row
        var wereFound by rememberSaveable { mutableStateOf(false) }
        LaunchedEffect(rooms == null, row) { wereFound = rooms != null && (wereFound || row == rooms.key) }
        if (rooms != null && row != null && row != rooms.key && !wereFound) {
            Box(Modifier.fillMaxWidth().height(Tv.shelfTop).padding(end = Tv.safeX, bottom = Tv.half), Alignment.BottomEnd) { RoomsAbove(rooms.title, rooms.cards.size) }
        }
    }
}

/** Says that [count] rooms came above the shelf with focus. It never takes focus: up leads to them. */
@Composable
private fun RoomsAbove(title: String, count: Int) {
    val palette = Multiplex.palette
    Row(
        Modifier.background(palette.surface2, Tv.panelShape).padding(horizontal = Tv.half + Tv.quarter, vertical = Tv.half).clearAndSetSemantics {
            contentDescription = roomsWaiting(count)
            liveRegion = LiveRegionMode.Polite
        },
        Arrangement.spacedBy(Tv.half),
        Alignment.CenterVertically,
    ) {
        Icon(Icons.Default.KeyboardArrowUp, null, Modifier.size(Tv.gap), tint = palette.textSecondary)
        Icon(Icons.Default.Groups, null, Modifier.size(Tv.gap), tint = palette.textPrimary)
        Text("$title  $count", style = MaterialTheme.typography.titleSmall, color = palette.textPrimary)
    }
}

internal const val MESSAGE = "message"
internal val MessageRows = listOf(FocusRow(MESSAGE, listOf(MESSAGE), start = true))

/** A page with nothing to show says why, and still has something to hold focus. */
@Composable
internal fun TvMessage(message: String, onRetry: (() -> Unit)?, modifier: Modifier = Modifier, action: String = "Try Again") {
    Column(modifier.fillMaxSize().padding(start = Tv.inset, end = Tv.safeX, bottom = Tv.safeY), Arrangement.spacedBy(Tv.gap, Alignment.CenterVertically), Alignment.CenterHorizontally) {
        Text(message, Modifier.widthIn(max = Tv.copyWidth), style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary, textAlign = TextAlign.Center)
        TvButton(FocusSpot(MESSAGE, MESSAGE), if (onRetry == null) "OK" else action, onRetry ?: {})
    }
}
