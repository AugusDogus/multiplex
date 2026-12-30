package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.TogetherState
import gg.multiplex.android.Watchlist
import gg.multiplex.android.ui.ItemSheet
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.isServerAway
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.delay

/** How often Home looks for rooms friends opened or closed. */
private const val ROOM_REFRESH_MS = 10_000L

const val CONTINUE_WATCHING = "Continue Watching"
const val WATCHLIST = "Watchlist"

/** Bottom content padding that clears the navigation bar, mini-player and system bar, so the last row always scrolls fully above them. */
@Composable
internal fun bottomClearance(): Dp {
    val chrome = LocalChromePadding.current.calculateBottomPadding()
    val system = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()
    return maxOf(chrome, system) + Multiplex.spacing.gutter
}

/** The padding of every scrolling screen: clear of the top bar and of what floats at the bottom. */
@Composable
internal fun screenPadding(horizontal: Dp = Multiplex.spacing.gutter): PaddingValues =
    PaddingValues(start = horizontal, end = horizontal, top = LocalChromePadding.current.calculateTopPadding(), bottom = bottomClearance())

/** The Watchlist shelf's entries: what Discover holds plus taps still saving; nothing until it loads. */
fun watchlistShelf(watchlist: Remote<Watchlist>): List<WatchlistItem> = (watchlist as? Remote.Loaded)?.value?.visible.orEmpty()

/** Shown when a Watchlist title is not in any library on the current server. */
fun watchlistMissing(entry: WatchlistItem, serverName: String): String =
    "${entry.title} is on your Watchlist but not in the libraries on $serverName."

/** Home's row titles, top to bottom. A row with nothing in it is not there. */
fun homeRows(hasRooms: Boolean, resuming: List<MediaItem>, watchlist: List<WatchlistItem>, hubs: List<Hub>): List<String> =
    listOfNotNull(WATCH_TOGETHER.takeIf { hasRooms }, CONTINUE_WATCHING.takeIf { resuming.isNotEmpty() }, WATCHLIST.takeIf { watchlist.isNotEmpty() }) + hubs.map { it.title }

/** Home, as on Web: open Watch Together rooms, Continue Watching, the Watchlist, then the server's own rows. */
@Composable
internal fun HomeScreen(home: Home, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val watchlistState by viewModel.watchlist.collectAsStateWithLifecycle()
    val watchlist = watchlistShelf(watchlistState)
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
    val rows = homeRows(rooms.isNotEmpty(), home.continueWatching, watchlist, home.hubs)
    val list = rememberLazyListState()
    // The list anchors to its first row by key, so a room or the Watchlist arriving later would land
    // above it, out of view. At the top, hold the top instead.
    DisposableEffect(rows.firstOrNull()) {
        if (list.firstVisibleItemIndex == 0 && list.firstVisibleItemScrollOffset == 0) list.requestScrollToItem(0)
        onDispose {}
    }
    if (rows.isEmpty()) {
        if (isServerAway()) return Shelves()
        Message("Nothing on ${home.server.name} yet. Movies and shows appear here once they are added.")
        return
    }
    LazyColumn(
        Modifier.fillMaxSize(),
        state = list,
        contentPadding = screenPadding(horizontal = 0.dp),
        verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter + Multiplex.spacing.half),
    ) {
        if (rooms.isNotEmpty()) {
            item(key = "watch-together") {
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
                    modifier = Modifier.animateItem(),
                )
            }
        }
        if (home.continueWatching.isNotEmpty()) {
            item(key = "continue") { ContinueWatchingShelf(home.continueWatching, viewModel) }
        }
        if (watchlist.isNotEmpty()) {
            item(key = "watchlist") {
                val width = posterWidth()
                MultiplexShelf(WATCHLIST, watchlist, key = { it.ratingKey }) { entry ->
                    val owned = remember(entry, home.libraries) { Watchlist.match(entry, home.libraries) }
                    if (owned != null) return@MultiplexShelf ItemTile(owned, viewModel)
                    MultiplexTile(
                        entry.title,
                        entry.thumb,
                        MultiplexTokens.Primitive.TilePoster,
                        width,
                        onClick = { viewModel.notify(watchlistMissing(entry, home.server.name)) },
                        lines = listOfNotNull(entry.year?.toString()),
                    )
                }
            }
        }
        hubShelves(home.hubs) { HubShelf(it, viewModel) }
    }
}

/** [hubs] as rows of this list. A server can send the same identifier twice, and a row's key must be its own. */
internal fun LazyListScope.hubShelves(hubs: List<Hub>, shelf: @Composable (Hub) -> Unit) =
    itemsIndexed(hubs, key = { index, hub -> "${hub.hubIdentifier ?: hub.title}#$index" }) { _, hub -> shelf(hub) }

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
 * On phones a tap opens the item's options, since Play, Start Over and Details are all likely; wide
 * screens go to its page. A song just plays: there is no place in it to choose.
 */
@Composable
internal fun ContinueWatchingShelf(items: List<MediaItem>, viewModel: AppViewModel, title: String = CONTINUE_WATCHING) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val compact = !Multiplex.viewport.isExpanded
    MultiplexShelf(title, items, key = { it.ratingKey }) { item ->
        ItemTile(item, viewModel, onClick = { if (compact && !item.isShortSong) nav.sheet = ItemSheet.ContinueWatching(server, item) else nav.open(server, item) })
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
