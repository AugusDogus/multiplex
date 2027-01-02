package gg.multiplex.android.ui.tv

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Bookmark
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Shuffle
import androidx.compose.material.icons.outlined.BookmarkBorder
import androidx.compose.material.icons.outlined.CheckCircle
import androidx.compose.material3.Text
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ItemDetails
import gg.multiplex.android.PlayState
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.downloadStatus
import gg.multiplex.android.ui.primitives.MultiplexBadge
import gg.multiplex.android.ui.screens.MARK_UNWATCHED
import gg.multiplex.android.ui.screens.MARK_WATCHED
import gg.multiplex.android.ui.screens.SHUFFLE
import gg.multiplex.android.ui.screens.WATCHLIST
import gg.multiplex.android.ui.screens.WatchlistToggle
import gg.multiplex.android.ui.screens.canWatchTogether
import gg.multiplex.android.ui.screens.episodeNumber
import gg.multiplex.android.ui.screens.hasWatchedCheck
import gg.multiplex.android.ui.screens.itemMenu
import gg.multiplex.android.ui.screens.rememberPlayPress
import gg.multiplex.android.ui.screens.timeLeft
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaReport
import gg.multiplex.core.media.Playlist
import kotlinx.coroutines.launch

internal const val ACTIONS = "actions"

/** The buttons under a title, in order. Each shows only where it means something. */
internal enum class TvItemAction(val label: String) {
    Play("Play"),
    Shuffle(SHUFFLE),
    WatchTogether("Watch Together"),
    Watched(MARK_WATCHED),
    Watchlist(WATCHLIST),
    More("More"),
}

/** A summary up to this long is on the page in full, so there is nothing more to read. */
internal const val SUMMARY_FITS = 160

/** Titles that hold others, whose first one says nothing about the rest. */
private val MIXED = setOf("photoalbum", MediaCollection.TYPE, Playlist.TYPE)

internal fun itemActions(item: MediaItem, target: PlayState, watchlist: WatchlistToggle?, canShuffle: Boolean = false): List<TvItemAction> = buildList {
    if (target != PlayState.Nothing) add(TvItemAction.Play)
    if (canShuffle) add(TvItemAction.Shuffle)
    val menu = itemMenu(item, watchlist = null, canQueue = false, download = null, onPage = true)
    if (canWatchTogether(item)) add(TvItemAction.WatchTogether)
    if (hasWatchedCheck(item)) add(TvItemAction.Watched)
    if (watchlist != null) add(TvItemAction.Watchlist)
    // A photo album has nothing more to offer, and an empty panel would have nothing to focus.
    if (menu.isNotEmpty() || (item.summary?.length ?: 0) > SUMMARY_FITS || item.type == Playlist.TYPE) add(TvItemAction.More)
}

internal fun actionsRow(actions: List<TvItemAction>, start: Boolean = true) = FocusRow(ACTIONS, actions.map { it.name }, start = start)

/** What the buttons under [item] can do right now. */
@Composable
internal fun rememberWatchlistToggle(item: MediaItem, viewModel: AppViewModel): WatchlistToggle? {
    val watchlist by viewModel.watchlist.collectAsStateWithLifecycle()
    return remember(item, watchlist) { WatchlistToggle.of(item, watchlist) }
}

/** The row of actions for [item], with what its file holds at the far end. */
@Composable
internal fun TvActions(
    server: VerifiedServer,
    item: MediaItem,
    target: PlayState,
    actions: List<TvItemAction>,
    watchlist: WatchlistToggle?,
    viewModel: AppViewModel,
    nav: TvNavigator,
    modifier: Modifier = Modifier,
    details: ItemDetails? = null,
) {
    val scope = rememberCoroutineScope()
    var saving by remember(item.ratingKey) { mutableStateOf(false) }
    val ready = (target as? PlayState.Ready)?.item
    val play = rememberPlayPress(target) { nav.play(server, it, details?.queueWith(it) ?: listOf(it)) }
    Row(modifier.fillMaxWidth().padding(start = Tv.inset, end = Tv.safeX), Arrangement.spacedBy(Tv.half), Alignment.CenterVertically) {
        actions.forEach { action ->
            val spot = FocusSpot(ACTIONS, action.name)
            when (action) {
                TvItemAction.Play -> TvAction(
                    spot,
                    if (ready != null && timeLeft(ready) != null) "Resume" else action.label,
                    Icons.Default.PlayArrow,
                    onClick = play::press,
                    busy = play.isWaiting,
                    // On a show, which episode this starts.
                    trailing = ready?.takeIf { it.ratingKey != item.ratingKey }?.let(::episodeNumber),
                )
                TvItemAction.Shuffle -> TvAction(spot, action.label, Icons.Default.Shuffle, onClick = { details?.shuffles?.shuffled()?.let { nav.play(server, it.first(), it) } })
                TvItemAction.WatchTogether -> TvAction(spot, action.label, Icons.Default.Groups, onClick = { viewModel.pickFriends(server, item) })
                TvItemAction.Watched -> TvAction(
                    spot,
                    if (item.isWatched) MARK_UNWATCHED else action.label,
                    if (item.isWatched) Icons.Default.CheckCircle else Icons.Outlined.CheckCircle,
                    onClick = {
                        saving = true
                        scope.launch {
                            viewModel.setWatched(server, item, !item.isWatched)
                            saving = false
                        }
                    },
                    busy = saving,
                )
                TvItemAction.Watchlist -> TvAction(
                    spot,
                    action.label,
                    if (watchlist?.onList == true) Icons.Default.Bookmark else Icons.Outlined.BookmarkBorder,
                    onClick = { watchlist?.let { viewModel.toggleWatchlist(it.entry) } },
                    busy = watchlist?.saving == true,
                )
                TvItemAction.More -> TvAction(spot, action.label, Icons.Default.MoreVert, onClick = { nav.openPanel(TvPanel.Options(server, item, onPage = true)) })
            }
        }
        Spacer(Modifier.weight(1f))
        downloadLine(server, item, viewModel)?.let { Text(it, style = MaterialTheme.typography.labelMedium, color = Multiplex.palette.textSecondary, maxLines = 1) }
        if (item.type !in MIXED) MediaReport.strip(ready ?: item).forEach { MultiplexBadge(it.value) }
    }
}

/** Where this item's copy on the device stands; nothing when there is none. */
@Composable
private fun downloadLine(server: VerifiedServer, item: MediaItem, viewModel: AppViewModel): String? {
    val states by viewModel.downloads.collectAsStateWithLifecycle()
    return when (val state = viewModel.scopeOn(server)?.let { DownloadManager.scoped(states, it)[item.ratingKey] }) {
        null -> null
        is DownloadState.Done -> "Downloaded"
        is DownloadState.Failed -> "Download failed"
        is DownloadState.Waiting, is DownloadState.Preparing, is DownloadState.Running -> downloadStatus(state)
    }
}
