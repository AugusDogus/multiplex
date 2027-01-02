package gg.multiplex.android.ui.screens

import androidx.compose.foundation.lazy.grid.items
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.Watchlist
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.tokens.MultiplexTokens

/** The Watchlist's entries: what Discover holds plus taps still saving; nothing until it loads. */
fun watchlistShelf(watchlist: Remote<Watchlist>): List<WatchlistItem> = (watchlist as? Remote.Loaded)?.value?.visible.orEmpty()

/** Shown when a Watchlist title is not in any library on the current server. */
fun watchlistMissing(entry: WatchlistItem, serverName: String): String =
    "${entry.title} is on your Watchlist but not in the libraries on $serverName."

/**
 * The account's Watchlist. A title that is in a library of [home]'s server opens there. Which ones are
 * is found out after the list is on screen, and the picture a title was first drawn with stays.
 */
@Composable
internal fun WatchlistScreen(home: Home, viewModel: AppViewModel) {
    val state by viewModel.watchlist.collectAsStateWithLifecycle()
    val width = gridTileWidth()
    when (val watchlist = state) {
        Remote.Idle, Remote.Loading -> PosterSkeletons()
        is Remote.Failed -> Message(watchlist.error, viewModel::retryWatchlist) { PosterSkeletons() }
        is Remote.Loaded -> {
            val entries = watchlist.value.visible
            if (entries.isEmpty()) return Message("Nothing on your Watchlist yet. Choose Add to Watchlist in the menu of a movie or show.")
            PosterGrid(first = entries.first().ratingKey) {
                items(entries, key = { it.ratingKey }) { entry ->
                    val owned = remember(entry, home.libraries) { Watchlist.match(entry, home.libraries) }
                    val picture = remember(entry.ratingKey) { viewModel.watchlistPicture(entry, owned) }
                    val lines = listOfNotNull(entry.year?.toString())
                    if (owned != null) return@items ItemTile(owned, viewModel, width = width, lines = lines, picture = picture)
                    MultiplexTile(entry.title, picture, MultiplexTokens.Primitive.TilePoster, width, onClick = { viewModel.notify(watchlistMissing(entry, home.server.name)) }, lines = lines)
                }
            }
        }
    }
}
