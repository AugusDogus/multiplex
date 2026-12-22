package gg.multiplex.android.ui.screens

import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentHeight
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.Groups
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.material.icons.filled.LiveTv
import androidx.compose.material.icons.filled.Movie
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.PhotoLibrary
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.PushPin
import androidx.compose.material.icons.filled.Tv
import androidx.compose.material.icons.outlined.Info
import androidx.compose.material.icons.outlined.PushPin
import androidx.compose.material3.AssistChip
import androidx.compose.material3.AssistChipDefaults
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.layout
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.Home
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomRequest
import gg.multiplex.android.SectionExtras
import gg.multiplex.android.TogetherState
import gg.multiplex.android.Watchlist
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.primitives.HeroGlassButton
import gg.multiplex.android.ui.primitives.HeroPrimaryButton
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.MultiplexHero
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.MultiplexTile
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.primitives.pressScale
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistType
import gg.multiplex.core.media.Section
import gg.multiplex.tokens.MultiplexAspect
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.delay

fun aspectFor(kind: MediaKind): MultiplexAspect = when (kind) {
    MediaKind.Movies, MediaKind.Tv -> MultiplexTokens.Primitive.TilePoster
    MediaKind.LiveTv -> MultiplexTokens.Primitive.TileChannel
    MediaKind.Music -> MultiplexTokens.Primitive.TileAlbum
    MediaKind.Photos -> MultiplexTokens.Primitive.TilePhoto
}

/** How often Home looks for rooms friends opened or closed. */
private const val ROOM_REFRESH_MS = 30_000L

/** Which Continue Watching entries a tab resumes: Movies only movies, TV only episodes, Home everything. */
fun resumeFor(kind: MediaKind?, continueWatching: List<MediaItem>): List<MediaItem> = when (kind) {
    null -> continueWatching
    MediaKind.Movies -> continueWatching.filter { it.type == "movie" }
    MediaKind.Tv -> continueWatching.filter { it.type == "episode" }
    MediaKind.LiveTv, MediaKind.Music, MediaKind.Photos -> emptyList()
}

/**
 * Bottom content padding that clears the floating navigation bar, mini-player and the system
 * navigation bar, so the last shelf always scrolls fully above the chrome.
 */
@Composable
internal fun bottomClearance(): Dp {
    val chrome = LocalChromePadding.current.calculateBottomPadding()
    val system = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()
    return maxOf(chrome, system) + Multiplex.spacing.gutter
}

/**
 * The Home hero, as on iOS: the first resuming item with artwork, unless it is the only one, when
 * a distinct library pick keeps the hero and Continue Watching from showing the same thing; then
 * the first movie, then the first show, preferring items with a backdrop.
 */
fun featuredItem(continueWatching: List<MediaItem>, movies: List<MediaItem>, shows: List<MediaItem>): MediaItem? {
    val only = continueWatching.singleOrNull()
    if (only != null) {
        val distinct = (movies + shows).filter { it.ratingKey != only.ratingKey && it.ratingKey != only.grandparentRatingKey }
        (distinct.firstOrNull { it.art != null } ?: distinct.firstOrNull())?.let { return it }
    }
    return continueWatching.firstOrNull { it.art != null || it.grandparentArt != null }
        ?: continueWatching.firstOrNull()
        ?: movies.firstOrNull { it.art != null }
        ?: movies.firstOrNull()
        ?: shows.firstOrNull { it.art != null }
        ?: shows.firstOrNull()
}

fun featuredItem(home: Home): MediaItem? = featuredItem(
    home.continueWatching,
    home.libraries.filter { it.kind == MediaKind.Movies }.flatMap { it.items },
    home.libraries.filter { it.kind == MediaKind.Tv }.flatMap { it.items },
)

/** Fewest Continue Watching entries that still fill a 3-across phone row once the hero's is dropped. */
private const val FULL_RESUME_ROW = 4

/**
 * Continue Watching under the hero: the hero's own item is dropped only when enough remain to keep
 * the row full; a short list keeps every entry.
 */
fun resumeShelf(continueWatching: List<MediaItem>, featured: MediaItem?): List<MediaItem> =
    if (featured == null || continueWatching.size < FULL_RESUME_ROW) continueWatching
    else continueWatching.filter { it.ratingKey != featured.ratingKey }

/** The Watchlist shelf's entries: what Discover holds plus taps still saving; nothing until it loads. */
fun watchlistShelf(watchlist: Remote<Watchlist>): List<WatchlistItem> = (watchlist as? Remote.Loaded)?.value?.visible.orEmpty()

/** Shown when a Watchlist title is not in any library on the current server. */
fun watchlistMissing(entry: WatchlistItem, serverName: String): String =
    "${entry.title} is on your Watchlist but not in the libraries on $serverName."

/** The playlists shown with a library of [kind]: Movies and TV show video playlists, Music audio, Photos photo. */
fun sectionPlaylists(kind: MediaKind, playlists: Remote<List<Playlist>>): List<Playlist> {
    val type = PlaylistType.forKind(kind) ?: return emptyList()
    return (playlists as? Remote.Loaded)?.value.orEmpty().filter { it.type == type }
}

/**
 * Home: a full-bleed featured hero behind the status bar and floating top chrome, active Watch
 * Together rooms when present, the libraries pinned in Plex's synced sidebar as quick-access
 * chips, unified Continue Watching across Movies and TV, offline downloads, a shelf per Movies,
 * TV and Music library, then quick access to Live TV and Photos.
 */
@Composable
fun HomeScreen(
    home: Home,
    viewModel: AppViewModel,
    onPlay: () -> Unit,
    onOpen: (MediaItem) -> Unit,
    onLiveTv: () -> Unit,
    onPhotos: () -> Unit,
    onOpenLibrary: (Section) -> Unit = {},
    onOpenRoom: () -> Unit = {},
    pinned: List<Library> = emptyList(),
    listState: LazyListState = rememberLazyListState(),
) {
    val downloads = LocalDownloads.current
    val offline = downloads.values.filterIsInstance<DownloadState.Done>().map { it.item }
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
    val shelves = home.libraries.filter { it.kind == MediaKind.Movies || it.kind == MediaKind.Tv || it.kind == MediaKind.Music }
    val hasLiveTv = home.liveTv?.channels?.isNotEmpty() == true
    val hasPhotos = home.libraries.any { it.kind == MediaKind.Photos && it.items.isNotEmpty() }
    val hero = featuredItem(home)
    val resume = resumeShelf(resumeFor(null, home.continueWatching), hero)
    val spacing = Multiplex.spacing
    val expanded = Multiplex.viewport.isExpanded

    LazyColumn(
        Modifier.fillMaxSize(),
        state = listState,
        contentPadding = PaddingValues(
            top = if (hero != null) 0.dp else LocalChromePadding.current.calculateTopPadding(),
            bottom = bottomClearance(),
        ),
        verticalArrangement = Arrangement.spacedBy(spacing.gutter),
    ) {
        if (hero != null) {
            item(key = "hero") { Hero(hero, viewModel, onPlay, onOpen) }
        }
        if (rooms.isNotEmpty()) {
            item(key = "watch-together") {
                WatchTogetherShelf(
                    rooms = rooms,
                    active = together as? TogetherState.InRoom,
                    media = roomMedia,
                    request = roomRequest,
                    onJoin = viewModel::joinRoom,
                    onOpenActiveRoom = onOpenRoom,
                    modifier = Modifier.animateItem(),
                )
            }
        }
        if (pinned.isNotEmpty()) {
            item(key = "pinned") {
                LazyRow(contentPadding = PaddingValues(horizontal = spacing.gutter), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                    items(pinned, key = { it.section.key }) { library ->
                        KindChip(library.section.title, iconFor(library.kind)) { onOpenLibrary(library.section) }
                    }
                }
            }
        }
        if (resume.isNotEmpty()) {
            item(key = "continue") {
                ContinueWatchingShelf(
                    resume,
                    posterOnly = !expanded,
                    onResume = { viewModel.open(it); onPlay() },
                    onRemove = viewModel::removeFromContinueWatching,
                    onSetWatched = viewModel::markWatched,
                )
            }
        }
        if (watchlist.isNotEmpty()) {
            item(key = "watchlist") {
                val width = posterWidth()
                MultiplexShelf("Watchlist", watchlist, key = { it.ratingKey }) { entry ->
                    MultiplexTile(
                        entry.title,
                        entry.thumb,
                        MultiplexTokens.Primitive.TilePoster,
                        width,
                        onClick = { Watchlist.match(entry, home.libraries)?.let(onOpen) ?: viewModel.notify(watchlistMissing(entry, home.server.name)) },
                        subtitle = entry.year?.toString(),
                    )
                }
            }
        }
        if (offline.isNotEmpty()) {
            item(key = "downloads") {
                val width = posterWidth()
                MultiplexShelf("Downloaded", offline, key = { it.ratingKey }) { item ->
                    MultiplexTile(
                        item.grandparentTitle ?: item.title,
                        if (item.type == "episode") item.grandparentThumb ?: item.thumb else item.thumb,
                        if (item.type == "track") MultiplexTokens.Primitive.TileAlbum else MultiplexTokens.Primitive.TilePoster,
                        width,
                        onClick = { viewModel.open(item); if (item.type != "track") onPlay() },
                        subtitle = episodeNumber(item)?.let { "$it · ${item.title}" } ?: "Available offline",
                    )
                }
            }
        }
        items(shelves, key = { it.section.key }) { library ->
            LibraryShelf(
                library,
                serverName = home.server.name,
                onOpen = onOpen,
                onHeaderClick = { onOpenLibrary(library.section) },
                onSetWatched = viewModel::markWatched,
            )
        }
        if (hasLiveTv || hasPhotos) {
            item(key = "kinds") {
                LazyRow(contentPadding = PaddingValues(horizontal = spacing.gutter), horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                    if (hasLiveTv) item(key = "live") { KindChip(MediaKind.LiveTv.label, Icons.Default.LiveTv, onLiveTv) }
                    if (hasPhotos) item(key = "photos") { KindChip(MediaKind.Photos.label, Icons.Default.PhotoLibrary, onPhotos) }
                }
            }
        }
    }
}

private fun iconFor(kind: MediaKind): ImageVector = when (kind) {
    MediaKind.Movies -> Icons.Default.Movie
    MediaKind.Tv -> Icons.Default.Tv
    MediaKind.Music -> Icons.Default.MusicNote
    MediaKind.LiveTv -> Icons.Default.LiveTv
    MediaKind.Photos -> Icons.Default.PhotoLibrary
}

@Composable
private fun KindChip(label: String, icon: ImageVector, onClick: () -> Unit) {
    val palette = Multiplex.palette
    val interaction = remember { MutableInteractionSource() }
    AssistChip(
        onClick = onClick,
        label = { Text(label) },
        leadingIcon = { Icon(icon, null, Modifier.size(AssistChipDefaults.IconSize)) },
        colors = AssistChipDefaults.assistChipColors(containerColor = palette.surface2, labelColor = palette.textPrimary, leadingIconContentColor = palette.textPrimary),
        interactionSource = interaction,
        modifier = Modifier.pressScale(interaction),
    )
}

/**
 * The featured hero with the signature Multiplex pills: solid Resume or Play and glass Watch
 * Together. Phones show eyebrow, title and actions only; wide screens add the synopsis and Details.
 */
@Composable
private fun Hero(item: MediaItem, viewModel: AppViewModel, onPlay: () -> Unit, onOpen: (MediaItem) -> Unit) {
    val expanded = Multiplex.viewport.isExpanded
    val copy = HeroCopy.of(item)
    val roomRequest by viewModel.roomRequest.collectAsStateWithLifecycle()
    MultiplexHero(
        copy.title,
        item.art ?: item.grandparentArt ?: item.thumb,
        meta = copy.meta,
        summary = item.summary.takeIf { expanded },
    ) {
        if (item.isPlayable) {
            HeroPrimaryButton(if ((item.viewOffset ?: 0L) > 0L) "Resume" else "Play", Icons.Default.PlayArrow) {
                viewModel.open(item)
                onPlay()
            }
            if (item.type != "track" && item.type != "photo") {
                HeroGlassButton("Watch Together", Icons.Default.Groups, busy = roomRequest == RoomRequest.Starting(item.ratingKey)) { viewModel.pickFriends(item) }
            }
            if (expanded) HeroGlassButton("Details", Icons.Outlined.Info) { onOpen(item) }
        } else {
            HeroPrimaryButton("Open", Icons.Default.PlayArrow) { onOpen(item) }
        }
    }
}

@Composable
private fun LibraryShelf(
    library: Library,
    onOpen: (MediaItem) -> Unit,
    onSetWatched: (MediaItem, Boolean) -> Unit,
    serverName: String? = null,
    onHeaderClick: (() -> Unit)? = null,
) {
    val aspect = aspectFor(library.kind)
    val width = posterWidth(aspect)
    // Fresh additions first, as on Web, Desktop and Plex, never the alphabetical section listing.
    val items = remember(library.items) { LibraryOrder.RecentlyAdded.sort(library.items) }
    MultiplexShelf(
        title = library.section.title,
        items = items,
        key = { it.ratingKey },
        subtitle = serverName,
        onHeaderClick = onHeaderClick,
    ) { item ->
        WatchedMenuBox(item, onSetWatched) { onLongClick ->
            MultiplexTile(
                item.title,
                item.thumb,
                aspect,
                width,
                onClick = { onOpen(item) },
                subtitle = item.year?.toString() ?: item.parentTitle,
                progress = item.resumeProgress,
                onLongClick = onLongClick,
                onLongClickLabel = MORE_ACTIONS,
            )
        }
    }
}

/** The resume bar on library posters: only while there is a place to resume. */
private val MediaItem.resumeProgress: Float? get() = progress?.takeIf { it > 0f }

/**
 * Phones: a 3-across grid of the given libraries ([PhoneLibraryGrid]). Wide screens: a hero +
 * shelves for Movies, TV and Music, and an adaptive photo grid for Photos. Tapping a tile opens
 * details. [pin] adds the Pin / Unpin action for Plex's synced sidebar.
 */
@Composable
fun LibraryScreen(
    kind: MediaKind,
    libraries: List<Library>,
    continueWatching: List<MediaItem>,
    viewModel: AppViewModel,
    onPlay: () -> Unit,
    onOpen: (MediaItem) -> Unit,
    pin: LibraryPin? = null,
    extras: SectionExtras = SectionExtras.Empty,
    playlists: List<Playlist> = emptyList(),
) {
    val ofKind = libraries.filter { it.kind == kind }
    val aspect = aspectFor(kind)
    val tileWidth = posterWidth(aspect)
    val chrome = LocalChromePadding.current
    val bottom = bottomClearance()
    val resume = resumeFor(kind, continueWatching)

    if (ofKind.isEmpty() && resume.isEmpty()) {
        LoadinglessEmpty("No ${kind.label} libraries on this server.")
        return
    }

    val curation = CurationShelves(kind, extras, playlists)
    if (!Multiplex.viewport.isExpanded) {
        PhoneLibraryGrid(kind, ofKind, resume, viewModel, onPlay, onOpen, pin, curation)
        return
    }

    if (kind == MediaKind.Photos) {
        val photos = ofKind.flatMap { it.items }
        LazyVerticalGrid(
            columns = GridCells.Adaptive(tileWidth),
            contentPadding = PaddingValues(start = Multiplex.spacing.gutter, end = Multiplex.spacing.gutter, top = chrome.calculateTopPadding(), bottom = bottom),
            horizontalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
            verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.half),
            modifier = Modifier.fillMaxSize(),
        ) {
            if (pin != null) {
                item(key = "pin", span = { GridItemSpan(maxLineSpan) }) {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.End) { PinButton(pin) }
                }
            }
            items(photos, key = { it.ratingKey }) { item ->
                MultiplexTile(item.title, item.thumb, aspect, tileWidth, onClick = {
                    if (item.isPlayable) viewModel.open(item, photos) else onOpen(item)
                })
            }
        }
    } else {
        val all = ofKind.flatMap { it.items }
        val hero = all.firstOrNull { it.art != null } ?: all.firstOrNull()
        LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = bottom), verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter)) {
            if (hero != null) {
                item(key = "hero") { Hero(hero, viewModel, onPlay, onOpen) }
            } else {
                item(key = "top") { Spacer(Modifier.height(chrome.calculateTopPadding())) }
            }
            if (pin != null) {
                item(key = "pin") {
                    Row(Modifier.fillMaxWidth().padding(horizontal = Multiplex.spacing.gutter), horizontalArrangement = Arrangement.End) { PinButton(pin) }
                }
            }
            if (resume.isNotEmpty()) {
                item(key = "continue") {
                    ContinueWatchingShelf(
                        resume,
                        onResume = { item ->
                            viewModel.open(item)
                            onPlay()
                        },
                        onRemove = viewModel::removeFromContinueWatching,
                        onSetWatched = viewModel::markWatched,
                    )
                }
            }
            if (!curation.isEmpty) item(key = "curation") { curation.Shelves(onOpen) }
            items(ofKind, key = { it.section.key }) { library -> LibraryShelf(library, onOpen, onSetWatched = viewModel::markWatched) }
        }
    }
}

/** Gap between grid cells on phones, in both directions. */
private val PhoneGridGap = 12.dp

/** Layout height of `869 items`, so the count sits close over the grid; the sort button overflows it. */
private val UtilityRowHeight = 28.dp
private const val PHONE_GRID_COLUMNS = 3

/** Tile width for one of [PHONE_GRID_COLUMNS] cells inside the gutters. */
@Composable
private fun phoneGridTileWidth(): Dp =
    (Multiplex.viewport.width - Multiplex.spacing.gutter * 2 - PhoneGridGap * (PHONE_GRID_COLUMNS - 1)) / PHONE_GRID_COLUMNS

/**
 * Libraries on a phone as a 3-across vertical grid that fills the screen: Continue Watching
 * (Movies and TV) and the library's own shelves full-bleed on top, then the count and sort row over
 * every library's items, headed by the library's title when there are several.
 */
@Composable
private fun PhoneLibraryGrid(
    kind: MediaKind,
    ofKind: List<Library>,
    resume: List<MediaItem>,
    viewModel: AppViewModel,
    onPlay: () -> Unit,
    onOpen: (MediaItem) -> Unit,
    pin: LibraryPin?,
    curation: CurationShelves,
) {
    val spacing = Multiplex.spacing
    val aspect = aspectFor(kind)
    val width = phoneGridTileWidth()
    var order by rememberSaveable(kind, ofKind.map { it.section.key }) { mutableStateOf(LibraryOrder.RecentlyAdded) }
    val sorted = remember(ofKind, order) { ofKind.map { it to order.sort(it.items) } }
    val photos = if (kind == MediaKind.Photos) sorted.flatMap { it.second } else emptyList()
    val headed = ofKind.size > 1
    val shelved = resume.isNotEmpty() || !curation.isEmpty
    val grid = rememberLazyGridState()
    // The grid anchors to its first item by key, so shelves that load later would land above it, out of
    // view. At the top, hold the index instead, and they push the grid down.
    DisposableEffect(shelved) {
        if (grid.firstVisibleItemIndex == 0 && grid.firstVisibleItemScrollOffset == 0) grid.requestScrollToItem(0)
        onDispose {}
    }
    LazyVerticalGrid(
        state = grid,
        columns = GridCells.Fixed(PHONE_GRID_COLUMNS),
        contentPadding = PaddingValues(
            start = spacing.gutter,
            end = spacing.gutter,
            // A shelf title needs air under the tab divider; the count row brings its own.
            top = LocalChromePadding.current.calculateTopPadding() + if (shelved) spacing.half else 0.dp,
            bottom = bottomClearance(),
        ),
        horizontalArrangement = Arrangement.spacedBy(PhoneGridGap),
        verticalArrangement = Arrangement.spacedBy(PhoneGridGap),
        modifier = Modifier.fillMaxSize(),
    ) {
        if (resume.isNotEmpty()) {
            item(key = "continue", span = { GridItemSpan(maxLineSpan) }) {
                // The shelf scrolls edge to edge and pads itself, so it bleeds out of the grid's gutters.
                Box(Modifier.bleed(spacing.gutter).padding(bottom = spacing.half)) {
                    ContinueWatchingShelf(
                        resume,
                        posterOnly = true,
                        onResume = { viewModel.open(it); onPlay() },
                        onRemove = viewModel::removeFromContinueWatching,
                        onSetWatched = viewModel::markWatched,
                    )
                }
            }
        }
        if (!curation.isEmpty) {
            item(key = "curation", span = { GridItemSpan(maxLineSpan) }) {
                Box(Modifier.bleed(spacing.gutter).padding(bottom = spacing.half)) { curation.Shelves(onOpen) }
            }
        }
        // Right above the grid it counts and sorts; the shelves keep their own order.
        item(key = "utility", span = { GridItemSpan(maxLineSpan) }) {
            LibraryUtilityRow(ofKind.sumOf { it.items.size }, order, onOrder = { order = it }, pin = pin)
        }
        sorted.forEach { (library, items) ->
            if (headed) {
                item(key = "header-${library.section.key}", span = { GridItemSpan(maxLineSpan) }) {
                    Text(
                        library.section.title,
                        style = MaterialTheme.typography.titleMedium,
                        color = Multiplex.palette.textPrimary,
                        modifier = Modifier.padding(top = spacing.half),
                    )
                }
            }
            items(items, key = { "${library.section.key}/${it.ratingKey}" }) { item ->
                WatchedMenuBox(item, viewModel::markWatched) { onLongClick ->
                    MultiplexTile(
                        item.title,
                        item.thumb,
                        aspect,
                        width,
                        onClick = {
                            if (kind == MediaKind.Photos && item.isPlayable) viewModel.open(item, photos) else onOpen(item)
                        },
                        subtitle = if (kind == MediaKind.Photos) null else item.year?.toString() ?: item.parentTitle,
                        progress = item.resumeProgress,
                        onLongClick = onLongClick,
                        onLongClickLabel = MORE_ACTIONS,
                    )
                }
            }
        }
    }
}

/**
 * `869 items`, then Pin / Unpin and a `Recently Added ⌄` sort menu, as on Web and Desktop. The row
 * is only [UtilityRowHeight] tall; the buttons keep their full touch targets by overflowing it.
 */
@Composable
private fun LibraryUtilityRow(count: Int, order: LibraryOrder, onOrder: (LibraryOrder) -> Unit, pin: LibraryPin?) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    var open by remember { mutableStateOf(false) }
    Row(
        Modifier.fillMaxWidth().height(UtilityRowHeight),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(MediaFormat.itemCount(count), style = MaterialTheme.typography.bodyMedium, color = palette.textSecondary, maxLines = 1)
        Row(Modifier.wrapContentHeight(unbounded = true), verticalAlignment = Alignment.CenterVertically) {
            if (pin != null) PinButton(pin)
            Box {
                TextButton(
                    onClick = { open = true },
                    contentPadding = PaddingValues(start = spacing.half, end = 0.dp),
                    modifier = Modifier.semantics { contentDescription = "Sort by ${order.label}" },
                ) {
                    Text(order.label, style = MaterialTheme.typography.bodyMedium, color = palette.textPrimary, maxLines = 1)
                    Icon(Icons.Default.KeyboardArrowDown, contentDescription = null, tint = palette.textPrimary, modifier = Modifier.size(SortChevronSize))
                }
                DropdownMenu(expanded = open, onDismissRequest = { open = false }) {
                    LibraryOrder.entries.forEach { option ->
                        DropdownMenuItem(
                            text = { Text(option.label) },
                            onClick = {
                                onOrder(option)
                                open = false
                            },
                            trailingIcon = { if (option == order) Icon(Icons.Default.Check, contentDescription = "Selected") },
                        )
                    }
                }
            }
        }
    }
}

/**
 * Pins or unpins the open library in Plex's synced sidebar: a filled pin when pinned, an outlined
 * one when not. It is disabled while the change is saving.
 */
@Composable
private fun PinButton(pin: LibraryPin) {
    val palette = Multiplex.palette
    val content = if (pin.saving) palette.textSecondary else palette.textPrimary
    TextButton(
        onClick = pin.onToggle,
        enabled = !pin.saving,
        contentPadding = PaddingValues(horizontal = Multiplex.spacing.half),
        modifier = Modifier.semantics { contentDescription = "${pin.label} ${pin.title}" },
    ) {
        Icon(
            if (pin.pinned) Icons.Filled.PushPin else Icons.Outlined.PushPin,
            contentDescription = null,
            tint = content,
            modifier = Modifier.size(SortChevronSize),
        )
        Spacer(Modifier.width(Multiplex.spacing.quarter))
        Text(pin.label, style = MaterialTheme.typography.bodyMedium, color = content, maxLines = 1)
    }
}

private val SortChevronSize = 18.dp

/** Widens a full-span grid item by [amount] on each side, so it reaches past the grid's gutters. */
private fun Modifier.bleed(amount: Dp): Modifier = layout { measurable, constraints ->
    val extra = amount.roundToPx() * 2
    val width = constraints.maxWidth + extra
    val placeable = measurable.measure(constraints.copy(minWidth = width, maxWidth = width))
    layout(constraints.maxWidth, placeable.height) { placeable.place(-extra / 2, 0) }
}

/** Continue Watching: crisp 2:3 posters on compact phones (3 across), 16:9 stills on expanded screens. */
@Composable
private fun ContinueWatchingShelf(
    items: List<MediaItem>,
    onResume: (MediaItem) -> Unit,
    onRemove: (MediaItem) -> Unit,
    onSetWatched: (MediaItem, Boolean) -> Unit,
    posterOnly: Boolean = false,
) {
    val aspect = if (posterOnly) MultiplexTokens.Primitive.TilePoster else MultiplexTokens.Primitive.TileStill
    val width = if (posterOnly) posterWidth(MultiplexTokens.Primitive.TilePoster) else posterWidth() * 2
    MultiplexShelf("Continue Watching", items, key = { it.ratingKey }) { item ->
        val art = if (posterOnly) {
            if (item.type == "episode") item.grandparentThumb ?: item.thumb else item.thumb ?: item.art
        } else {
            continueWatchingArt(item)
        }
        val sub = if (posterOnly) {
            episodeNumber(item) ?: item.year?.toString()
        } else {
            episodeNumber(item)?.let { "$it · ${item.title}" } ?: item.year?.toString()
        }
        // Long press offers watch-state actions and Remove from Continue Watching, as Plex's own apps do.
        WatchedMenuBox(item, onSetWatched, onRemove = { onRemove(item) }) { onLongClick ->
            MultiplexTile(
                title = item.grandparentTitle ?: item.title,
                imagePath = art,
                aspect = aspect,
                width = width,
                onClick = { onResume(item) },
                subtitle = sub,
                progress = item.progress,
                onLongClick = onLongClick,
                onLongClickLabel = MORE_ACTIONS,
            )
        }
    }
}

/**
 * A library's own shelves beside its items: the section's hubs, its collections, then the
 * playlists of its media type. Each shelf shows only when it has something in it.
 */
data class CurationShelves(val kind: MediaKind, val extras: SectionExtras, val playlists: List<Playlist>) {
    val isEmpty: Boolean get() = extras.hubs.isEmpty() && extras.collections.isEmpty() && playlists.isEmpty()

    /** Shelf titles in display order, for the shelves that render. */
    val titles: List<String>
        get() = extras.hubs.map { it.title } +
            listOfNotNull(COLLECTIONS.takeIf { extras.collections.isNotEmpty() }, PLAYLISTS.takeIf { playlists.isNotEmpty() })

    @Composable
    fun Shelves(onOpen: (MediaItem) -> Unit) {
        val aspect = aspectFor(kind)
        val width = posterWidth(aspect)
        Column(verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.gutter)) {
            extras.hubs.forEach { hub ->
                MultiplexShelf(hub.title, hub.items, key = { it.ratingKey }) { item ->
                    MultiplexTile(
                        item.grandparentTitle ?: item.title,
                        if (item.type == "episode") item.grandparentThumb ?: item.thumb else item.thumb,
                        aspect,
                        width,
                        onClick = { onOpen(item) },
                        subtitle = episodeNumber(item) ?: item.year?.toString() ?: item.parentTitle,
                    )
                }
            }
            MultiplexShelf(COLLECTIONS, extras.collections, key = { it.ratingKey }) { collection ->
                MultiplexTile(
                    collection.title,
                    collection.thumb,
                    aspect,
                    width,
                    onClick = { onOpen(collection.asItem()) },
                    subtitle = collection.childCount?.let(MediaFormat::itemCount),
                )
            }
            val square = posterWidth(MultiplexTokens.Primitive.TileAlbum)
            MultiplexShelf(PLAYLISTS, playlists, key = { it.ratingKey }) { playlist ->
                MultiplexTile(
                    playlist.title,
                    playlist.composite ?: playlist.thumb,
                    MultiplexTokens.Primitive.TileAlbum,
                    square,
                    onClick = { onOpen(playlist.asItem()) },
                    subtitle = playlist.leafCount?.let(MediaFormat::itemCount),
                )
            }
        }
    }

    companion object {
        const val COLLECTIONS = "Collections"
        const val PLAYLISTS = "Playlists"
    }
}

/** PMS movie thumbs and series thumbs are posters. Only episodes have a still in thumb. */
fun continueWatchingArt(item: MediaItem): String? =
    if (item.type == "episode") item.thumb?.takeUnless { it == item.grandparentThumb } ?: item.art ?: item.grandparentArt
    else item.art

fun heroMetadata(item: MediaItem): String? {
    val parts = if (item.type == "episode") {
        listOfNotNull(item.grandparentTitle, episodeNumber(item))
    } else {
        listOfNotNull(item.year?.toString(), item.duration?.takeIf { it > 0 }?.let(MediaFormat::duration))
    }
    return parts.joinToString(" · ").ifEmpty { null }
}

/**
 * The Home hero's editorial copy, as on Web, Desktop and iOS: the show (or movie) as the headline
 * and one metadata line under it, `S10 · E10 · 12m left · The White Hole` for episodes and
 * `2019 · 1h 59m` for movies. Resuming items show the time left instead of the runtime; the episode
 * title comes last, so a long one never truncates the time.
 */
data class HeroCopy(val title: String, val meta: String?) {
    companion object {
        fun of(item: MediaItem): HeroCopy {
            val time = timeLeft(item) ?: item.duration?.takeIf { it > 0 }?.let(MediaFormat::duration)
            if (item.type != "episode") {
                return HeroCopy(item.title, listOfNotNull(item.year?.toString(), time).joinToString(" · ").ifEmpty { null })
            }
            val show = item.grandparentTitle?.takeIf { it.isNotEmpty() }
            // Without a show title the episode name is already the headline.
            val episodeTitle = item.title.takeIf { show != null && it.isNotEmpty() }
            return HeroCopy(show ?: item.title, listOfNotNull(episodeNumber(item), time, episodeTitle).joinToString(" · ").ifEmpty { null })
        }
    }
}

/** `12m left` for a partly watched item with time remaining; null otherwise. */
fun timeLeft(item: MediaItem): String? {
    val offset = item.viewOffset?.takeIf { it > 0 } ?: return null
    val duration = item.duration?.takeIf { it > offset } ?: return null
    return MediaFormat.remainingTime(duration, offset)
}

/** `S1 · E3` for episodes; null for everything else. */
fun episodeNumber(item: MediaItem): String? =
    if (item.type == "episode") MediaFormat.episodeCode(item.parentIndex, item.index) else null

@Composable
internal fun LoadinglessEmpty(message: String) {
    val chrome = LocalChromePadding.current
    Column(
        Modifier.fillMaxSize().padding(chrome).padding(Multiplex.spacing.gutter),
        verticalArrangement = Arrangement.Center,
    ) {
        Text(message, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textSecondary)
    }
}
