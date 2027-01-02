package gg.multiplex.android.ui

import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.text.input.clearText
import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.Stable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.Saver
import androidx.compose.runtime.saveable.listSaver
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.ui.primitives.ImageResolver
import gg.multiplex.android.ui.primitives.LocalImages
import gg.multiplex.android.ui.screens.Drawer
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind

/** The places behind the navigation bar, each with something to watch. What finds or sets things is in the top bar. */
enum class Destination(val label: String) {
    Home("Home"),
    Library("Library"),
    LiveTv("Live TV"),
    Downloads("Downloads"),
    ;

    companion object {
        /** What the bar has, in order. Live TV is there only [withLiveTv]. */
        fun places(withLiveTv: Boolean): List<Destination> = entries.filter { it != LiveTv || withLiveTv }
    }
}

/** A page opened from a destination, on top of it. */
internal sealed interface Page {
    /** Names the page's saved scroll position. */
    val key: String

    data class Item(val server: VerifiedServer, val item: MediaItem) : Page {
        override val key: String get() = "item:${server.machineIdentifier}:${item.ratingKey}"
    }

    /** Everything behind a hub's title. */
    data class Grid(val server: VerifiedServer, val title: String, val path: String) : Page {
        override val key: String get() = "grid:${server.machineIdentifier}:$path"
    }

    /** The titles of one [category], such as Comedy, of the library [source]. */
    data class Category(val source: LibrarySource.OnServer, val category: LibraryCategory) : Page {
        override val key: String get() = "category:${source.server.machineIdentifier}:${category.key}"
    }

    /** A member of a cast, with everything they are in on [server]. */
    data class Person(val server: VerifiedServer, val id: String, val name: String, val thumb: String?) : Page {
        override val key: String get() = "person:${server.machineIdentifier}:$id"
    }

    data object Lobby : Page {
        override val key = "lobby"
    }

    /** What the top bar opens from any place. It belongs to none of them. */
    sealed interface Tool : Page

    data object Search : Tool {
        override val key = "search"
    }

    data object Watchlist : Tool {
        override val key = "watchlist"
    }
}

/** A sheet about one item, over any screen. */
internal sealed interface ItemSheet {
    val server: VerifiedServer
    val item: MediaItem

    data class Playlists(override val server: VerifiedServer, override val item: MediaItem) : ItemSheet
    data class Info(override val server: VerifiedServer, override val item: MediaItem) : ItemSheet
    data class ContinueWatching(override val server: VerifiedServer, override val item: MediaItem) : ItemSheet
}

/** Where the viewer is, and every way to get somewhere else. */
@Stable
internal class Navigator(private val viewModel: AppViewModel, destination: Destination = Destination.Home, playerOpen: Boolean = false, enteredRoom: String? = null) : RoomNavigation {
    var destination by mutableStateOf(destination)
        private set
    var pages by mutableStateOf<List<Page>>(emptyList())
        private set
    override var playerOpen by mutableStateOf(playerOpen)
    var sheet by mutableStateOf<ItemSheet?>(null)

    /** What the account drawer shows while it is open. */
    var drawer by mutableStateOf<Drawer?>(null)
    var switcherOpen by mutableStateOf(false)
    var musicOpen by mutableStateOf(false)

    /** What is typed into Search. */
    val words = TextFieldState()

    /** Set when Search was just opened to type in it, until its keyboard is up. Coming back to it is not that. */
    var wantsToType by mutableStateOf(false)

    /** The library picked since launch; until then the Library tab reopens the last one used. */
    var library by mutableStateOf<LibrarySource.OnServer?>(null)
        private set

    /** The server whose Live TV was picked, where several have it. */
    var liveTv by mutableStateOf<LibrarySource.OnServer?>(null)

    private class Origin(val destination: Destination, val pages: List<Page>, val library: LibrarySource.OnServer?)

    /** Where something other than the bar led away from, which Back returns to. */
    private var origin by mutableStateOf<Origin?>(null)

    override var enteredRoom by mutableStateOf(enteredRoom)
    override val inLobby: Boolean get() = page == Page.Lobby

    /** Pages scrolled past their artwork, whose top bar frosts. */
    val scrolled = mutableStateMapOf<String, Boolean>()

    val page: Page? get() = pages.lastOrNull()

    /** The place the bar marks. None while Search or the Watchlist is open, or something found there. */
    val place: Destination? get() = destination.takeIf { pages.none { it is Page.Tool } }

    val canGoBack: Boolean get() = pages.isNotEmpty() || destination != Destination.Home || origin != null

    /** Goes to [next], leaving any page open over the current destination. */
    fun select(next: Destination) {
        origin = null
        pages = emptyList()
        destination = next
    }

    /** Goes to [next] from a button that is not on the bar, with a way back to what is open now. */
    private fun lead(next: Destination) {
        val from = Origin(destination, pages, library)
        select(next)
        if (from.destination != next || from.pages.isNotEmpty()) origin = from
    }

    fun openDownloads() = lead(Destination.Downloads)

    /** A new search, with the keyboard up. */
    fun openSearch() {
        if (Page.Search !in pages) {
            words.clearText()
            viewModel.clearSearch()
        }
        wantsToType = true
        push(Page.Search)
    }

    fun push(next: Page) {
        // A second tap on what is already open, such as a crumb, changes nothing.
        if (page?.key != next.key) pages = pages.filterNot { it.key == next.key } + next
    }

    fun back() {
        if (pages.isNotEmpty()) {
            pages = pages.dropLast(1)
            return
        }
        val from = origin
        select(from?.destination ?: Destination.Home)
        if (from == null) return
        pages = from.pages
        library = from.library
    }

    /** Goes on from where the viewer got while [waiting] for the server, which then starts over. */
    fun takeOver(waiting: Navigator) {
        if (waiting.isUntouched) return
        destination = waiting.destination
        pages = waiting.pages
        drawer = waiting.drawer
        words.setTextAndPlaceCursorAtEnd(waiting.words.text.toString())
        waiting.destination = Destination.Home
        waiting.pages = emptyList()
        waiting.drawer = null
        waiting.words.clearText()
    }

    private val isUntouched: Boolean get() = destination == Destination.Home && pages.isEmpty() && drawer == null && words.text.isEmpty()

    fun closeSheets() {
        sheet = null
        drawer = null
        switcherOpen = false
        musicOpen = false
    }

    override fun openLobby() {
        sheet = null
        drawer = null
        push(Page.Lobby)
    }

    override fun closeLobby() {
        pages = pages - Page.Lobby
    }

    /** What tapping [item] does: tracks play, photos open the lightbox, and everything else has a page. */
    fun open(server: VerifiedServer, item: MediaItem, siblings: List<MediaItem> = listOf(item)) {
        when (item.type) {
            "track", "photo" -> viewModel.open(server, item, siblings)
            else -> push(Page.Item(server, item))
        }
    }

    fun openHub(server: VerifiedServer, hub: Hub) {
        hub.fullKey?.let { push(Page.Grid(server, hub.title, it)) }
    }

    fun play(server: VerifiedServer, item: MediaItem, siblings: List<MediaItem> = listOf(item), startMs: Long? = null) {
        viewModel.open(server, item, siblings, startMs = startMs)
        if (item.type != "track" && item.type != "photo") playerOpen = true
    }

    fun openLibrary(source: LibrarySource.OnServer) {
        if (source.kind == MediaKind.LiveTv) {
            liveTv = source
            return lead(Destination.LiveTv)
        }
        lead(Destination.Library)
        library = source
        viewModel.lastLibrary = source.ref
    }

    companion object {
        /** Survives a recreated activity: the place, Search and the Watchlist, the player, the room already entered, and the words searched for. */
        fun saver(viewModel: AppViewModel): Saver<Navigator, Any> = listSaver(
            save = { listOf(it.destination.name, it.playerOpen, it.enteredRoom, it.words.text.toString(), it.pages.filterIsInstance<Page.Tool>().joinToString(" ") { page -> page.key }) },
            restore = { (destination, player, room, typed, tools) ->
                Navigator(viewModel, Destination.entries.firstOrNull { it.name == destination } ?: Destination.Home, player == true, room as? String)
                    .apply {
                        words.setTextAndPlaceCursorAtEnd(typed as? String ?: "")
                        pages = (tools as? String).orEmpty().split(' ').mapNotNull { key -> listOf(Page.Search, Page.Watchlist).firstOrNull { it.key == key } }
                    }
            },
        )
    }
}

@Composable
internal fun rememberNavigator(viewModel: AppViewModel): Navigator = rememberSaveable(saver = Navigator.saver(viewModel)) { Navigator(viewModel) }

internal val LocalNavigator = staticCompositionLocalOf<Navigator> { error("LocalNavigator is provided by the shell.") }

/** The server the items on screen come from: what every action on them talks to. */
internal val LocalServer = compositionLocalOf<VerifiedServer> { error("LocalServer is provided by ServerScope.") }

/** This profile's copies of the items on [LocalServer], by rating key. */
internal val LocalDownloads = compositionLocalOf<Map<String, DownloadState>> { emptyMap() }

/** Everything in [content] is on [server]: its artwork, its downloads and the actions on it. */
@Composable
internal fun ServerScope(viewModel: AppViewModel, server: VerifiedServer, content: @Composable () -> Unit) {
    val reached = LocalKnownServers.current[server.machineIdentifier] ?: server
    val images = remember(reached) { ImageResolver { path, width, height -> LibraryClient.imageUrl(reached, path, width, height) } }
    val states by viewModel.downloads.collectAsState()
    val downloads = remember(states, server) { viewModel.scopeOn(server)?.let { DownloadManager.scoped(states, it) }.orEmpty() }
    CompositionLocalProvider(LocalServer provides server, LocalImages provides images, LocalDownloads provides downloads, content = content)
}
