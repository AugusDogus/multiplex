package gg.multiplex.android.ui.tv

import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.text.input.clearText
import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.ui.RoomNavigation
import gg.multiplex.android.ui.screens.SettingsPane
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.playback.PlaybackSetting

/** A full page. The first on the stack is a menu destination; the rest were opened from it. */
internal sealed interface TvPage {
    val key: String

    data object Search : TvPage {
        override val key = "search"
    }

    data object Home : TvPage {
        override val key = "home"
    }

    data class Library(val source: LibrarySource.OnServer) : TvPage {
        override val key: String get() = "library:${source.ref.saved}"
    }

    data class LiveTv(val server: VerifiedServer) : TvPage {
        override val key: String get() = "live:${server.machineIdentifier}"
    }

    data object AllLibraries : TvPage {
        override val key = "libraries"
    }

    data object Watchlist : TvPage {
        override val key = "watchlist"
    }

    data object Downloads : TvPage {
        override val key = "downloads"
    }

    data class Item(val server: VerifiedServer, val item: MediaItem) : TvPage {
        override val key: String get() = "item:${server.machineIdentifier}:${item.ratingKey}"
    }

    data class Grid(val server: VerifiedServer, val title: String, val path: String) : TvPage {
        override val key: String get() = "grid:${server.machineIdentifier}:$path"
    }

    /** A member of a cast, with everything they are in on [server]. */
    data class Person(val server: VerifiedServer, val id: String, val name: String) : TvPage {
        override val key: String get() = "person:${server.machineIdentifier}:$id"
    }

    data object Lobby : TvPage {
        override val key = "lobby"
    }
}

/** What the side panel shows. A choice inside one stacks another on top, and Back takes it off. */
internal sealed interface TvPanel {
    /** Everything to do with a title. [page] is null on a card, whose title has a page to go to. */
    data class Options(val server: VerifiedServer, val item: MediaItem, val onPage: Boolean) : TvPanel
    data class Summary(val stage: TvStage) : TvPanel
    data class Playlists(val server: VerifiedServer, val item: MediaItem) : TvPanel
    data class Info(val server: VerifiedServer, val item: MediaItem) : TvPanel
    data class Room(val id: String, val title: String) : TvPanel
    data object Account : TvPanel
    data object Servers : TvPanel

    /** The profiles alone, for a viewer whose server cannot be opened. [current] is the one signed in. */
    data class Profiles(val current: String?) : TvPanel
    data class ProfilePin(val user: HomeUser) : TvPanel
    data object StartRoom : TvPanel
    data object Invite : TvPanel
    data class Filter(val page: TvPage.Library) : TvPanel
    data class FilterValues(val page: TvPage.Library, val filter: String) : TvPanel
    data class Sort(val page: TvPage.Library) : TvPanel
    data class Type(val page: TvPage.Library) : TvPanel
    data class LibraryOptions(val source: LibrarySource.OnServer) : TvPanel
    /** A download that has not finished. */
    data class Unfinished(val key: DownloadKey) : TvPanel
    data class Program(val server: VerifiedServer, val dvr: Dvr, val channel: Channel, val airing: EpgAiring, val onNow: EpgAiring?) : TvPanel
    data object PlayerSettings : TvPanel

    /** The room, from its own video. */
    data object PlayerRoom : TvPanel
    data class PlayerSetting(val pane: SettingsPane) : TvPanel
    data object Playback : TvPanel
    data class PlaybackChoices(val setting: PlaybackSetting) : TvPanel
    data object About : TvPanel
}

/** What owns focus. Only the topmost layer on screen does. */
internal enum class TvLayer { Page, Notice, Menu, Music, Player, Panel, Photos }

/** What the Back button does next. */
internal enum class BackStep { PopPanel, CloseMenu, PopPage, ScrollToTop, OpenMenu, Exit }

/**
 * Back on television: out of whatever is on top, up to the top of the page, then the menu, then
 * out of the app. A menu opened by pressing left closes again, since Back there means "never mind".
 */
internal fun backStep(panels: Int, menuOpen: Boolean, menuByBack: Boolean, pages: Int, atTop: Boolean): BackStep = when {
    panels > 0 -> BackStep.PopPanel
    menuOpen -> if (menuByBack) BackStep.Exit else BackStep.CloseMenu
    pages > 1 -> BackStep.PopPage
    !atTop -> BackStep.ScrollToTop
    else -> BackStep.OpenMenu
}

/** Where the viewer is, and every way to get somewhere else, with the focus of each place kept until it is left for good. */
@Stable
internal class TvNavigator(private val viewModel: AppViewModel) : RoomNavigation {
    var pages by mutableStateOf<List<TvPage>>(listOf(TvPage.Home))
        private set
    var panels by mutableStateOf<List<TvPanel>>(emptyList())
        private set
    var menuOpen by mutableStateOf(false)
        private set
    var menuByBack by mutableStateOf(false)
        private set
    override var playerOpen by mutableStateOf(false)
    var musicOpen by mutableStateOf(false)

    /** Whether a server that is gone has its notice up, and whether the viewer went there. */
    var hasNotice by mutableStateOf(false)
    var onNotice by mutableStateOf(false)
    override var enteredRoom by mutableStateOf<String?>(null)
    override val inLobby: Boolean get() = page == TvPage.Lobby

    /** The channel being waited for: the guide stays up, with progress on its program, until it plays. */
    var awaiting by mutableStateOf<String?>(null)
        private set

    /** What is typed into Search. */
    val words = TextFieldState()

    val page: TvPage get() = pages.last()
    val root: TvPage get() = pages.first()

    private val focuses = mutableMapOf<String, TvFocus>()
    private val panelFocuses = mutableMapOf<TvPanel, TvFocus>()
    val menuFocus = TvFocus()

    fun focus(page: TvPage): TvFocus = focuses.getOrPut(page.key) { TvFocus() }
    fun focus(panel: TvPanel): TvFocus = panelFocuses.getOrPut(panel) { TvFocus() }

    fun back(): BackStep = backStep(panels.size, menuOpen, menuByBack, pages.size, focus(page).atTop)

    fun run(step: BackStep) {
        when (step) {
            BackStep.PopPanel -> popPanel()
            BackStep.CloseMenu -> closeMenu()
            BackStep.PopPage -> pop()
            BackStep.ScrollToTop -> focus(page).top()
            BackStep.OpenMenu -> openMenu(byBack = true)
            BackStep.Exit -> Unit
        }
    }

    /** Goes on from where the viewer got while [waiting] for the server, which then starts over. */
    fun takeOver(waiting: TvNavigator) {
        pages = waiting.pages
        panels = waiting.panels
        menuOpen = waiting.menuOpen
        menuByBack = waiting.menuByBack
        waiting.menuFocus.current?.let(menuFocus::head)
        words.setTextAndPlaceCursorAtEnd(waiting.words.text.toString())
        waiting.select(TvPage.Home)
        waiting.words.clearText()
    }

    fun openMenu(byBack: Boolean = false) {
        menuFocus.go(FocusSpot(root.key, root.key))
        menuByBack = byBack
        menuOpen = true
    }

    fun closeMenu() {
        menuOpen = false
    }

    /** Goes to a menu destination, leaving everything opened from the last one. */
    fun select(next: TvPage) {
        pages.filterNot { it == root }.forEach { focuses.remove(it.key) }
        pages = listOf(next)
        if (next is TvPage.Library) viewModel.lastLibrary = next.source.ref
        menuOpen = false
        clearPanels()
    }

    fun push(next: TvPage) {
        clearPanels()
        if (page.key == next.key) return
        if (next is TvPage.Library) viewModel.lastLibrary = next.source.ref
        // A page already below is taken from there, so the stack never holds one twice.
        focuses.remove(next.key)
        pages = pages.filterNot { it.key == next.key }.ifEmpty { listOf(TvPage.Home) } + next
    }

    fun pop() {
        if (pages.size < 2) return
        focuses.remove(page.key)
        pages = pages.dropLast(1)
    }

    fun openPanel(panel: TvPanel) {
        panelFocuses.remove(panel)
        panels = panels + panel
    }

    fun popPanel() {
        panels.lastOrNull()?.let { panelFocuses.remove(it) }
        panels = panels.dropLast(1)
    }

    fun clearPanels() {
        panels = emptyList()
        panelFocuses.clear()
    }

    override fun openLobby() {
        musicOpen = false
        menuOpen = false
        push(TvPage.Lobby)
    }

    override fun closeLobby() {
        if (TvPage.Lobby in pages && pages.size > 1) {
            focuses.remove(TvPage.Lobby.key)
            pages = pages - TvPage.Lobby
        }
    }

    /** What pressing a title does: tracks play, photos open the viewer, and everything else has a page. */
    fun open(server: VerifiedServer, item: MediaItem, siblings: List<MediaItem> = listOf(item)) {
        when (item.type) {
            "track", "photo" -> play(server, item, siblings)
            else -> push(TvPage.Item(server, item))
        }
    }

    fun play(server: VerifiedServer, item: MediaItem, siblings: List<MediaItem> = listOf(item), startMs: Long? = null) {
        viewModel.open(server, item, siblings, startMs = startMs)
        clearPanels()
        when (item.type) {
            "photo" -> Unit
            "track" -> musicOpen = true
            else -> playerOpen = true
        }
    }

    fun tune(server: VerifiedServer, dvr: Dvr, airing: EpgAiring, channel: Channel) {
        clearPanels()
        awaiting = airing.ratingKey
        viewModel.tune(server, dvr, airing, channel)
    }

    /** The channel started, or gave up. */
    fun tuned(playing: Boolean) {
        awaiting = null
        if (playing) playerOpen = true
    }
}
