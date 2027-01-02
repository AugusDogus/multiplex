package gg.multiplex.android.tv

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.luminance
import gg.multiplex.android.Home
import gg.multiplex.android.LibrarySource
import gg.multiplex.android.LibraryTab
import gg.multiplex.android.LiveTv
import gg.multiplex.android.PlayState
import gg.multiplex.android.Remote
import gg.multiplex.android.RoomStart
import gg.multiplex.android.ServerShelf
import gg.multiplex.android.TogetherState
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.android.playback.VideoPlayback
import gg.multiplex.android.ui.screens.LocalCopy
import gg.multiplex.android.ui.screens.WatchlistToggle
import gg.multiplex.android.ui.screens.canInviteHere
import gg.multiplex.android.ui.tv.BELOW
import gg.multiplex.android.ui.tv.BackStep
import gg.multiplex.android.ui.tv.BrowseGrid
import gg.multiplex.android.ui.tv.CardShape
import gg.multiplex.android.ui.tv.Direction
import gg.multiplex.android.ui.tv.FocusMemory
import gg.multiplex.android.ui.tv.FocusRow
import gg.multiplex.android.ui.tv.FocusSpot
import gg.multiplex.android.ui.tv.GuideLine
import gg.multiplex.android.ui.tv.NAMES_SCRIM
import gg.multiplex.android.ui.tv.PLAYER_BUTTONS
import gg.multiplex.android.ui.tv.PROMPT
import gg.multiplex.android.ui.tv.PlayerBack
import gg.multiplex.android.ui.tv.SCRUBBER
import gg.multiplex.android.ui.tv.Scrub
import gg.multiplex.android.ui.tv.TvCardModel
import gg.multiplex.android.ui.tv.TvGridModel
import gg.multiplex.android.ui.tv.TvItemAction
import gg.multiplex.android.ui.tv.TvPage
import gg.multiplex.android.ui.tv.TvSettings
import gg.multiplex.android.ui.tv.TvStage
import gg.multiplex.android.ui.tv.TvTier
import gg.multiplex.android.ui.tv.VIDEO
import gg.multiplex.android.ui.tv.asksWho
import gg.multiplex.android.ui.tv.averageOf
import gg.multiplex.android.ui.tv.backStep
import gg.multiplex.android.ui.tv.beforeSearch
import gg.multiplex.android.ui.tv.cardsOf
import gg.multiplex.android.ui.tv.downloadCards
import gg.multiplex.android.ui.tv.guideStep
import gg.multiplex.android.ui.tv.homeShelves
import gg.multiplex.android.ui.tv.itemActions
import gg.multiplex.android.ui.tv.libraryTabs
import gg.multiplex.android.ui.tv.lobbyActions
import gg.multiplex.android.ui.tv.menuItems
import gg.multiplex.android.ui.tv.noticeWays
import gg.multiplex.android.ui.tv.playerBack
import gg.multiplex.android.ui.tv.playerButtons
import gg.multiplex.android.ui.tv.playerRows
import gg.multiplex.android.ui.tv.promptItems
import gg.multiplex.android.ui.tv.searchShelves
import gg.multiplex.android.ui.tv.watchlistCards
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.PersonHit
import gg.multiplex.core.media.SearchGroup
import gg.multiplex.core.media.SearchHit
import gg.multiplex.core.media.SearchResults
import gg.multiplex.core.media.Section
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.DownloadRecord
import gg.multiplex.core.offline.DownloadTicket
import gg.multiplex.core.playback.AutoPlay
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.core.reach.ReachWhy
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.ServerLoss
import gg.multiplex.core.reach.Servers
import gg.multiplex.core.reach.Unreached
import gg.multiplex.core.together.Room
import gg.multiplex.tokens.MultiplexTokens
import java.io.File
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** What each TV page is made of, against the shared contract every TV client follows. */
class TvPagesTest {
    private val contract: JsonObject = run {
        val path = System.getProperty("multiplex.parityContract") ?: error("multiplex.parityContract system property is not set by Gradle")
        Json.parseToJsonElement(File(path).readText()).jsonObject.getValue("tvNavigation").jsonObject
    }

    private fun labels(key: String): List<String> = contract.getValue(key).jsonArray.map { it.jsonPrimitive.content }

    private val den = VerifiedServer("Den", "den", "https://den", "t", local = true, relay = false, owned = true)
    private val cabin = VerifiedServer("Cabin", "cabin", "https://cabin", "t", local = false, relay = false)
    private val session = Session(PlexUser(1, "u1", "augie", "Augie"), "token")
    private val media = listOf(MediaInfo(container = "mkv", parts = listOf(Part("/p/1", "mkv"))))
    private val movie = MediaItem("1", "/library/metadata/1", "movie", "Heat", guid = "plex://movie/abc", year = 1995, duration = 10_200_000, viewOffset = 600_000, contentRating = "R", art = "/art", thumb = "/thumb", media = media)
    private val episode = MediaItem("3", "/library/metadata/3", "episode", "Freedom Day", grandparentTitle = "Silo", parentIndex = 1, index = 1, thumb = "/still", art = "/showart", media = media)

    private fun shelf(server: VerifiedServer, vararg sections: Section, live: Boolean = false) =
        ServerShelf(server.machineIdentifier, server.name, Remote.Loaded(LibrarySource.of(server, sections.toList(), hasLiveTv = live)))

    private val movies = Section("1", "movie", "Movies")
    private val anime = Section("4", "show", "Anime")

    // A server that is gone

    @Test
    fun `the notice offers another server only on pages of Home's, and downloads only when there are any`() {
        val state = Reaching("Den", "Augie", Unreached(ReachWhy.Server))
        fun ways(isHome: Boolean, hasDownloads: Boolean, homeBlocked: Boolean) = noticeWays(state, isHome, hasDownloads, homeBlocked).map { it.items }
        assertEquals(listOf(listOf("again", "servers"), listOf("offline")), ways(isHome = true, hasDownloads = true, homeBlocked = false))
        assertEquals(listOf(listOf("again")), ways(isHome = false, hasDownloads = false, homeBlocked = false))
        assertEquals(listOf(listOf("again", "servers"), listOf("allow")), ways(isHome = true, hasDownloads = false, homeBlocked = true))
    }

    // Menu

    @Test
    fun `the menu is Search, Home, Watchlist, the libraries, then the contract's trailing entries`() {
        val items = menuItems(den, listOf(shelf(den, movies, anime, live = true)), pins = emptyList())
        assertEquals(labels("menuLeading") + listOf("Movies", "Anime") + labels("menuTrailing"), items.map { it.label })
        assertTrue(labels("bannedDestinations").none { banned -> items.any { it.label == banned } })
        assertNull("one server needs no naming", items[3].detail)
    }

    @Test
    fun `pins decide the libraries and their order, and several servers are named`() {
        val shelves = listOf(shelf(den, movies, anime), shelf(cabin, Section("9", "movie", "Classics")))
        val pinned = listOf(shelves[1], shelves[0]).map { (it.libraries as Remote.Loaded).value.first() }
        val items = menuItems(den, shelves, pinned.mapNotNull { it.pin })
        assertEquals(listOf("Search", "Home", "Watchlist", "Classics", "Movies", "All Libraries", "Downloads"), items.map { it.label })
        assertEquals(listOf("Cabin", "Den"), items.subList(3, 5).map { it.detail })
        assertFalse("no tuner, no Live TV", items.any { it.page is TvPage.LiveTv })
    }

    // Back

    @Test
    fun `Back leaves what is on top, then goes up, then to the menu, then out`() {
        assertEquals(BackStep.PopPanel, backStep(panels = 2, menuOpen = false, menuByBack = false, pages = 2, atTop = false))
        assertEquals(BackStep.PopPage, backStep(0, menuOpen = false, menuByBack = false, pages = 2, atTop = false))
        assertEquals(BackStep.ScrollToTop, backStep(0, menuOpen = false, menuByBack = false, pages = 1, atTop = false))
        assertEquals(BackStep.OpenMenu, backStep(0, menuOpen = false, menuByBack = false, pages = 1, atTop = true))
        assertEquals(BackStep.Exit, backStep(0, menuOpen = true, menuByBack = true, pages = 1, atTop = true))
        assertEquals("opened by pressing left, Back means never mind", BackStep.CloseMenu, backStep(0, menuOpen = true, menuByBack = false, pages = 1, atTop = true))
    }

    @Test
    fun `who is watching is asked once after signing in, and not again of the profile picked`() {
        assertFalse(asksWho(signedIn = false, askedAs = null, current = "augie"))
        assertTrue(asksWho(signedIn = true, askedAs = null, current = "augie"))
        assertTrue("still up while the PIN is typed", asksWho(signedIn = true, askedAs = "augie", current = "augie"))
        assertFalse(asksWho(signedIn = true, askedAs = "augie", current = "kid"))
    }

    // Home

    private val airing = EpgAiring("a1", "ch1", "News", 0, 3_600_000, onAir = true, partKey = null)
    private val home = Home(
        session,
        den,
        listOf(den),
        libraries = listOf(Library(MediaKind.Movies, movies, listOf(movie))),
        continueWatching = listOf(movie, episode),
        liveTv = LiveTv(listOf(Dvr("1", null, "l") to listOf(Channel("ch1", "One"), Channel("ch2", "Two"))), listOf(airing), 0, 14_400_000),
        hubs = listOf(Hub("home.movies.recent", "Recently Added Movies", items = listOf(movie), key = "/hub", more = true)),
    )

    private fun shelves(home: Home, together: TogetherState = TogetherState.Lobby(listOf(Room("r1", "Heat")))) =
        homeShelves(home, together, emptyMap(), null, nowMs = 1_800_000, awaiting = null)

    @Test
    fun `Home leads with the contract's shelves in order, then the server's own`() {
        assertEquals(labels("homeShelves") + "Recently Added Movies", shelves(home).map { it.title })
    }

    @Test
    fun `empty shelves are left out`() {
        val bare = home.copy(continueWatching = emptyList(), liveTv = null, hubs = emptyList())
        assertTrue(shelves(bare, TogetherState.Lobby(emptyList())).isEmpty())
    }

    @Test
    fun `Continue Watching and rooms are stills, hubs end in View All, and On Now lists only channels with something on`() {
        val found = shelves(home).associateBy { it.title }
        val resuming = found.getValue("Continue Watching").cards
        assertEquals(listOf(CardShape.Still, CardShape.Still), resuming.map { it.shape })
        assertEquals("a film shows its backdrop, an episode its own still", listOf("/art", "/still"), resuming.map { it.image })
        assertEquals(CardShape.Still, found.getValue("Watch Together").cards.single().shape)
        assertEquals("View All", found.getValue("Recently Added Movies").cards.last().label)
        assertEquals(listOf("One · 30m left"), found.getValue("On Now").cards.single().lines)
    }

    @Test
    fun `a Watchlist title keeps its picture and its place once it is found on this server`() {
        val list = listOf(WatchlistItem("abc", "movie", "Heat", guid = "plex://movie/abc", thumb = "https://plex/heat"), WatchlistItem("w1", "movie", "Ronin"))
        fun cards(libraries: List<Library>) = watchlistCards(list, home.copy(libraries = libraries))
        val before = cards(emptyList())
        val found = cards(home.libraries)
        assertEquals(before.map { it.key to it.image }, found.map { it.key to it.image })
        assertEquals("https://plex/heat", found.first().image)
        assertEquals(listOf(movie, null), found.map { (it as? TvCardModel.Listed)?.owned })
    }

    // Titles

    @Test
    fun `names and years over dimmed artwork can be read, even when it is plain white`() {
        val dark = MultiplexTokens.palette(TvTier, prefersLight = false)
        fun ratio(text: Color, ground: Color) = (text.compositeOver(ground).luminance() + 0.05f) / (ground.luminance() + 0.05f)
        val grounds = listOf(
            dark.canvas.copy(alpha = NAMES_SCRIM).compositeOver(Color.White),
            lerp(dark.canvas, Color.White, MultiplexTokens.Primitive.FrameAmbientTint),
        )
        grounds.forEach { ground -> assertTrue(ratio(dark.textSecondary, ground) >= 4.5f && ratio(dark.textPrimary, ground) >= 4.5f) }
    }

    @Test
    fun `the title block shows time left in place of the runtime, and the rating apart`() {
        val stage = TvStage.of(den, movie)
        assertEquals(listOf("1995", "2h 40m left"), stage.facts)
        assertEquals("R", stage.rating)
        assertNull("scores and credits are for a title's own page", stage.score)
        assertEquals("Silo" to "Freedom Day", TvStage.of(den, episode).let { it.title to it.subtitle })
    }

    @Test
    fun `a film has the contract's actions in order, and an album only what applies`() {
        val toggle = WatchlistToggle(WatchlistItem("abc", "movie", "Heat"), onList = false, saving = false)
        assertEquals(labels("itemActions"), itemActions(movie, PlayState.Ready(movie), toggle).map { it.label })
        assertEquals(listOf(TvItemAction.Play, TvItemAction.More), itemActions(movie.copy(type = "album", summary = "Live."), PlayState.Loading, null))
        assertEquals(listOf(TvItemAction.WatchTogether, TvItemAction.Watched, TvItemAction.More), itemActions(movie.copy(type = "show"), PlayState.Nothing, null))
        assertEquals("no empty panel to get stuck in", emptyList<TvItemAction>(), itemActions(movie.copy(type = "photoalbum", viewOffset = null), PlayState.Nothing, null))
    }

    // Library

    @Test
    fun `library tabs follow the contract and show only with something in them`() {
        val collection = Remote.Loaded(listOf(MediaCollection("1", "/c", "C")))
        val category = Remote.Loaded(listOf(LibraryCategory("/g", "Drama")))
        assertEquals(labels("libraryTabs"), LibraryTab.entries.map { it.label })
        assertEquals(listOf("Recommended", "Library", "Collections", "Categories"), libraryTabs(Remote.Loading, collection, Remote.Loaded(emptyList()), category).map { it.label })
        assertEquals(listOf("Library"), libraryTabs(Remote.Loaded(emptyList()), Remote.Loading, Remote.Loading, Remote.Idle).map { it.label })
        assertEquals("the open one does not go away while it is read again", listOf("Library", "Collections"), libraryTabs(Remote.Loaded(emptyList()), Remote.Loading, Remote.Loading, Remote.Idle, open = LibraryTab.Collections).map { it.label })
    }

    @Test
    fun `a grid knows where every position is, so a letter can jump to it`() {
        val items = (0 until 20).map { movie.copy(ratingKey = "$it") }
        val grid = TvGridModel.of(cardsOf(den, items), prefix = "browse:")
        assertEquals(6, grid.columns)
        assertEquals(13, grid.position(FocusSpot("browse:2", "13")))
        assertNull(grid.position(FocusSpot("tabs", "Library")))
        assertEquals(listOf(6, 6, 6, 2), grid.rows.map { it.items.size })
    }

    // Search

    @Test
    fun `results are grouped by kind with people, and name their server only when there are several`() {
        val results = SearchResults(
            listOf(SearchGroup("Movies", listOf(SearchHit(den, movie))), SearchGroup("TV Shows & Episodes", listOf(SearchHit(cabin, episode), SearchHit(den, movie.copy(ratingKey = "5", type = "show"))))),
            emptyList(),
            listOf(PersonHit(den, "Al Pacino", "/x", null, listOf("Movies"))),
        )
        assertEquals(listOf("Movies", "TV Shows", "Episodes", "People"), searchShelves(results, several = true).map { it.title })
        assertEquals(listOf("1995", "Den"), searchShelves(results, several = true).first().cards.single().lines)
        assertEquals(listOf("1995"), searchShelves(results, several = false).first().cards.single().lines)
    }

    @Test
    fun `found collections are a shelf before photos, with their count, on the server that has them`() {
        val heists = MediaItem("901", "/library/collections/901/children", "collection", "Heists", thumb = "/c/901", childCount = 4)
        val photo = MediaItem("7", "/library/metadata/7", "photo", "Heist")
        val results = SearchResults(listOf(SearchGroup("Collections", listOf(SearchHit(cabin, heists))), SearchGroup("Photos", listOf(SearchHit(den, photo)))), emptyList())
        val shelves = searchShelves(results, several = true)
        assertEquals(listOf("Collections", "Photos"), shelves.map { it.title })
        val card = shelves.first().cards.filterIsInstance<TvCardModel.Title>().single()
        assertEquals(listOf("4 items", "Cabin"), card.lines)
        assertEquals(cabin to heists, card.server to card.item)
    }

    // Live TV

    @Test
    fun `walking the channels keeps the time, and a channel with no listings can still be watched`() {
        val tv = LiveTv(
            listOf(Dvr("1", null, "l") to listOf(Channel("a", "A"), Channel("b", "B"), Channel("c", "C"))),
            listOf(EpgAiring("a1", "a", "Long", 0, HOUR * 2, true, null), EpgAiring("b1", "b", "First", 0, HOUR, true, null), EpgAiring("b2", "b", "Second", HOUR, HOUR * 2, false, null)),
            0,
            HOUR * 4,
        )
        val lines = GuideLine.of(tv)
        val from = FocusSpot(lines[0].key, GuideLine.cellKey(lines[0].cells[0]))
        assertEquals("Second", lines[1].at(HOUR + 1).airing.title)
        assertEquals(FocusSpot(lines[1].key, "$HOUR:b2"), guideStep(lines, from, down = true, atMs = HOUR + 1))
        assertEquals(FocusSpot(lines[1].key, "0:b1"), guideStep(lines, from, down = true, atMs = 1))
        assertNull(guideStep(lines, from, down = false, atMs = 1))
        assertEquals("C", lines[2].cells.single().airing.title)
        assertEquals("c", lines[2].cells.single().airing.channelIdentifier)
    }

    // Downloads

    @Test
    fun `a download that has not finished is on the Downloads page, before the finished ones`() {
        val ticket = DownloadTicket(DownloadRecord(DownloadKey("u1", "den", "3"), "Den", episode), addedAtMs = 0)
        val gone = DownloadTicket(DownloadRecord(DownloadKey("u1", "attic", "1"), "Attic", movie), addedAtMs = 0)
        val cards = downloadCards(
            listOf(ticket to DownloadState.Running(40, 100), gone to DownloadState.Waiting(DownloadState.Waiting.Why.Server)),
            copies = listOf(LocalCopy(den, movie, bytes = 3 * 1024L * 1024 * 1024)),
            servers = listOf(den),
        )
        assertEquals(listOf("Silo", "Heat", "Heat"), cards.map { it.label })
        assertEquals(listOf("Downloading, 40%"), cards[0].lines)
        assertEquals("its server is not connected, and it still shows", null, cards[1].server)
        assertEquals(listOf("Waiting for your Plex server"), cards[1].lines)
        assertTrue(cards[2] is TvCardModel.Title)
        assertEquals("each has a place of its own for focus", 3, cards.map { it.key }.toSet().size)
    }

    // Player

    @Test
    fun `the player has the room's button while it plays for one`() {
        assertEquals(listOf("subtitles", "room", "settings"), playerButtons(inRoom = true, canInvite = true))
        assertEquals("in the same place", listOf("subtitles", "together", "settings"), playerButtons(inRoom = false, canInvite = true))
        assertEquals(listOf("subtitles", "settings"), playerButtons(inRoom = false, canInvite = false))
    }

    @Test
    fun `a film can become a room, but not a download while its server is away`() {
        val status = PlaybackStatus.Active(NowPlaying("1", "Heat", null, null, MediaTrack.Video, live = false), 0, 10_200_000, paused = false, buffering = false, rate = 1f, hasNext = false, sampledAtMs = 0)
        val copy = status.copy(nowPlaying = status.nowPlaying.copy(local = true))
        val entry = QueueEntry(PlaybackIntent.Direct(MediaTrack.Video, "file:///1.mkv", "mkv"), status.nowPlaying)
        val video = VideoPlayback(den, movie, entry, PlaybackQuality.Original)
        val here = Servers.Known("u1", mapOf("den" to den))
        val gone = here.copy(gone = mapOf("den" to ServerLoss.Silent))
        assertTrue(canInviteHere(status, video, here, offline = false))
        assertTrue("its server can give it to the others", canInviteHere(copy, video, here, offline = false))
        assertFalse(canInviteHere(copy, video, gone, offline = false))
        assertFalse(canInviteHere(copy, video, here, offline = true))
        assertFalse("only remembered from last time", canInviteHere(copy, video, Servers.Known("u1", mapOf("den" to den.copy(accessToken = ""))), offline = false))
        assertTrue("a stream waits for its server", canInviteHere(status, video, gone, offline = false))
        assertFalse(canInviteHere(copy, video.copy(server = null), here, offline = false))
    }

    @Test
    fun `a prompt takes focus only while no control has it`() {
        val prompt = promptItems(PlayerPrompt.UpNext(episode), AutoPlay.Idle)
        assertEquals(listOf(PROMPT), playerRows(controls = false, prompt, listOf("settings"), emptyList(), emptyList()).map { it.key })
        val shown = playerRows(controls = true, prompt, listOf("settings"), listOf("c1"), emptyList())
        assertEquals(listOf(PROMPT, PLAYER_BUTTONS, SCRUBBER, BELOW), shown.map { it.key })
        assertEquals("the scrubber leads, never the prompt", SCRUBBER, shown.single { it.start }.key)
        assertEquals(listOf(VIDEO), playerRows(controls = false, emptyList(), listOf("settings"), emptyList(), emptyList()).map { it.key })
        assertEquals(listOf("play", "cancel"), promptItems(PlayerPrompt.None, AutoPlay.Countdown(episode, 5)))
    }

    @Test
    fun `player settings are the contract's, in order`() {
        assertEquals(labels("playerSettings"), TvSettings.map { it.second })
    }

    @Test
    fun `scrubbing moves a preview from the playhead, and never past the ends`() {
        fun press(current: Scrub?, forward: Boolean) = Scrub.step(current, positionMs = 60_000, durationMs = 600_000, forward, atMs = 1_000, repeat = false)
        val first = press(null, forward = true)
        assertEquals(70_000L, first.targetMs)
        assertEquals("the next press goes on from the preview", 60_000L, press(first, forward = false).targetMs)
        assertEquals("and from where the player was just sent", 80_000L, press(first.copy(sent = true), forward = true).targetMs)
        assertFalse("which is a new scrub", press(first.copy(sent = true), forward = true).sent)
        assertEquals(0L, press(Scrub(5_000, atMs = 0), forward = false).targetMs)
        assertEquals(600_000L, press(Scrub(595_000, atMs = 0), forward = true).targetMs)
        assertFalse("the player still reports where it was", Scrub.arrived(targetMs = 70_000, positionMs = 60_000))
        assertTrue(Scrub.arrived(targetMs = 70_000, positionMs = 70_400))
    }

    /** Where a key pressed at 0 and held gets to, on a remote that repeats every [everyMs] from [delayMs] until [untilMs]. */
    private fun held(everyMs: Long, untilMs: Long, delayMs: Long = 400, forward: Boolean = true, fromMs: Long = 0): Scrub {
        val pressed = Scrub.step(null, fromMs, durationMs = 7_200_000, forward, atMs = 0, repeat = false)
        return (delayMs..untilMs step everyMs).fold(pressed) { scrub, at -> Scrub.step(scrub, fromMs, 7_200_000, forward, at, repeat = true) }
    }

    @Test
    fun `a held key goes as far on a slow remote as on a fast one, and gathers speed`() {
        assertEquals(held(everyMs = 50, untilMs = 2_400).targetMs, held(everyMs = 200, untilMs = 2_400).targetMs)
        assertEquals("a late first repeat does not jump", 10_000L, held(everyMs = 50, untilMs = 1_500, delayMs = 1_500).targetMs)
        val travelled = listOf(400L, 800L, 1_600L, 2_400L).map { held(everyMs = 50, untilMs = it).targetMs }
        val speeds = travelled.zipWithNext { a, b -> b - a }.zip(listOf(400, 800, 800)) { distance, ms -> distance / ms }
        assertEquals("speeds rise: $speeds", speeds.sorted().distinct(), speeds)
        assertEquals("the same way back", 7_200_000 - held(50, 1_600).targetMs, held(50, 1_600, forward = false, fromMs = 7_200_000).targetMs)
        val end = held(everyMs = 50, untilMs = 20_000)
        assertEquals(7_200_000L, end.targetMs)
        assertNotEquals("still held at the end, so it has not settled", end, held(everyMs = 50, untilMs = 20_050))
    }

    @Test
    fun `Back cancels a scrub before it does anything else`() {
        val scrub = Scrub(70_000, atMs = 0)
        assertEquals(PlayerBack.CancelScrub, playerBack(scrub, onBelow = false, canHide = true, countdown = false))
        assertEquals("paused, it does not leave the video", PlayerBack.CancelScrub, playerBack(scrub, onBelow = false, canHide = false, countdown = false))
        assertEquals("there is nothing to cancel once the player is told", PlayerBack.HideControls, playerBack(scrub.copy(sent = true), onBelow = false, canHide = true, countdown = false))
        assertEquals(PlayerBack.LeaveBelow, playerBack(null, onBelow = true, canHide = true, countdown = true))
        assertEquals(PlayerBack.CancelCountdown, playerBack(null, onBelow = false, canHide = false, countdown = true))
        assertEquals(PlayerBack.Close, playerBack(null, onBelow = false, canHide = false, countdown = false))
    }

    // Watch Together

    @Test
    fun `the lobby offers Start to everyone, Invite to the host, and always a way out`() {
        fun actions(start: RoomStart = RoomStart.Ready, playing: Boolean = false, hasVideo: Boolean = true, hosting: Boolean = false) = lobbyActions(start, playing, hasVideo, hosting)
        assertEquals(listOf("Start", "Invite", "Leave"), actions(hosting = true))
        assertEquals(listOf("Start", "Leave"), actions())
        assertEquals(listOf("Start", "Leave"), actions(RoomStart.Connecting))
        assertEquals(listOf("Join", "Leave"), actions(playing = true))
        assertEquals(listOf("Leave"), actions(hasVideo = false))
        assertEquals(listOf("Reconnect", "Leave"), actions(RoomStart.Reconnect, hasVideo = false))
        assertEquals("following those who went on comes first", listOf("Follow", "Join", "Leave"), lobbyActions(RoomStart.Ready, playing = true, hasVideo = true, hosting = false, haveGoneOn = true))
    }

    @Test
    fun `the canvas takes the color the artwork is known by, not the gray it averages to`() {
        val mostlyGray = IntArray(20) { if (it < 4) 0xFFE02020.toInt() else 0xFF808080.toInt() }
        val color = averageOf(mostlyGray)
        assertTrue("red leads, got $color", color != null && color.red > color.green * 2)
        val gray = averageOf(IntArray(4) { 0xFF404040.toInt() })
        assertEquals(gray?.red ?: -1f, gray?.blue ?: -2f, 0.01f)
        assertNull(averageOf(intArrayOf()))
    }

    private companion object {
        const val HOUR = 3_600_000L
    }

    @Test
    fun `before anything is typed, search leads right to the last searches, then to categories three across`() {
        val source = LibrarySource.OnServer(den, movies, MediaKind.Movies)
        val categories = (1..8).map { LibraryCategory("/all?genre=$it", "Genre $it") }
        val rows = beforeSearch(listOf("silo", "heat"), listOf(BrowseGrid(source, categories), BrowseGrid(source.copy(section = anime), null)))
        assertEquals(listOf(listOf("words:silo", "words:heat", "clear"), categories.take(3).map { it.key }, categories.subList(3, 6).map { it.key }), rows.map { it.items })
        val memory = FocusMemory().apply { update(listOf(FocusRow("entry", listOf("field"), start = true)) + rows) }
        memory.touch()
        assertEquals(FocusSpot(rows[0].key, "words:silo"), memory.next(Direction.Right))
        assertEquals("nothing to clear", listOf("browse:den/1:0"), beforeSearch(emptyList(), listOf(BrowseGrid(source, categories.take(2)))).map { it.key })
    }
}
