package gg.multiplex.android.ui.screens

import android.content.Intent
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.MoreHoriz
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Shuffle
import androidx.compose.material.icons.filled.Star
import androidx.compose.material.icons.outlined.Share
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedIconButton
import androidx.compose.material3.OutlinedIconToggleButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.ItemDetails
import gg.multiplex.android.PlayState
import gg.multiplex.android.Remote
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.TitleLink
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.downloadStatus
import gg.multiplex.android.ui.Crumb
import gg.multiplex.android.ui.LocalDownloads
import gg.multiplex.android.ui.LocalKnownServers
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.Navigator
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.BusySpinner
import gg.multiplex.android.ui.primitives.ButtonLabel
import gg.multiplex.android.ui.primitives.LocalChromePadding
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.primitives.MultiplexArtwork
import gg.multiplex.android.ui.primitives.MultiplexBadge
import gg.multiplex.android.ui.primitives.ServerPicture
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.MediaReport
import gg.multiplex.core.media.Playlist
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** The kind of library [item] lives in; collections and playlists belong to no one kind. */
internal fun kindOf(item: MediaItem): MediaKind? = when (item.type) {
    "movie" -> MediaKind.Movies
    "show", "season", "episode" -> MediaKind.Tv
    "artist", "album", "track" -> MediaKind.Music
    "photo", "photoalbum" -> MediaKind.Photos
    else -> null
}

/** The library on [server] holding [item]: the one it names, else the first of its kind, for rows that leave it out. */
internal fun libraryOf(item: MediaItem, server: VerifiedServer, shelves: List<ServerShelf>) =
    ServerShelf.libraries(shelves).filter { it.server.machineIdentifier == server.machineIdentifier }.let { libraries ->
        libraries.firstOrNull { it.section.key == item.librarySectionID?.toString() } ?: kindOf(item)?.let { kind -> libraries.firstOrNull { it.kind == kind } }
    }

/** The way to [item]: its library, the show and season (or artist) it is part of, then itself. */
internal fun crumbs(item: MediaItem, server: VerifiedServer, shelves: List<ServerShelf>, nav: Navigator): List<Crumb> {
    fun parent(key: String?, type: String, title: String?): Crumb? {
        if (key == null || title.isNullOrBlank()) return null
        return Crumb(title) { nav.push(Page.Item(server, MediaItem(ratingKey = key, key = "/library/metadata/$key", type = type, title = title))) }
    }
    val library = libraryOf(item, server, shelves)?.let { Crumb(it.title) { nav.openLibrary(it) } }
    val parents = when (item.type) {
        "season" -> listOf(parent(item.parentRatingKey, "show", item.parentTitle))
        "episode" -> listOf(parent(item.grandparentRatingKey, "show", item.grandparentTitle))
        "album" -> listOf(parent(item.parentRatingKey, "artist", item.parentTitle))
        else -> emptyList()
    }
    return listOfNotNull(library) + parents.filterNotNull() + Crumb(item.title)
}

/** A 2:3 (or square, for music) poster at [width]. */
@Composable
internal fun Poster(item: MediaItem, width: Dp, modifier: Modifier = Modifier) {
    val aspect = if (item.type == "episode") aspectForType("show") else aspectForType(item.type)
    val url = MediaFacts.poster(item)?.let { path -> with(LocalDensity.current) { LocalImages.current.url(path, width.toPx(), (width / aspect.ratio).toPx()) } }
    Box(modifier.width(width).aspectRatio(aspect.ratio).clip(Multiplex.tileShape).background(Multiplex.palette.surface3)) {
        MultiplexArtwork(url, aspect, contentDescription = null, modifier = Modifier.matchParentSize())
    }
}

/**
 * One title's page: a movie, show, season, episode, album, artist, collection or playlist. It opens
 * on the row that was tapped and fills in as the full item, its contents and what Play starts arrive.
 */
@Composable
internal fun ItemPage(page: Page.Item, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val version by viewModel.progressVersion.collectAsStateWithLifecycle()
    val details by remember(page.key) { viewModel.catalog.details(page.server, page.item) }.collectAsStateWithLifecycle()
    LaunchedEffect(page.key, version) { viewModel.loadDetails(page.server, page.item) }
    val list = rememberLazyListState()
    val past by remember { derivedStateOf { list.firstVisibleItemIndex > 0 || list.firstVisibleItemScrollOffset > FROST_AFTER_PX } }
    LaunchedEffect(page.key, past) { nav.scrolled[page.key] = past }
    DisposableEffect(page.key) { onDispose { nav.scrolled.remove(page.key) } }
    val spacing = Multiplex.spacing
    val item = details.item
    val expanded = Multiplex.viewport.isExpanded
    val waits = isSaid(details.error, lacks = details.children == null)
    val gap = spacing.gutter + spacing.half
    // Rows of a list are nearer to each other than the parts of a page, which then bring the gap themselves.
    val isFilmList = isFilmList(details)
    val drag = remember(page.key) { RowDrag(list) }
    LaunchedEffect(details.children) { drag.settled() }
    val (above, below) = with(LocalDensity.current) { LocalChromePadding.current.calculateTopPadding().roundToPx() to bottomClearance().roundToPx() }
    LaunchedEffect(drag.held != null) { drag.scrollAtEdges(above, below) }
    LazyColumn(
        Modifier.fillMaxSize(),
        state = list,
        contentPadding = PaddingValues(bottom = bottomClearance()),
        verticalArrangement = if (isFilmList) Arrangement.Top else Arrangement.spacedBy(gap),
    ) {
        item(key = "header") { Header(details, viewModel) }
        details.error?.takeUnless { waits }?.let { error ->
            item(key = "error") {
                val scope = rememberCoroutineScope()
                Box(Modifier.padding(horizontal = spacing.gutter).padding(top = if (isFilmList) gap else 0.dp)) { InlineMessage(error, onRetry = { scope.launch { viewModel.loadDetails(page.server, page.item) } }) }
            }
        }
        // Wide screens have room for the summary beside the poster.
        val summary = item.summary?.takeIf(String::isNotBlank)
        if (summary != null && !expanded) item(key = "about") { Gutters { About(summary) } }
        val technical = MediaReport.strip(item)
        if (technical.isNotEmpty()) item(key = "technical") { TechnicalStrip(technical) }
        itemContents(details, viewModel, waits, drag, gap)
        if (item.roles.isNotEmpty()) item(key = "cast") { CastRow(item.roles) }
    }
}

/** How far a page scrolls before its top bar frosts over the artwork. */
private const val FROST_AFTER_PX = 24

@Composable
internal fun Gutters(content: @Composable () -> Unit) = Box(Modifier.padding(horizontal = Multiplex.spacing.gutter)) { content() }

private const val PHONE_POSTER_FRACTION = 0.28f
private const val WIDE_POSTER_FRACTION = 0.17f
private const val SUMMARY_MAX_FRACTION = 0.5f

@Composable
private fun Header(details: ItemDetails, viewModel: AppViewModel) {
    val item = details.item
    val expanded = Multiplex.viewport.isExpanded
    val spacing = Multiplex.spacing
    val top = LocalChromePadding.current.calculateTopPadding()
    Box(Modifier.fillMaxWidth()) {
        Backdrop(item, Modifier.matchParentSize())
        Column(
            Modifier.fillMaxWidth().padding(start = spacing.gutter, end = spacing.gutter, top = top + spacing.gutter),
            verticalArrangement = Arrangement.spacedBy(spacing.half + spacing.quarter),
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(if (expanded) spacing.gutter else spacing.half + spacing.quarter), verticalAlignment = if (expanded) Alignment.Top else Alignment.CenterVertically) {
                val width = Multiplex.viewport.width * if (expanded) WIDE_POSTER_FRACTION else PHONE_POSTER_FRACTION
                Column(Modifier.width(width), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                    Poster(item, width)
                    timeLeft(item)?.let { TimeLeft(it) }
                }
                Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
                    Facts(details, viewModel)
                    if (expanded) {
                        Actions(details, viewModel)
                        item.summary?.takeIf(String::isNotBlank)?.let {
                            Text(it, style = MaterialTheme.typography.bodyLarge, color = Multiplex.palette.textSecondary, modifier = Modifier.widthIn(max = Multiplex.viewport.width * SUMMARY_MAX_FRACTION))
                        }
                    }
                }
            }
            if (!expanded) Actions(details, viewModel)
        }
    }
}

/**
 * The item's art behind its header, clearly visible at the top and gone into the page by the
 * bottom. Phones fade it downward; wide screens also fade it from the side the text is on.
 */
@Composable
private fun Backdrop(item: MediaItem, modifier: Modifier) {
    val canvas = Multiplex.palette.canvas
    val viewport = Multiplex.viewport
    val path = MediaFacts.backdrop(item) ?: return
    val server = LocalServer.current.let { LocalKnownServers.current[it.machineIdentifier] ?: it }
    val url = with(LocalDensity.current) { LibraryClient.backdropUrl(server, path, viewport.width.toPx(), (viewport.width / if (viewport.isExpanded) MultiplexTokens.Primitive.HeroBackdrop.ratio else 1f).toPx()) }
    Box(modifier) {
        // Short of the bottom, where rounding would let a line of the picture show under the fade.
        ServerPicture(url, contentDescription = null, Modifier.matchParentSize().padding(bottom = 1.dp), alignment = Alignment.TopCenter)
        Box(
            Modifier.matchParentSize().background(
                Brush.verticalGradient(0f to canvas.copy(alpha = 0.55f), 0.3f to canvas.copy(alpha = 0.45f), 0.7f to canvas.copy(alpha = 0.85f), 1f to canvas),
            ),
        )
        if (viewport.isExpanded) {
            Box(Modifier.matchParentSize().background(Brush.horizontalGradient(0f to canvas.copy(alpha = 0.85f), 0.45f to canvas.copy(alpha = 0.6f), 1f to canvas.copy(alpha = 0f))))
        }
    }
}

@Composable
private fun TimeLeft(text: String) {
    val palette = Multiplex.palette
    Text(
        text,
        style = MaterialTheme.typography.titleSmall,
        color = palette.onAccent,
        textAlign = TextAlign.Center,
        maxLines = 1,
        modifier = Modifier.fillMaxWidth().clip(Multiplex.tileShape).background(palette.accent).padding(vertical = Multiplex.spacing.quarter),
    )
}

/** Badges, titles, credits, facts, genres and score, in that order. */
@Composable
private fun Facts(details: ItemDetails, viewModel: AppViewModel) {
    val item = details.item
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val type = MaterialTheme.typography
    val expanded = Multiplex.viewport.isExpanded
    val server = LocalServer.current
    val shelves by viewModel.shelves.collectAsStateWithLifecycle()
    val library = item.librarySectionTitle ?: libraryOf(item, server, shelves)?.title
    Badges {
        MultiplexBadge(MediaFacts.typeLabel(item.type))
        library?.let { MultiplexBadge(it, filled = false) }
        MultiplexBadge(server.name, filled = false)
    }
    Text(MediaFacts.title(item), style = if (expanded) type.displaySmall else type.headlineMedium, color = palette.textPrimary, maxLines = 4, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
    MediaFacts.secondaryTitle(item)?.let { Text(it, style = if (expanded) type.headlineMedium else type.bodyLarge, color = palette.textSecondary, maxLines = 3, overflow = TextOverflow.Ellipsis) }
    MediaFacts.directedBy(item)?.let { Text(it, style = type.bodyLarge, color = palette.textSecondary) }
    (contentsLine(details)?.let(::listOf) ?: MediaFacts.facts(item)).takeIf { it.isNotEmpty() }?.let { Text(it.joinToString("  "), style = type.bodyMedium, color = palette.textSecondary) }
    if (item.genres.isNotEmpty()) Badges { item.genres.take(MAX_GENRES).forEach { MultiplexBadge(it.tag) } }
    MediaFacts.score(item)?.let { score ->
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(spacing.quarter), modifier = Modifier.semantics(mergeDescendants = true) { contentDescription = "Rated $score" }) {
            Icon(Icons.Default.Star, null, Modifier.size(StarSize), tint = palette.accent)
            Text(score, style = type.bodyMedium, color = palette.textPrimary)
        }
    }
}

private const val MAX_GENRES = 3
private val StarSize = 18.dp

@Composable
internal fun Badges(content: @Composable () -> Unit) {
    val spacing = Multiplex.spacing
    FlowRow(horizontalArrangement = Arrangement.spacedBy(spacing.quarter), verticalArrangement = Arrangement.spacedBy(spacing.quarter)) { content() }
}

/** Text this much larger than usual leaves no room for every button on a phone's one row. */
private const val LARGE_TEXT = 1.3f

/**
 * Play or Resume and Watch Together, then the watched check, Share, and everything else in a menu. A
 * phone gives the first two a line of their own, and with large text one each. What nobody watches
 * together, such as an album, has everything on one line for as long as it fits.
 */
@Composable
private fun Actions(details: ItemDetails, viewModel: AppViewModel) {
    val spacing = Multiplex.spacing
    val expanded = Multiplex.viewport.isExpanded
    val item = details.item
    val gap = Arrangement.spacedBy(spacing.half)
    Column(verticalArrangement = gap) {
        when {
            expanded -> FlowRow(horizontalArrangement = gap, verticalArrangement = gap, itemVerticalAlignment = Alignment.CenterVertically) {
                Play(details, Modifier)
                if (details.shuffles.isNotEmpty()) ShuffleButton(details.shuffles)
                if (canWatchTogether(item)) WatchTogetherButton(item, viewModel)
                OtherActions(item, viewModel)
            }
            canWatchTogether(item) -> {
                SideBySideOrStacked(spacing.half) {
                    Play(details, Modifier)
                    WatchTogetherButton(item, viewModel)
                }
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = gap) { OtherActions(item, viewModel) }
            }
            else -> {
                val stacked = LocalDensity.current.fontScale > LARGE_TEXT
                if (stacked) Play(details, Modifier.fillMaxWidth())
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = gap) {
                    if (!stacked) Play(details, Modifier.weight(1f))
                    if (details.shuffles.isNotEmpty()) ShuffleButton(details.shuffles)
                    OtherActions(item, viewModel)
                }
            }
        }
        DownloadLine(LocalDownloads.current[item.ratingKey])
    }
}

/** Fills one line, the first of [content] taking what the others leave. When their labels do not all fit, each fills a line of its own. */
@Composable
private fun SideBySideOrStacked(gap: Dp, content: @Composable () -> Unit) {
    Layout(content) { buttons, constraints ->
        val space = gap.roundToPx()
        val wanted = buttons.map { it.maxIntrinsicWidth(constraints.maxHeight) }
        val fits = wanted.sum() + space * (buttons.size - 1) <= constraints.maxWidth
        val rest = constraints.maxWidth - wanted.drop(1).sumOf { it + space }
        val placed = buttons.mapIndexed { index, button ->
            val width = if (!fits) constraints.maxWidth else if (index == 0) rest else wanted[index]
            button.measure(constraints.copy(minWidth = width, maxWidth = width, minHeight = 0))
        }
        val height = if (fits) placed.maxOfOrNull { it.height } ?: 0 else placed.sumOf { it.height } + space * (placed.size - 1)
        layout(constraints.maxWidth, height) {
            var at = 0
            placed.forEach {
                if (fits) it.placeRelative(at, 0) else it.placeRelative(0, at)
                at += space + if (fits) it.width else it.height
            }
        }
    }
}

@Composable
private fun WatchTogetherButton(item: MediaItem, viewModel: AppViewModel) {
    val server = LocalServer.current
    FilledTonalButton(
        onClick = { viewModel.pickFriends(server, item) },
        modifier = Modifier.heightIn(min = PlayHeight),
        contentPadding = PaddingValues(horizontal = Multiplex.spacing.gutter),
    ) { ButtonLabel(ItemAction.WatchTogether.label, ItemAction.WatchTogether.icon) }
}

@Composable
private fun Play(details: ItemDetails, modifier: Modifier) {
    if (details.target == PlayState.Nothing) return
    val nav = LocalNavigator.current
    val server = LocalServer.current
    PlayButton(details.target, modifier) { target -> nav.play(server, target, details.queueWith(target)) }
}

@Composable
private fun ShuffleButton(songs: List<MediaItem>) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    OutlinedIconButton(
        onClick = { songs.shuffled().let { nav.play(server, it.first(), it) } },
        modifier = Modifier.size(PlayHeight),
        border = ButtonDefaults.outlinedButtonBorder(enabled = true),
    ) { Icon(Icons.Default.Shuffle, SHUFFLE) }
}

/** What is beside Play, all as tall as it is. */
@Composable
private fun OtherActions(item: MediaItem, viewModel: AppViewModel) {
    val server = LocalServer.current
    val context = LocalContext.current
    var menu by remember(item.ratingKey) { mutableStateOf(false) }
    if (hasWatchedCheck(item)) WatchedToggle(item, viewModel)
    if (kindOf(item) != null || item.type == MediaCollection.TYPE) {
        OutlinedButton(
            onClick = {
                val send = Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_SUBJECT, MediaFacts.title(item)).putExtra(Intent.EXTRA_TEXT, TitleLink.of(server, item))
                context.startActivity(Intent.createChooser(send, null))
            },
            modifier = Modifier.heightIn(min = PlayHeight),
            contentPadding = PaddingValues(horizontal = Multiplex.spacing.gutter),
        ) { ButtonLabel("Share", Icons.Outlined.Share) }
    }
    if (rememberMenu(item, viewModel, onPage = true).isNotEmpty()) {
        Box {
            OutlinedIconButton(onClick = { menu = true }, modifier = Modifier.size(PlayHeight), border = ButtonDefaults.outlinedButtonBorder(enabled = true)) { Icon(Icons.Default.MoreHoriz, "More actions for ${item.title}") }
            ItemMenu(item, viewModel, menu, onDismiss = { menu = false }, onPage = true)
        }
    }
    if (item.type == Playlist.TYPE) DeletePlaylistButton(item, viewModel)
}

/** Play looks ready from the first frame. Pressed before it is known what it starts, it waits with a spinner inside and then plays. */
@Composable
internal fun PlayButton(target: PlayState, modifier: Modifier, onPlay: (MediaItem) -> Unit) {
    val ready = (target as? PlayState.Ready)?.item
    val press = rememberPlayPress(target, onPlay)
    // It can still become Resume while the page comes in, from what is on this device, and not under the viewer's eyes.
    var isIn by remember { mutableStateOf(false) }
    var wasKnown by remember { mutableStateOf(false) }
    if (ready != null && !isIn) wasKnown = true
    LaunchedEffect(Unit) {
        delay(MultiplexTokens.Motion.SheetMs.toLong())
        isIn = true
    }
    val label = if (wasKnown && ready != null && timeLeft(ready) != null) "Resume" else "Play"
    val described = ready?.takeIf { it.type == "episode" }?.let { listOfNotNull(label, episodeNumber(it), it.title).joinToString(" ") }
    Button(onClick = press::press, modifier = modifier.heightIn(min = PlayHeight).semantics { described?.let { contentDescription = it } }) {
        ButtonLabel(label, Icons.Default.PlayArrow, busy = press.isWaiting)
    }
}

/** A press on Play, which [isWaiting] until it is known what it starts. */
@Stable
internal class PlayPress {
    var isWaiting by mutableStateOf(false)
        private set
    internal var target: PlayState = PlayState.Loading
    internal var onPlay: (MediaItem) -> Unit = {}

    fun press() {
        isWaiting = true
        settle()
    }

    internal fun settle() {
        val now = target
        if (!isWaiting || now is PlayState.Loading) return
        isWaiting = false
        if (now is PlayState.Ready) onPlay(now.item)
    }
}

@Composable
internal fun rememberPlayPress(target: PlayState, onPlay: (MediaItem) -> Unit): PlayPress {
    val press = remember { PlayPress() }
    SideEffect {
        press.target = target
        press.onPlay = onPlay
    }
    LaunchedEffect(target) { press.settle() }
    return press
}

private val PlayHeight = 48.dp

const val SHUFFLE = "Shuffle"

/** A check, filled once the item is watched. It flips when the server has saved it. */
@Composable
private fun WatchedToggle(item: MediaItem, viewModel: AppViewModel) {
    val server = LocalServer.current
    val scope = rememberCoroutineScope()
    var saving by remember(item.ratingKey) { mutableStateOf(false) }
    OutlinedIconToggleButton(
        checked = item.isWatched,
        onCheckedChange = { watched ->
            saving = true
            scope.launch {
                viewModel.setWatched(server, item, watched)
                saving = false
            }
        },
        enabled = !saving,
        border = ButtonDefaults.outlinedButtonBorder(enabled = !saving),
        modifier = Modifier.size(PlayHeight).semantics { contentDescription = if (item.isWatched) MARK_UNWATCHED else MARK_WATCHED },
    ) { if (saving) BusySpinner(Modifier.size(ButtonDefaults.IconSize)) else Icon(Icons.Default.Check, null) }
}

/** Where this item's copy stands; the menu starts, cancels and deletes it. */
@Composable
private fun DownloadLine(state: DownloadState?) {
    if (state == null) return
    val color = if (state is DownloadState.Failed) Multiplex.palette.warning else Multiplex.palette.textSecondary
    Text(downloadStatus(state), style = MaterialTheme.typography.bodyMedium, color = color)
}

@Composable
private fun DeletePlaylistButton(item: MediaItem, viewModel: AppViewModel) {
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val playlists by viewModel.playlists.collectAsStateWithLifecycle()
    val playlist = (playlists[server.machineIdentifier] as? Remote.Loaded)?.value?.firstOrNull { it.ratingKey == item.ratingKey } ?: return
    var confirming by remember(item.ratingKey) { mutableStateOf(false) }
    OutlinedButton(
        onClick = {
            if (confirming) {
                viewModel.deletePlaylist(server, playlist)
                nav.back()
            } else {
                confirming = true
            }
        },
        colors = ButtonDefaults.outlinedButtonColors(contentColor = Multiplex.palette.warning),
    ) { Text(deletePlaylistLabel(confirming), maxLines = 1) }
}

fun deletePlaylistLabel(confirming: Boolean): String = if (confirming) CONFIRM_DELETE else "Delete Playlist"

/**
 * `12 songs · 48m`, under a list's heading, and only `31h 18m` for a spoken book. Plex does not tell one from music,
 * so its long tracks may as well be concerts or mixes, and calling them chapters could be wrong too.
 */
internal fun listSummary(items: List<MediaItem>): String {
    // A show, or an album in a collection, gives the length of one episode or none.
    val length = items.sumOf { it.duration ?: 0 }.takeIf { it > 0 && items.none { item -> item.type in HOLDS_ITEMS } }?.let(MediaFormat::duration)
    if (length != null && items.all { it.type == "track" && !it.isShortSong }) return length
    return listOfNotNull(MediaFormat.count(items), length).joinToString(" · ")
}

/** What stands under the title of a playlist or a collection once its titles are here; null for anything else. */
internal fun contentsLine(details: ItemDetails): String? =
    details.children?.takeIf { details.item.type == Playlist.TYPE || details.item.type == MediaCollection.TYPE }?.let(::listSummary)
