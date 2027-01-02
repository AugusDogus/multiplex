package gg.multiplex.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.PlaylistAdd
import androidx.compose.material.icons.automirrored.filled.PlaylistPlay
import androidx.compose.material.icons.automirrored.filled.QueueMusic
import androidx.compose.material.icons.filled.BookmarkAdd
import androidx.compose.material.icons.filled.BookmarkRemove
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Delete
import androidx.compose.material.icons.filled.Done
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.MoreHoriz
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.PlaylistRemove
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.RemoveDone
import androidx.compose.material.icons.filled.Replay
import androidx.compose.material.icons.filled.VisibilityOff
import androidx.compose.material.icons.outlined.Info
import androidx.compose.material.icons.outlined.Tv
import androidx.compose.material.icons.outlined.VideoLibrary
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.PlayState
import gg.multiplex.android.Remote
import gg.multiplex.android.Watchlist
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.PartsKept
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.VideoPlayback
import gg.multiplex.android.ui.ItemSheet
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.Navigator
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.LocalGrip
import gg.multiplex.android.ui.primitives.MultiplexOptions
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.PlaylistType
import gg.multiplex.core.reach.Servers
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map

const val MARK_WATCHED = "Mark Watched"
const val MARK_UNWATCHED = "Mark Unwatched"
const val REMOVE_FROM_PLAYLIST = "Remove from Playlist"
const val REMOVE_FROM_CONTINUE_WATCHING = "Remove from Continue Watching"

/** Names the long press for TalkBack: it opens a menu rather than acting. */
const val MORE_ACTIONS = "Show more actions"

/** Everything an item's menu can offer, in the order a touch screen lists them. */
enum class ItemAction(val label: String, val icon: ImageVector) {
    Play("Play", Icons.Default.PlayArrow),
    StartOver("Start Over", Icons.Default.Replay),
    WatchTogether("Watch Together", Icons.Default.Groups),
    PlayNext("Play Next", Icons.AutoMirrored.Filled.PlaylistPlay),
    AddToQueue("Add to Queue", Icons.AutoMirrored.Filled.QueueMusic),
    GoToShow("Go to Show", Icons.Outlined.Tv),
    GoToSeason("Go to Season", Icons.Outlined.VideoLibrary),
    MarkWatched(MARK_WATCHED, Icons.Default.Done),
    MarkUnwatched(MARK_UNWATCHED, Icons.Default.RemoveDone),
    AddToPlaylist("Add to Playlist", Icons.AutoMirrored.Filled.PlaylistAdd),
    AddToWatchlist("Add to Watchlist", Icons.Default.BookmarkAdd),
    RemoveFromWatchlist("Remove from Watchlist", Icons.Default.BookmarkRemove),
    Download("Download", Icons.Default.Download),
    ResumeDownload("Resume Download", Icons.Default.Refresh),
    CancelDownload("Cancel Download", Icons.Default.Close),
    DeleteDownload("Delete Download", Icons.Default.Delete),
    GetInfo("Get Info", Icons.Outlined.Info),
    RemoveFromContinueWatching(REMOVE_FROM_CONTINUE_WATCHING, Icons.Default.VisibilityOff),
}

/** One line of a menu. A dimmed one does not work right now, but shows where it will be. */
data class MenuEntry(val action: ItemAction, val enabled: Boolean = true, val label: String = action.label)

/** Item types whose original file can be kept on this device. */
private val DOWNLOADABLE = setOf("movie", "episode", "track")
private val WATCHED_TOGETHER = setOf("movie", "show", "season", "episode", "clip")
private val WATCHABLE = setOf("movie", "show", "season", "episode", "clip", "track", "album", "artist")
private val HAS_FILES = setOf("movie", "episode", "clip", "track")

/** Whether watched and unwatched mean anything for [item]. */
fun canMark(item: MediaItem): Boolean = item.type in WATCHABLE

/** Whether a room can be made for [item]: itself, or what Play starts on a show or season. */
fun canWatchTogether(item: MediaItem): Boolean = item.type in WATCHED_TOGETHER

/**
 * Whether what plays can become a room: a film or an episode that its server can give the others too.
 * A copy on this device plays on without it, [offline] or while the server is away by [servers], and then only here.
 */
internal fun canInviteHere(status: PlaybackStatus.Active, video: VideoPlayback?, servers: Servers.Known, offline: Boolean): Boolean {
    val server = video?.server ?: return false
    val isAway = offline || server.machineIdentifier in servers.gone || servers.of(server).accessToken.isEmpty()
    return canWatchTogether(video.item) && !status.nowPlaying.live && status.error == null && !(status.nowPlaying.local && isAway)
}

@Composable
internal fun canInviteHere(status: PlaybackStatus.Active, video: VideoPlayback?, viewModel: AppViewModel): Boolean {
    val servers by viewModel.servers.collectAsStateWithLifecycle()
    val online by viewModel.online.collectAsStateWithLifecycle()
    return canInviteHere(status, video, servers, offline = !online)
}

/** Only an item with a resume point is on Continue Watching. */
fun canRemoveFromContinueWatching(item: MediaItem): Boolean = (item.viewOffset ?: 0L) > 0L

/** Whether [item]'s page has a check for watched. Nobody ticks off songs as they do films, so music is marked in its menu. */
fun hasWatchedCheck(item: MediaItem): Boolean = canMark(item) && kindOf(item) != MediaKind.Music

/** The one mark a menu offers. A title begun but not finished is still to be watched. */
private fun markOffered(item: MediaItem): ItemAction = if (item.isWatched) ItemAction.MarkUnwatched else ItemAction.MarkWatched

/**
 * What [item]'s menu offers. Its own page ([onPage]) has buttons for Watch Together and watched beside
 * the menu, so only cards and rows list those; there the menu can still take back a title that is only begun. Queue actions show while something like it plays ([canQueue]).
 */
fun itemMenu(item: MediaItem, watchlist: WatchlistToggle?, canQueue: Boolean, download: DownloadState?, onPage: Boolean = false): List<MenuEntry> = buildList {
    if (canWatchTogether(item) && !onPage) add(MenuEntry(ItemAction.WatchTogether))
    if (canQueue) {
        add(MenuEntry(ItemAction.PlayNext))
        add(MenuEntry(ItemAction.AddToQueue))
    }
    if (PlaylistType.forItem(item) != null) add(MenuEntry(ItemAction.AddToPlaylist))
    if (watchlist != null) add(MenuEntry(if (watchlist.onList) ItemAction.RemoveFromWatchlist else ItemAction.AddToWatchlist, enabled = !watchlist.saving))
    if (onPage && hasWatchedCheck(item)) {
        if (item.hasWatchProgress && !item.isWatched) add(MenuEntry(ItemAction.MarkUnwatched))
    } else if (canMark(item)) {
        add(MenuEntry(markOffered(item)))
    }
    if (item.type in DOWNLOADABLE) {
        when (download) {
            null -> add(MenuEntry(ItemAction.Download))
            is DownloadState.Waiting, is DownloadState.Preparing, is DownloadState.Running -> add(MenuEntry(ItemAction.CancelDownload))
            is DownloadState.Done -> add(MenuEntry(ItemAction.DeleteDownload))
            is DownloadState.Failed -> {
                // Without a byte kept there is nothing to resume, nor to remove.
                add(MenuEntry(if (download.keptBytes > 0) ItemAction.ResumeDownload else ItemAction.Download))
                if (download.keptBytes > 0) add(MenuEntry(ItemAction.CancelDownload))
            }
        }
    }
    if (item.type in HAS_FILES) add(MenuEntry(ItemAction.GetInfo))
    if (canRemoveFromContinueWatching(item)) add(MenuEntry(ItemAction.RemoveFromContinueWatching))
}

/** Titles that hold others, all of which can be downloaded at once. */
private val DOWNLOADED_WHOLE = setOf("show", "season", "album")

/**
 * What [item]'s menu lists on a phone or a tablet: [itemMenu], and where else to go from a card. A page
 * has buttons for what starts it. [openPage] is the rating key of the page that is open, which needs no way to itself.
 */
fun touchMenu(item: MediaItem, watchlist: WatchlistToggle?, canQueue: Boolean, download: DownloadState?, onPage: Boolean = false, openPage: String? = null, kept: PartsKept = PartsKept()): List<MenuEntry> {
    val ways = buildList {
        val left = timeLeft(item)
        if (!onPage) add(MenuEntry(ItemAction.Play, label = if (left != null) "Resume · $left" else ItemAction.Play.label))
        if (left != null) add(MenuEntry(ItemAction.StartOver))
        if (!onPage) {
            if (showOf(item).let { it != null && it.ratingKey != openPage }) add(MenuEntry(ItemAction.GoToShow))
            if (seasonOf(item).let { it != null && it.ratingKey != openPage }) add(MenuEntry(ItemAction.GoToSeason))
        }
        if (item.type in DOWNLOADED_WHOLE) {
            val missing = item.leafCount?.let { it - kept.done }
            when {
                kept.open > 0 -> {
                    if (kept.failed > 0) add(MenuEntry(ItemAction.ResumeDownload))
                    add(MenuEntry(ItemAction.CancelDownload))
                }
                // How many says how much room they take.
                missing == null || missing > 0 -> add(MenuEntry(ItemAction.Download, label = missing?.let { "Download ${partCount(item, it)}" } ?: ItemAction.Download.label))
            }
            if (kept.done > 0) add(MenuEntry(ItemAction.DeleteDownload))
        }
    }
    return (ways + itemMenu(item, watchlist, canQueue, download, onPage)).sortedBy { it.action }
}

private fun partCount(item: MediaItem, count: Int): String = when {
    item.type != "album" -> MediaFacts.episodeCount(count)
    count == 1 -> "1 song"
    else -> "$count songs"
}

private fun holder(ratingKey: String?, type: String, title: String?): MediaItem? = ratingKey?.let { MediaItem(it, "/library/metadata/$it", type, title.orEmpty()) }

/** The show [item] is an episode or a season of. */
private fun showOf(item: MediaItem): MediaItem? = when (item.type) {
    "episode" -> holder(item.grandparentRatingKey, "show", item.grandparentTitle)
    "season" -> holder(item.parentRatingKey, "show", item.parentTitle)
    else -> null
}

/** The season [item] is an episode of. */
private fun seasonOf(item: MediaItem): MediaItem? = if (item.type == "episode") holder(item.parentRatingKey, "season", item.parentTitle) else null

/** The Watchlist toggle for an item: whether it is on the list, and whether a tap on it is saving. */
data class WatchlistToggle(val entry: WatchlistItem, val onList: Boolean, val saving: Boolean) {
    companion object {
        /** Null when Discover cannot hold [item] or the Watchlist has not loaded, so no toggle shows. */
        fun of(item: MediaItem, watchlist: Remote<Watchlist>): WatchlistToggle? {
            val list = (watchlist as? Remote.Loaded)?.value ?: return null
            val entry = WatchlistItem.of(item) ?: return null
            return WatchlistToggle(entry, list.contains(entry.ratingKey), list.isSaving(entry.ratingKey))
        }
    }
}

const val CONFIRM_DELETE = "Tap again to delete"

/** Does what [action] says to [item]. Playlists and info open in a sheet of their own through [onSheet]. */
internal fun runItemAction(action: ItemAction, server: VerifiedServer, item: MediaItem, watchlist: WatchlistToggle?, viewModel: AppViewModel, onSheet: (ItemSheet) -> Unit) {
    when (action) {
        ItemAction.WatchTogether -> viewModel.pickFriends(server, item)
        ItemAction.PlayNext -> viewModel.queue(server, item, next = true)
        ItemAction.AddToQueue -> viewModel.queue(server, item, next = false)
        ItemAction.AddToPlaylist -> onSheet(ItemSheet.Playlists(server, item))
        ItemAction.AddToWatchlist, ItemAction.RemoveFromWatchlist -> watchlist?.let { viewModel.toggleWatchlist(it.entry) }
        ItemAction.MarkWatched -> viewModel.markWatched(server, item, true)
        ItemAction.MarkUnwatched -> viewModel.markWatched(server, item, false)
        ItemAction.Download -> if (item.type in DOWNLOADED_WHOLE) viewModel.downloadAll(server, item) else viewModel.download(server, item)
        ItemAction.ResumeDownload -> if (item.type in DOWNLOADED_WHOLE) viewModel.resumeDownloads(server, item) else viewModel.download(server, item)
        ItemAction.CancelDownload -> if (item.type in DOWNLOADED_WHOLE) viewModel.cancelDownloads(server, item) else viewModel.deleteDownload(server, item)
        ItemAction.DeleteDownload -> if (item.type in DOWNLOADED_WHOLE) viewModel.deleteDownloads(server, item) else viewModel.deleteDownload(server, item)
        ItemAction.GetInfo -> onSheet(ItemSheet.Info(server, item))
        ItemAction.RemoveFromContinueWatching -> viewModel.removeFromContinueWatching(server, item)
        // Each kind of device has its own player and pages to go to.
        ItemAction.Play, ItemAction.StartOver, ItemAction.GoToShow, ItemAction.GoToSeason -> Unit
    }
}

/** What [item]'s menu lists right now. Nothing means that it has none, and then there is no button for it either. */
@Composable
internal fun rememberMenu(item: MediaItem, viewModel: AppViewModel, onPage: Boolean = false): List<MenuEntry> {
    val server = LocalServer.current
    val watchlist by viewModel.watchlist.collectAsStateWithLifecycle()
    val canQueue by remember(item, server) { viewModel.engine.status.map { viewModel.canQueue(server, item) }.distinctUntilChanged() }
        .collectAsStateWithLifecycle(remember(item, server) { viewModel.canQueue(server, item) })
    val downloads = LocalDownloads.current
    val tickets by viewModel.openDownloads.collectAsStateWithLifecycle()
    val kept = remember(item, downloads, tickets, server) { if (item.type in DOWNLOADED_WHOLE) viewModel.partsKept(server, item) else PartsKept() }
    val openPage = (LocalNavigator.current.page as? Page.Item)?.item?.ratingKey
    return touchMenu(item, WatchlistToggle.of(item, watchlist), canQueue, downloads[item.ratingKey], onPage, openPage, kept)
}

/** Does what one line of a menu says. Going and playing are the phone's own. */
private class MenuRun(private val item: MediaItem, private val siblings: List<MediaItem>, private val server: VerifiedServer, private val watchlist: WatchlistToggle?, private val viewModel: AppViewModel, private val nav: Navigator) {
    fun run(action: ItemAction) {
        when (action) {
            ItemAction.Play -> nav.play(server, item, siblings)
            ItemAction.StartOver -> nav.play(server, item, siblings, startMs = 0)
            ItemAction.GoToShow -> showOf(item)?.let { nav.push(Page.Item(server, it)) }
            ItemAction.GoToSeason -> seasonOf(item)?.let { nav.push(Page.Item(server, it)) }
            else -> runItemAction(action, server, item, watchlist, viewModel) { nav.sheet = it }
        }
    }

    /** Plays what [item] starts with, such as the next episode of a show, once its server has said which that is. */
    suspend fun playFirst() {
        viewModel.loadDetails(server, item)
        val details = viewModel.catalog.details(server, item).value
        val first = (details.target as? PlayState.Ready)?.item
        if (first != null) nav.play(server, first, details.queueWith(first)) else viewModel.notify(details.error?.message ?: "${MediaFacts.title(item)} has nothing to play yet.")
    }
}

/**
 * [item]'s menu: on a card or a row a sheet that says what it is about, and on its own page, which
 * says so already, a short list under the button. A playlist that can be changed adds [onRemove].
 * [siblings] are what plays on after a song.
 */
@Composable
internal fun ItemMenu(item: MediaItem, viewModel: AppViewModel, expanded: Boolean, onDismiss: () -> Unit, onPage: Boolean = false, siblings: List<MediaItem> = listOf(item), onRemove: (() -> Unit)? = null) {
    if (!onPage && !expanded) return
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val watchlist by viewModel.watchlist.collectAsStateWithLifecycle()
    val entries = rememberMenu(item, viewModel, onPage)
    val menu = MenuRun(item, siblings, server, WatchlistToggle.of(item, watchlist), viewModel, nav)
    var confirming by remember(expanded) { mutableStateOf(false) }
    var starting by remember(expanded) { mutableStateOf(false) }
    if (starting) {
        LaunchedEffect(Unit) {
            menu.playFirst()
            onDismiss()
        }
    }
    fun run(action: ItemAction) = when {
        action == ItemAction.DeleteDownload && !confirming -> confirming = true
        action == ItemAction.Play && item.type in HOLDS_ITEMS -> starting = true
        else -> {
            onDismiss()
            menu.run(action)
        }
    }
    if (onPage) {
        DropdownMenu(expanded = expanded, onDismissRequest = onDismiss, shape = Multiplex.sheetShape) {
            entries.forEach { entry ->
                val warn = entry.action == ItemAction.DeleteDownload && confirming
                DropdownMenuItem(
                    text = { if (warn) Text(CONFIRM_DELETE, color = Multiplex.palette.warning) else Text(entry.label) },
                    leadingIcon = { Icon(entry.action.icon, null) },
                    enabled = entry.enabled,
                    onClick = { run(entry.action) },
                )
            }
        }
        return
    }
    val spacing = Multiplex.spacing
    MultiplexOptions(onDismiss) {
        Column(Modifier.verticalScroll(rememberScrollState()).padding(bottom = spacing.half)) {
            MenuHeading(item)
            entries.forEach { entry ->
                val warn = entry.action == ItemAction.DeleteDownload && confirming
                MenuRow(if (warn) CONFIRM_DELETE else entry.label, entry.action.icon, entry.enabled && !starting, warn, busy = starting && entry.action == ItemAction.Play) { run(entry.action) }
            }
            if (onRemove != null) MenuRow(REMOVE_FROM_PLAYLIST, Icons.Default.PlaylistRemove) { onDismiss(); onRemove() }
        }
    }
}

private val MenuArt = 48.dp

/** What the menu is about: its picture, title, and the line under it. */
@Composable
private fun MenuHeading(item: MediaItem) {
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    Row(Modifier.padding(start = spacing.gutter, end = spacing.gutter, bottom = spacing.half), Arrangement.spacedBy(spacing.half + spacing.quarter), Alignment.CenterVertically) {
        Poster(item, MenuArt)
        Column(Modifier.weight(1f)) {
            Text(MediaFacts.title(item), Modifier.semantics { heading() }, style = type.titleMedium, color = Multiplex.palette.textPrimary, maxLines = 2, overflow = TextOverflow.Ellipsis)
            MediaFacts.cardLines(item).joinToString(" · ").takeIf(String::isNotEmpty)?.let { Text(it, style = type.bodyMedium, color = Multiplex.palette.textSecondary, maxLines = 2, overflow = TextOverflow.Ellipsis) }
        }
    }
}

private val MenuIcon = 24.dp

@Composable
private fun MenuRow(label: String, icon: ImageVector, enabled: Boolean = true, warn: Boolean = false, busy: Boolean = false, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val color = if (warn) palette.warning else if (enabled || busy) palette.textPrimary else palette.textTertiary
    Row(
        Modifier.fillMaxWidth().clickable(enabled, role = Role.Button, onClick = onClick).heightIn(min = SheetRowHeight).padding(horizontal = spacing.gutter, vertical = spacing.half),
        Arrangement.spacedBy(spacing.gutter),
        Alignment.CenterVertically,
    ) {
        if (busy) BusySpinner(Modifier.size(MenuIcon)) else Icon(icon, null, Modifier.size(MenuIcon), tint = if (warn) palette.warning else palette.textSecondary)
        Text(label, style = MaterialTheme.typography.bodyLarge, color = color)
    }
}

/** Dark enough for white dots over any artwork, in either theme. */
private const val MENU_DISC_ALPHA = 0.6f
/** The button's touch target, which its menu opens under. */
internal val MenuTarget = 48.dp
private val MenuDisc = 32.dp
private val MenuGlyph = 20.dp

/** The menu button over a card's artwork. */
@Composable
internal fun CardMenuButton(title: String, onClick: () -> Unit) {
    val palette = Multiplex.darkPalette
    IconButton(onClick) {
        Box(Modifier.size(MenuDisc).background(palette.canvas.copy(alpha = MENU_DISC_ALPHA), CircleShape), contentAlignment = Alignment.Center) {
            Icon(Icons.Default.MoreHoriz, "More actions for $title", Modifier.size(MenuGlyph), tint = palette.textPrimary)
        }
    }
}

/**
 * [item] as a card, anywhere: its artwork, title and lines, how far it was watched, and its menu
 * behind its button or a long press. [onClick] opens it unless a row does something else.
 */
@Composable
internal fun ItemTile(item: MediaItem, viewModel: AppViewModel, modifier: Modifier = Modifier, width: Dp? = null, lines: List<String> = MediaFacts.cardLines(item), picture: String? = MediaFacts.poster(item), onClick: (() -> Unit)? = null) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    // Episodes among other titles are shown as their show; only an episode list shows stills.
    val aspect = if (item.type == "episode") aspectForType("show") else aspectForType(item.type)
    var menu by remember(item.ratingKey) { mutableStateOf(false) }
    val hasMenu = canMark(item)
    val grip = LocalGrip.current
    val title = MediaFacts.title(item)
    Box(modifier) {
        MultiplexTile(
            title = title,
            imagePath = picture,
            aspect = aspect,
            width = width ?: posterWidth(aspect),
            onClick = onClick ?: { nav.open(server, item) },
            lines = lines,
            progress = item.progress?.takeIf { it > 0f },
            menu = if (!hasMenu) null else ({ CardMenuButton(title) { menu = true } }),
            onLongClick = if (!hasMenu) null else ({ if (!grip.isHeld) menu = true }),
            onLongClickLabel = MORE_ACTIONS,
        )
        if (hasMenu) ItemMenu(item, viewModel, menu, onDismiss = { menu = false })
    }
}
