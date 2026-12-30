package gg.multiplex.android.ui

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
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem

/** The screens behind the navigation bar. You is not one of them: it opens a drawer over whichever is showing. */
enum class Destination(val label: String) {
    Home("Home"),
    Library("Library"),
    Search("Search"),
}

/** The bar's last item, a button rather than a destination. */
const val YOU = "You"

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

    /** A member of a cast, with everything they are in on [server]. */
    data class Person(val server: VerifiedServer, val id: String, val name: String, val thumb: String?) : Page {
        override val key: String get() = "person:${server.machineIdentifier}:$id"
    }

    data object Lobby : Page {
        override val key = "lobby"
    }

    data object Playback : Page {
        override val key = "playback"
    }

    data object About : Page {
        override val key = "about"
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
    var youOpen by mutableStateOf(false)
    var switcherOpen by mutableStateOf(false)
    var musicOpen by mutableStateOf(false)

    /** The library picked since launch; until then the Library tab reopens the last one used. */
    var library by mutableStateOf<LibrarySource?>(null)
        private set

    override var enteredRoom by mutableStateOf(enteredRoom)
    override val inLobby: Boolean get() = page == Page.Lobby

    /** Pages scrolled past their artwork, whose top bar frosts. */
    val scrolled = mutableStateMapOf<String, Boolean>()

    val page: Page? get() = pages.lastOrNull()

    /** Goes to [next], leaving any page open over the current destination. */
    fun select(next: Destination) {
        pages = emptyList()
        destination = next
    }

    fun push(next: Page) {
        // A second tap on what is already open, such as a crumb, changes nothing.
        if (page?.key != next.key) pages = pages.filterNot { it.key == next.key } + next
    }

    fun back() {
        pages = pages.dropLast(1)
    }

    fun closeSheets() {
        sheet = null
        youOpen = false
        switcherOpen = false
        musicOpen = false
    }

    override fun openLobby() {
        sheet = null
        youOpen = false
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

    fun openLibrary(source: LibrarySource) {
        library = source
        if (source is LibrarySource.OnServer) viewModel.lastLibrary = source.ref
        select(Destination.Library)
    }

    companion object {
        /** Survives a recreated activity: the tab, the player, and the room already entered. */
        fun saver(viewModel: AppViewModel): Saver<Navigator, Any> = listSaver(
            save = { listOf(it.destination.name, it.playerOpen, it.enteredRoom) },
            restore = { (destination, player, room) ->
                Navigator(viewModel, Destination.entries.firstOrNull { it.name == destination } ?: Destination.Home, player == true, room as? String)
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
