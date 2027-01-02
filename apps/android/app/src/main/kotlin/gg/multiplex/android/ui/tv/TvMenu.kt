package gg.multiplex.android.ui.tv

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Bookmark
import androidx.compose.material.icons.filled.Download
import androidx.compose.material.icons.filled.GraphicEq
import androidx.compose.material.icons.filled.Home
import androidx.compose.material.icons.filled.LiveTv
import androidx.compose.material.icons.filled.Movie
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.PhotoLibrary
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Tv
import androidx.compose.material.icons.filled.VideoLibrary
import androidx.compose.material3.Icon
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.selected
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.ui.screens.Avatar
import gg.multiplex.android.ui.screens.WATCHLIST
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.account.PinnedSource
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaKind

/** One destination in the menu. */
internal data class MenuItem(val page: TvPage, val label: String, val detail: String? = null)

internal const val PROFILE = "profile"

/** The first item until it is known who is signed in. */
internal const val YOU = "You"
internal const val NOW_PLAYING = "now-playing"

/** The page a library opens as; Live TV is a guide rather than a grid. */
internal fun libraryPage(source: LibrarySource.OnServer): TvPage = if (source.kind == MediaKind.LiveTv) TvPage.LiveTv(source.server) else TvPage.Library(source)

/**
 * The menu under the profile: Search, Home, every pinned library by name, then Live TV when there
 * is any, All Libraries, Watchlist and Downloads. With nothing pinned it lists every library on [server], so
 * a library is always one press away. Without a server yet only the fixed ones are there.
 */
internal fun menuItems(server: VerifiedServer?, shelves: List<ServerShelf>, pins: List<PinnedSource>): List<MenuItem> {
    val all = ServerShelf.libraries(shelves)
    val several = shelves.size > 1
    val listed = LibrarySource.pinned(all, pins).ifEmpty { all.filter { it.server.machineIdentifier == server?.machineIdentifier && it.kind != MediaKind.LiveTv } }
    val live = all.filter { it.kind == MediaKind.LiveTv }.let { tv -> tv.firstOrNull { it.server.machineIdentifier == server?.machineIdentifier } ?: tv.firstOrNull() }
    return listOf(MenuItem(TvPage.Search, "Search"), MenuItem(TvPage.Home, "Home")) +
        listed.map { MenuItem(libraryPage(it), it.title, it.place.takeIf { several }) } +
        listOfNotNull(live?.let { MenuItem(libraryPage(it), it.title) }) +
        listOf(MenuItem(TvPage.AllLibraries, "All Libraries"), MenuItem(TvPage.Watchlist, WATCHLIST), MenuItem(TvPage.Downloads, "Downloads"))
}

internal fun libraryIcon(kind: MediaKind): ImageVector = when (kind) {
    MediaKind.Movies -> Icons.Default.Movie
    MediaKind.Tv -> Icons.Default.Tv
    MediaKind.Music -> Icons.Default.MusicNote
    MediaKind.Photos -> Icons.Default.PhotoLibrary
    MediaKind.LiveTv -> Icons.Default.LiveTv
}

private fun icon(page: TvPage): ImageVector = when (page) {
    TvPage.Search -> Icons.Default.Search
    is TvPage.Library -> libraryIcon(page.source.kind)
    is TvPage.LiveTv -> Icons.Default.LiveTv
    TvPage.AllLibraries -> Icons.Default.VideoLibrary
    TvPage.Watchlist -> Icons.Default.Bookmark
    TvPage.Downloads -> Icons.Default.Download
    else -> Icons.Default.Home
}

/**
 * The rail, and the menu it opens into. Closed it is icons only and nothing in it takes focus;
 * open, every row says its name.
 */
@Composable
internal fun TvMenu(
    items: List<MenuItem>,
    selected: TvPage,
    user: PlexUser?,
    /** The song playing behind the pages, which the menu leads back to. */
    nowPlaying: String?,
    open: Boolean,
    /** Whether it has focus: not while a panel is over it. */
    active: Boolean,
    focus: TvFocus,
    onSelect: (TvPage) -> Unit,
    onProfile: () -> Unit,
    onNowPlaying: () -> Unit,
    onClose: () -> Unit,
) {
    val rows = remember(items, nowPlaying == null) {
        (listOf(PROFILE) + items.map { it.page.key } + listOfNotNull(NOW_PLAYING.takeIf { nowPlaying != null })).map { FocusRow(it, listOf(it)) }
    }
    TvFocusScope(focus, rows, active, Modifier.fillMaxHeight(), onEdge = { if (it == Direction.Right) onClose() }) {
        if (open) {
            OpenMenu(items, selected, user, nowPlaying, onSelect, onProfile, onNowPlaying)
        } else {
            Rail(items, selected, user, nowPlaying != null)
        }
    }
}

@Composable
private fun Rail(items: List<MenuItem>, selected: TvPage, user: PlexUser?, playing: Boolean) {
    val palette = Multiplex.palette
    // The page's own titles say where this is; the icons are only a hint of what pressing left opens.
    Box(Modifier.width(Tv.inset - Tv.gap).fillMaxHeight().clearAndSetSemantics {}, contentAlignment = Alignment.Center) {
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            Box(Modifier.size(Tv.railItem), contentAlignment = Alignment.Center) { Avatar(user?.title.orEmpty(), user?.thumb, Tv.gap + Tv.quarter) }
            items.forEach { item ->
                val here = item.page.key == selected.key
                Box(Modifier.size(Tv.railItem).then(if (here) Modifier.background(palette.textPrimary.copy(alpha = Multiplex.SELECTION_ALPHA), CircleShape) else Modifier), contentAlignment = Alignment.Center) {
                    Icon(icon(item.page), null, Modifier.size(Tv.gap - Tv.quarter), tint = if (here) palette.textPrimary else palette.textSecondary)
                }
            }
            if (playing) Box(Modifier.size(Tv.railItem), contentAlignment = Alignment.Center) { Icon(Icons.Default.GraphicEq, null, Modifier.size(Tv.gap - Tv.quarter), tint = palette.textPrimary) }
        }
    }
}

/** The profile's photo and every icon share one width, so the labels line up. */
@Composable
private fun MenuIcon(content: @Composable () -> Unit) = Box(Modifier.size(Tv.gap + Tv.quarter), contentAlignment = Alignment.Center) { content() }

@Composable
private fun OpenMenu(items: List<MenuItem>, selected: TvPage, user: PlexUser?, nowPlaying: String?, onSelect: (TvPage) -> Unit, onProfile: () -> Unit, onNowPlaying: () -> Unit) {
    val palette = Multiplex.palette
    val line = Modifier.fillMaxWidth().height(Tv.menuItem)
    Box(Modifier.width(Tv.menuWidth).fillMaxHeight().background(palette.surface1)) {
        Column(
            Modifier.fillMaxSize().verticalScroll(rememberScrollState()).padding(horizontal = Tv.half, vertical = Tv.safeY),
            verticalArrangement = Arrangement.Center,
        ) {
            TvRowItem(FocusSpot(PROFILE, PROFILE), user?.title ?: YOU, onProfile, line, leading = { MenuIcon { Avatar(user?.title.orEmpty(), user?.thumb, Tv.gap + Tv.quarter) } })
            items.forEach { item ->
                val here = item.page.key == selected.key
                TvRowItem(
                    FocusSpot(item.page.key, item.page.key),
                    item.label,
                    { onSelect(item.page) },
                    Modifier.fillMaxWidth().height(if (item.detail == null) Tv.menuItem else Tv.menuItem + Tv.quarter).semantics { this.selected = here },
                    detail = item.detail,
                    leading = { MenuIcon { Icon(icon(item.page), null, Modifier.size(Tv.gap)) } },
                )
            }
            if (nowPlaying != null) {
                TvRowItem(FocusSpot(NOW_PLAYING, NOW_PLAYING), "Now Playing", onNowPlaying, line, detail = nowPlaying, leading = { MenuIcon { Icon(Icons.Default.GraphicEq, null, Modifier.size(Tv.gap)) } })
            }
        }
    }
}
