package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.isTraversalGroup
import androidx.compose.ui.semantics.liveRegion
import androidx.compose.ui.semantics.role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.traversalIndex
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.TogetherState
import gg.multiplex.android.Watchlist
import gg.multiplex.android.ui.AwayPage
import gg.multiplex.android.ui.ItemSheet
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.LocalTitleScroll
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.TitleFollows
import gg.multiplex.android.ui.isServerAway
import gg.multiplex.android.ui.primitives.Late
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.LocalNoticeRoom
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.StayAtStart
import gg.multiplex.android.ui.primitives.rememberListAhead
import gg.multiplex.android.ui.primitives.rememberSettled
import gg.multiplex.android.ui.primitives.shelfGap
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import kotlinx.coroutines.delay

/** How often Home looks for rooms friends opened or closed. */
private const val ROOM_REFRESH_MS = 10_000L

const val CONTINUE_WATCHING = "Continue Watching"
const val WATCHLIST = "Watchlist"

/** Bottom content padding that clears the navigation bar, mini-player, system bar and a notice over them, so the last row always scrolls fully above them. */
@Composable
internal fun bottomClearance(): Dp {
    val chrome = LocalChromePadding.current.calculateBottomPadding()
    val system = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()
    return maxOf(chrome, system) + LocalNoticeRoom.current + Multiplex.spacing.gutter
}

/** The padding of every scrolling screen: clear of the top bar and of what floats at the bottom. */
@Composable
internal fun screenPadding(horizontal: Dp = Multiplex.spacing.gutter): PaddingValues =
    PaddingValues(start = horizontal, end = horizontal, top = LocalChromePadding.current.calculateTopPadding(), bottom = bottomClearance())

/** One row of Home under its [title]: a [hub] of the server, or else one the app makes itself. */
data class HomeRow(val key: String, val title: String, val hub: Hub? = null)

/** Home's rows, top to bottom. One with nothing in it is not there. */
fun homeRows(hasRooms: Boolean, resuming: List<MediaItem>, hubs: List<Hub>): List<HomeRow> =
    listOfNotNull(HomeRow(WATCH_TOGETHER, WATCH_TOGETHER).takeIf { hasRooms }, HomeRow(CONTINUE_WATCHING, CONTINUE_WATCHING).takeIf { resuming.isNotEmpty() }) +
        keyed(hubs).map { (key, hub) -> HomeRow("hub:$key", hub.title, hub) }

/** Home: open Watch Together rooms, Continue Watching, then the server's own rows. */
@Composable
internal fun HomeScreen(home: Home, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val together by viewModel.together.collectAsStateWithLifecycle()
    val rooms = homeRooms(together)
    val roomRequest by viewModel.roomRequest.collectAsStateWithLifecycle()
    val roomMedia by viewModel.roomMedia.collectAsStateWithLifecycle()
    // Friends open and close rooms while Home is on screen, and there is no push to say so.
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(lifecycle, home.scope) {
        lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            while (true) {
                viewModel.refreshRooms()
                delay(ROOM_REFRESH_MS)
            }
        }
    }
    val list = rememberListAhead()
    val fresh = remember(rooms.isNotEmpty(), home.continueWatching.isNotEmpty(), home.hubs) { homeRows(rooms.isNotEmpty(), home.continueWatching, home.hubs) }
    var asked by remember { mutableIntStateOf(0) }
    val rows = rememberSettled(fresh, list, key = { it.key }, asked, stays = { it.hub != null }, late = { if (it.key == WATCH_TOGETHER) Late.NotYet else Late.Below })
    StayAtStart(list, rows.firstOrNull()?.key)
    TitleFollows(list)
    if (rows.isEmpty()) {
        if (isServerAway()) return AwayPage { Shelves("Loading ${home.server.name}") }
        Message("Nothing on ${home.server.name} yet. Movies and shows appear here once they are added.")
        return
    }
    Box(Modifier.semantics { isTraversalGroup = true }) {
        LazyColumn(
            Modifier.fillMaxSize(),
            state = list,
            contentPadding = screenPadding(horizontal = 0.dp),
            verticalArrangement = Arrangement.spacedBy(shelfGap),
        ) {
            items(rows, key = { it.key }) { row ->
                when {
                    row.hub != null -> HubShelf(row.hub, viewModel)
                    row.key == CONTINUE_WATCHING -> ContinueWatchingShelf(home.continueWatching, viewModel)
                    else -> {
                        // Whose faces are on the rooms.
                        LaunchedEffect(Unit) { viewModel.loadFriends() }
                        val friends by viewModel.friends.collectAsStateWithLifecycle()
                        WatchTogetherShelf(
                            rooms = rooms,
                            active = together as? TogetherState.InRoom,
                            media = roomMedia,
                            request = roomRequest,
                            you = home.session.user,
                            friends = friends,
                            onJoin = viewModel::joinRoom,
                            onRemove = viewModel::removeRoom,
                            onOpenActiveRoom = { nav.push(Page.Lobby) },
                        )
                    }
                }
            }
        }
        if (rooms.isNotEmpty() && rows.none { it.key == WATCH_TOGETHER }) {
            RoomsButton(rooms.size, Modifier.align(Alignment.TopEnd)) {
                asked++
                list.requestScrollToItem(0)
            }
        }
    }
}

/** What a screen reader says of [count] open rooms that have no row yet. */
internal fun roomsWaiting(count: Int): String = "$WATCH_TOGETHER, $count"

private val RoomsHeight = 32.dp
private val RoomsIcon = 20.dp

/** Lies over the top of Home while the row of its [count] rooms cannot go in there without moving what is seen. It follows the bar above it. */
@Composable
private fun RoomsButton(count: Int, modifier: Modifier, onClick: () -> Unit) {
    val spacing = Multiplex.spacing
    val title = LocalTitleScroll.current
    Surface(
        onClick,
        // What a finger reaches is larger than what is seen, by as much as the page is clear of the bar.
        modifier.padding(top = LocalChromePadding.current.calculateTopPadding() - spacing.half, end = spacing.gutter).graphicsLayer { translationY = title.shift() }
            .semantics { role = Role.Button; liveRegion = LiveRegionMode.Polite; traversalIndex = -1f },
        shape = CircleShape,
        color = Multiplex.palette.surface3,
        contentColor = Multiplex.palette.textPrimary,
        shadowElevation = spacing.half,
    ) {
        Row(
            Modifier.heightIn(min = RoomsHeight).padding(horizontal = spacing.half + spacing.quarter).clearAndSetSemantics { contentDescription = roomsWaiting(count) },
            Arrangement.spacedBy(spacing.half),
            Alignment.CenterVertically,
        ) {
            Icon(Icons.Default.Groups, null, Modifier.size(RoomsIcon))
            Text("$count", style = MaterialTheme.typography.labelLarge)
        }
    }
}

/** [hubs], each with a key of its own that stays the same when others come or go. A server can send the same identifier twice. */
internal fun keyed(hubs: List<Hub>): List<Pair<String, Hub>> {
    val times = mutableMapOf<String, Int>()
    return hubs.map { hub ->
        val name = hub.hubIdentifier ?: hub.title
        val time = (times[name] ?: 0) + 1
        times[name] = time
        "$name#$time" to hub
    }
}

/** [hubs] as rows of this list. */
internal fun LazyListScope.hubShelves(hubs: List<Pair<String, Hub>>, shelf: @Composable (Hub) -> Unit) =
    items(hubs, key = { (key, _) -> key }) { (_, hub) -> shelf(hub) }

/** A server row under its Plex title, which opens the full grid when there is more to see. */
@Composable
internal fun HubShelf(hub: Hub, viewModel: AppViewModel) {
    if (hub.isContinueWatching) return ContinueWatchingShelf(hub.items, viewModel, hub.title)
    val nav = LocalNavigator.current
    val server = LocalServer.current
    MultiplexShelf(hub.title, hub.items, key = { it.ratingKey }, onHeaderClick = if (hub.fullKey == null) null else ({ nav.openHub(server, hub) })) { item ->
        ItemTile(item, viewModel, onClick = { nav.open(server, item, hub.items) })
    }
}

/**
 * A tap opens the item's options, since Play, Start Over and Details are all likely. A song just
 * plays: there is no place in it to choose.
 */
@Composable
internal fun ContinueWatchingShelf(items: List<MediaItem>, viewModel: AppViewModel, title: String = CONTINUE_WATCHING) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    MultiplexShelf(title, items, key = { it.ratingKey }) { item ->
        ItemTile(item, viewModel, onClick = { if (!item.isShortSong) nav.sheet = ItemSheet.ContinueWatching(server, item) else nav.open(server, item) })
    }
}

/** `12m left` for a partly watched item with time remaining; null otherwise. */
fun timeLeft(item: MediaItem): String? {
    val offset = item.resumeMs.takeIf { it > 0 } ?: return null
    val duration = item.duration?.takeIf { it > offset } ?: return null
    return MediaFormat.remainingTime(duration, offset)
}

/** `S1 · E3` for episodes; null for everything else. */
fun episodeNumber(item: MediaItem): String? =
    if (item.type == "episode") MediaFormat.episodeCode(item.parentIndex, item.index) else null
