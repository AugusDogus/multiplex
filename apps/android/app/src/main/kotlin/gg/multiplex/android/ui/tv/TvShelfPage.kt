package gg.multiplex.android.ui.tv

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.type
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.screens.watchlistMissing
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.PlexError

/** Tells the shell what the page on screen is about, for the artwork behind it. */
internal val LocalStage = staticCompositionLocalOf<(TvStage?) -> Unit> { {} }

@Composable
internal fun OnStage(stage: TvStage?) {
    val set = LocalStage.current
    SideEffect { set(stage) }
}

/** The tabs of a page, and which is open. */
internal data class TvTabSet(val tabs: List<TvTab>, val selected: String, val onSelect: (String) -> Unit)

/** Where a page's title block starts: under its tabs, or near the top without any. */
@Composable
internal fun titleTop(tabbed: Boolean): Dp = if (tabbed) Tv.safeY + Tv.tab + Tv.gap + Tv.quarter else Tv.safeY * 2 + Tv.half

@Composable
internal fun PageTabs(tabs: TvTabSet?) {
    if (tabs != null && tabs.tabs.isNotEmpty()) TvTabs(tabs.tabs, tabs.selected, tabs.onSelect, Modifier.padding(start = Tv.inset, top = Tv.safeY + Tv.quarter))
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
        is TvCardModel.Listed -> viewModel.notify(watchlistMissing(card.entry, card.server.name))
        is TvCardModel.OnAir -> if (awaiting == null) tune(card.server, card.dvr, card.airing, card.channel)
        is TvCardModel.Unfinished -> openPanel(TvPanel.Unfinished(card.ticket.key))
        is TvCardModel.Person -> card.page?.let(::push)
        is TvCardModel.More -> push(TvPage.Grid(card.server, card.title, card.path))
    }
}

internal fun TvNavigator.openOptions(card: TvCardModel) {
    when (card) {
        is TvCardModel.Title -> openPanel(TvPanel.Options(card.server, card.item, onPage = false))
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
    error: PlexError? = null,
) {
    val cards = shelves.orEmpty().filter { it.cards.isNotEmpty() }
    val content = when {
        shelves == null -> SkeletonRows
        cards.isEmpty() -> MessageRows
        else -> cards.map { it.row }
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
        Box(Modifier.fillMaxSize().padding(top = Tv.shelfTop)) {
            when {
                shelves == null -> TvShelvesSkeleton("Loading")
                cards.isEmpty() -> if (error != null && onRetry != null) TvProblem(error, onRetry) else TvMessage(empty, onRetry)
                else -> TvColumn(cards.map { it.key }) { shelves(cards, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions) }
            }
        }
    }
}

internal const val MESSAGE = "message"
internal val MessageRows = listOf(FocusRow(MESSAGE, listOf(MESSAGE), start = true))

/** A page that could not load says why, unless the notice does. Focus still has somewhere to be. */
@Composable
internal fun TvProblem(error: PlexError, onRetry: () -> Unit) {
    if (!isSaid(error)) return TvMessage(error.message, onRetry)
    Box(Modifier.padding(start = Tv.inset, top = gridRest)) { TvPlaceholder(FocusSpot(MESSAGE, MESSAGE), "Not here yet", Modifier.size(Tv.poster, Tv.poster / CardShape.Poster.aspect.ratio)) }
}

/** A page with nothing to show says why, and still has something to hold focus. */
@Composable
internal fun TvMessage(message: String, onRetry: (() -> Unit)?, modifier: Modifier = Modifier, action: String = "Try Again") {
    Column(modifier.padding(start = Tv.inset, top = gridRest, end = Tv.safeX), verticalArrangement = Arrangement.spacedBy(Tv.gap)) {
        Text(message, Modifier.padding(end = Tv.gap), style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textPrimary)
        TvButton(FocusSpot(MESSAGE, MESSAGE), if (onRetry == null) "OK" else action, onRetry ?: {})
    }
}
