package gg.multiplex.android.ui.tv

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material3.Icon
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
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ItemDetails
import gg.multiplex.android.PlayState
import gg.multiplex.android.Remote
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.LocalReturns
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.screens.RowPicture
import gg.multiplex.android.ui.screens.contentsLine
import gg.multiplex.android.ui.screens.lengthOf
import gg.multiplex.android.ui.screens.nothingWith
import gg.multiplex.android.ui.screens.rowAspect
import gg.multiplex.android.ui.screens.rowLine
import gg.multiplex.android.ui.screens.rowPicture
import gg.multiplex.android.ui.screens.timeLeft
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Appearances
import gg.multiplex.core.media.Cast
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.launch

/** How many of the cast a page lists. */
private const val MAX_CAST = 20
private const val CAST = "cast"
private const val RETRY = "retry"

/** The rows under a title's actions that are cards: seasons or albums, then the cast, then titles like it. */
internal fun itemShelves(server: VerifiedServer, details: ItemDetails): List<TvShelf> {
    val item = details.item
    val children = details.children.orEmpty()
    val seasons = children.filter { it.type == "season" }.map { season ->
        TvCardModel.Title(server, season, captions = listOfNotNull(season.leafCount?.takeIf { it > 0 }?.let(MediaFacts::episodeCount)), ownName = true)
    }
    val albums = children.filter { it.type == "album" }.map { TvCardModel.Title(server, it, captions = listOfNotNull(it.year?.toString())) }
    val cast = item.roles.take(MAX_CAST).mapIndexed { index, person -> TvCardModel.Person(server, person.tag, person.role, person.thumb, Cast.idOf(person)?.let { TvPage.Person(server, it, person.tag) }, key = "$index:${person.tag}") }
    return (
        listOf(
            TvShelf("seasons", MediaFacts.seasonCount(seasons.size).replaceFirstChar(Char::uppercaseChar).takeIf { seasons.size == 1 } ?: "Seasons", seasons, captioned = true),
            TvShelf("albums", "Albums", albums, captioned = true),
            TvShelf(CAST, "Cast", cast, captioned = true),
        ) + hubShelves(details.related, server, prefix = "related:")
    ).filter { it.cards.isNotEmpty() }
}

/** Items that hold others which are listed one under another, and those shown as a grid. */
private val LISTS = setOf("album", "playlist")
private val GRIDS = setOf("collection", "photoalbum")

/** One title's page. A season has its own, built around its episodes. */
@Composable
internal fun TvItemPage(page: TvPage.Item, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    if (page.item.type == "season") return TvSeasonPage(page, viewModel, nav, active)
    val server = page.server
    val version by viewModel.progressVersion.collectAsStateWithLifecycle()
    val details by remember(page.key) { viewModel.catalog.details(server, page.item) }.collectAsStateWithLifecycle()
    LaunchedEffect(page.key, version) { viewModel.loadDetails(server, page.item) }
    LaunchedEffect(page.key, LocalReturns.current) { if (page.item.type == "movie" || page.item.type == "show" || page.item.type == "episode") viewModel.catalog.loadRelated(server, page.item) }
    val scope = rememberCoroutineScope()
    val item = details.item
    val watchlist = rememberWatchlistToggle(item, viewModel)
    val actions = itemActions(item, details.target, watchlist, canShuffle = details.shuffles.isNotEmpty())
    val children = details.children.orEmpty()
    val shelves = remember(details) { itemShelves(server, details) }
    val grid = remember(children, item.type) { if (item.type in GRIDS) TvGridModel.of(cardsOf(server, children)) else null }
    val tracks = if (item.type in LISTS) children else emptyList()
    val pictures = tracks.map(::rowAspect).distinct()
    // What the page shows is right all the same when only its server is gone, which the notice says.
    val failed = details.error?.takeUnless { isSaid(it, lacks = details.children == null) }
    val focus = nav.focus(page)
    val stage = TvStage.of(server, item, page = true).let { stage -> contentsLine(details)?.let { stage.copy(facts = listOf(it)) } ?: stage }
    OnStage(stage, namesFrom = Tv.shelfTop.takeIf { tracks.isNotEmpty() || grid != null })

    val rows = listOfNotNull(actionsRow(actions).takeIf { actions.isNotEmpty() }) +
        listOfNotNull(FocusRow(RETRY, listOf(RETRY)).takeIf { failed != null }) +
        tracks.mapIndexed { index, track -> trackRow(index, track) } +
        grid?.rows.orEmpty().map { it.copy(start = false) } +
        shelves.map { it.row.copy(start = false) }
    TvFocusScope(focus, rows, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav), onKey = { event -> playKey(event, viewModel) { (details.target as? PlayState.Ready)?.let { nav.play(server, it.item, details.queueWith(it.item)) } } }) {
        TvTitleBlock(stage, Modifier.padding(start = Tv.inset, top = titleTop(tabbed = false)))
        Box(Modifier.fillMaxSize().padding(top = Tv.shelfTop)) {
            val content: LazyListScope.() -> Unit = {
                if (actions.isNotEmpty()) item(key = ACTIONS) { TvActions(server, item, details.target, actions, watchlist, viewModel, nav, details = details) }
                if (failed != null) {
                    item(key = RETRY) {
                        Column(Modifier.padding(start = Tv.inset), Arrangement.spacedBy(Tv.half)) {
                            Text(failed.message, Modifier.width(Tv.copyWidth), style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.warning)
                            TvButton(FocusSpot(RETRY, RETRY), "Try Again", { scope.launch { viewModel.loadDetails(server, page.item) } })
                        }
                    }
                }
                if (details.children == null && failed == null && !plays(item)) item(key = SKELETON) { ChildrenSkeleton(item) }
                tracks.forEachIndexed { index, track -> item(key = trackRow(index, track).key) { TrackRow(index, track, item, server, pictures, onPlay = { nav.play(server, track, children) }, onOptions = { nav.openPanel(TvPanel.Options(server, track, onPage = false)) }) } }
                if (grid != null) gridLines(grid, { Tv.safeX }, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions)
                shelves(shelves, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions)
                if (details.children?.isEmpty() == true && !plays(item) && shelves.isEmpty()) {
                    item(key = "empty") { Text("Nothing in ${item.title} yet.", Modifier.padding(start = Tv.inset), style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary) }
                }
            }
            if (tracks.isEmpty()) TvColumn(rows.map { it.key }, content = content)
            else TvTrackColumn(rows.map { it.key }, trackHeight(tracks.first(), item), Multiplex.viewport.height - Tv.shelfTop, content)
        }
    }
}

/** Everything a member of a cast is in on their server. The shelves say whose they are, since the title block follows the focus. */
@Composable
internal fun TvPersonPage(page: TvPage.Person, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val found by remember(page.key) { viewModel.catalog.appearances(page.server, page.id) }.collectAsStateWithLifecycle()
    LaunchedEffect(page.key, LocalReturns.current) { viewModel.catalog.loadAppearances(page.server, page.id) }
    val scope = rememberCoroutineScope()
    val titles = found
    TvShelfPage(
        nav.focus(page),
        active,
        shelves = when (titles) {
            Remote.Idle, Remote.Loading -> null
            is Remote.Failed -> emptyList()
            is Remote.Loaded -> remember(titles) { personShelves(page, titles.value) }
        },
        nav,
        viewModel,
        empty = nothingWith(page.server.name, page.name),
        error = (titles as? Remote.Failed)?.error,
        onRetry = { scope.launch { viewModel.catalog.loadAppearances(page.server, page.id) }; Unit }.takeIf { titles is Remote.Failed },
    )
}

internal fun personShelves(page: TvPage.Person, found: Appearances): List<TvShelf> =
    found.rows.map { (title, items) -> TvShelf("person:$title", "$title with ${page.name}", cardsOf(page.server, items)) }

/** What [item] holds, in the shapes it will have. Focus is on its buttons meanwhile. */
@Composable
private fun ChildrenSkeleton(item: MediaItem) {
    val rows = Modifier.padding(start = Tv.inset)
    if (item.type == "album" || item.type == "playlist") {
        TvSkeletonRows(Tv.menuItem, rows) { Skeleton(Modifier.size(Multiplex.viewport.width - Tv.inset - Tv.safeX, Tv.menuItem)) }
    } else {
        TvSkeletonRows(Tv.poster / CardShape.Poster.aspect.ratio, rows.padding(top = shelfHeader)) {
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap)) { repeat(MultiplexTokens.Primitive.FrameGridColumns) { TvSkeletonShape(CardShape.Poster) } }
        }
    }
}

private fun trackRow(index: Int, track: MediaItem) = "$index:${track.ratingKey}".let { FocusRow("track:$it", listOf(it)) }

/** How tall the row of a film or an episode is, in rows of a song. */
private const val FILM_ROWS = 1.75f

@Composable
private fun trackHeight(track: MediaItem, parent: MediaItem): Dp = when {
    rowAspect(track) != null -> Tv.menuItem * FILM_ROWS
    parent.type == "album" -> Tv.menuItem
    else -> Tv.menuItem + Tv.half
}

/** A song on an album, or an entry in a playlist. Pressing it plays from there on. The names in a list start on one line, whichever of the [pictures] stands before them. */
@Composable
private fun TrackRow(index: Int, track: MediaItem, parent: MediaItem, server: VerifiedServer, pictures: List<MultiplexAspect?>, onPlay: () -> Unit, onOptions: () -> Unit) {
    val row = trackRow(index, track)
    val album = parent.type == "album"
    val aspect = rowAspect(track)
    val height = trackHeight(track, parent)
    TvRowItem(
        FocusSpot(row.key, row.items.single()),
        track.title,
        onPlay,
        Modifier.padding(start = Tv.inset - Tv.gap + Tv.quarter, end = Tv.safeX).fillMaxWidth().height(height).onMenuKey(onOptions),
        detail = if (album) null else rowLine(track),
        value = listOfNotNull(lengthOf(track), timeLeft(track)).joinToString(" · "),
        leading = {
            Text((if (album) track.index ?: (index + 1) else index + 1).toString(), Modifier.width(Tv.railItem), style = MaterialTheme.typography.labelLarge, textAlign = TextAlign.Center, maxLines = 1)
            if (aspect != null) {
                val tall = height - Tv.half
                Box(Modifier.width(tall * (pictures.maxOfOrNull { it?.ratio ?: 0f } ?: 0f)), contentAlignment = Alignment.Center) {
                    val wide = tall * aspect.ratio
                    Box(Modifier.size(wide, tall).clip(Tv.tileShape)) { RowPicture(track, aspect, serverImage(server, rowPicture(track), wide, tall)) }
                }
            }
        },
        trailing = if (aspect == null || !track.isWatched || timeLeft(track) != null) null else ({ Icon(Icons.Default.Check, "Watched", Modifier.size(Tv.gap)) }),
        onLongClick = onOptions,
    )
}

private const val EPISODES = "episodes"

/**
 * A season: tabs for every season, one row of episode stills, and the focused episode's actions
 * right below it. The title block follows the episode, so nothing here opens a further page.
 */
@Composable
private fun TvSeasonPage(page: TvPage.Item, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val server = page.server
    val version by viewModel.progressVersion.collectAsStateWithLifecycle()
    var open by rememberSaveable(page.key) { mutableStateOf(page.item.ratingKey) }
    val show = remember(page.key) {
        page.item.parentRatingKey?.let { MediaItem(it, "/library/metadata/$it", "show", page.item.parentTitle ?: page.item.title) }
    }
    val siblings = show?.let { remember(it) { viewModel.catalog.details(server, it) }.collectAsStateWithLifecycle().value.children }.orEmpty().filter { it.type == "season" }
    LaunchedEffect(page.key, version) { show?.let { viewModel.loadDetails(server, it) } }
    val season = siblings.firstOrNull { it.ratingKey == open } ?: page.item
    val details by remember(open) { viewModel.catalog.details(server, season) }.collectAsStateWithLifecycle()
    LaunchedEffect(open, version) { viewModel.loadDetails(server, season) }

    val focus = nav.focus(page)
    val row = "$EPISODES:$open"
    val episodes = details.children?.filter { it.type == "episode" }
    // A season opens on the episode to watch next.
    val next = (details.target as? PlayState.Ready)?.item?.ratingKey
    LaunchedEffect(row, next) { if (next != null) focus.prefer(FocusSpot(row, next)) }
    LaunchedEffect(open) { focus.remember(FocusSpot(TABS, open)) }
    // Reading what is focused keeps the title block and the actions on the same episode.
    val inRow = focus.current?.takeIf { it.row == row }?.item ?: focus.itemIn(row)
    val episode = episodes?.firstOrNull { it.ratingKey == inRow } ?: episodes?.firstOrNull()
    val watchlist = null
    val actions = episode?.let { itemActions(it, PlayState.Ready(it), watchlist) }.orEmpty()
    val tabs = siblings.map { TvTab(it.ratingKey, it.title) }
    val stage = episode?.let { TvStage.of(server, it) }?.copy(titleArt = MediaFacts.titleArt(season) ?: MediaFacts.titleArt(episode)) ?: TvStage.of(server, season)
    OnStage(stage)

    val waits = episodes == null && isSaid(details.error)
    val content = when {
        episodes == null && (details.error == null || waits) -> SkeletonRows
        episodes.isNullOrEmpty() -> MessageRows
        else -> listOf(FocusRow(row, episodes.map { it.ratingKey }, start = true), actionsRow(actions, start = false))
    }
    val scope = rememberCoroutineScope()
    TvFocusScope(
        focus,
        listOfNotNull(tabsRow(tabs).takeIf { tabs.size > 1 }) + content,
        active,
        Modifier.fillMaxSize(),
        onEdge = menuEdge(nav),
        onKey = { event -> playKey(event, viewModel) { episode?.let { nav.play(server, it) } } },
    ) {
        if (tabs.size > 1) PageTabs(TvTabSet(tabs, open) { open = it })
        TvTitleBlock(stage, Modifier.padding(start = Tv.inset, top = titleTop(tabs.size > 1)), compact = tabs.size > 1)
        Column(Modifier.padding(top = Tv.shelfTop), verticalArrangement = Arrangement.spacedBy(Tv.half)) {
            when {
                episodes == null && (details.error == null || waits) -> TvShelvesSkeleton("Loading ${season.title}", lead = CardShape.Still)
                episodes == null -> TvMessage(details.error?.message.orEmpty(), { scope.launch { viewModel.loadDetails(server, season) } })
                episodes.isEmpty() -> TvMessage("No episodes in ${season.title} yet.", { scope.launch { viewModel.loadDetails(server, season) } })
                else -> {
                    ShelfTitle(MediaFacts.episodeCount(episodes.size).replaceFirstChar(Char::uppercaseChar), Modifier.padding(start = Tv.inset))
                    TvRow(row, episodes, key = { it.ratingKey }) { entry ->
                        val card = TvCardModel.Title(server, entry, CardShape.Still)
                        TvModelCard(FocusSpot(row, entry.ratingKey), card, captioned = false, onOpen = { nav.play(server, entry) }, onOptions = { nav.openOptions(card) })
                    }
                    if (episode != null) TvActions(server, episode, PlayState.Ready(episode), actions, watchlist, viewModel, nav, Modifier.padding(top = Tv.gap - Tv.quarter))
                }
            }
        }
    }
}
