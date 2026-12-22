package gg.multiplex.android

import gg.multiplex.android.ui.screens.HeroCopy
import gg.multiplex.android.ui.screens.LibraryPin
import gg.multiplex.android.ui.screens.LibraryTab
import gg.multiplex.android.ui.screens.detailsMeta
import gg.multiplex.android.ui.screens.episodeNumber
import gg.multiplex.android.ui.screens.heroMetadata
import gg.multiplex.android.ui.screens.linkPrompt
import gg.multiplex.android.ui.screens.openLinkLabel
import gg.multiplex.android.ui.screens.timeLeft
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.Seat
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncplayMachine
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.SourceUri
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/**
 * Loads `spec/conformance/parity.contract.json` and sweeps every Android screen it lists: each
 * screen's reachable states are built from the same pure rules and copy producers the composables
 * call, and every string those states render, plus every literal in the screen's sources, must be
 * free of the contract's banned live UI strings.
 */
class UiStateParityTest {
    private val contract: JsonObject = run {
        val path = System.getProperty("multiplex.parityContract") ?: error("multiplex.parityContract system property is not set by Gradle")
        Json.parseToJsonElement(File(path).readText()).jsonObject
    }
    private val appSources = File(System.getProperty("multiplex.appSources") ?: error("multiplex.appSources system property is not set by Gradle"))
    private val banned = contract.getValue("bannedLiveUiStrings").jsonArray.map { it.jsonPrimitive.content }
    private val screens = contract.getValue("screens").jsonObject.getValue("android").jsonArray.map { it.jsonPrimitive.content }

    // Fixtures

    private val den = VerifiedServer("Den", "machine-den", "https://den.plex.direct:32400", "den-token", local = true, relay = false, owned = true)
    private val cabin = VerifiedServer("Cabin", "machine-cabin", "https://cabin.plex.direct:32400", "cabin-token", local = false, relay = false)
    private val session = Session(PlexUser(1, "uuid-1", "augie", "Augie"), "account-token")

    private fun part(id: Int) = listOf(MediaInfo(container = "mkv", parts = listOf(Part("/library/parts/$id/file.mkv", "mkv"))))

    private val movie = MediaItem(ratingKey = "1", key = "/library/metadata/1", type = "movie", title = "Heat", year = 1995, duration = 10_200_000, media = part(1))
    private val show = MediaItem(ratingKey = "2", key = "/library/metadata/2", type = "show", title = "Silo", year = 2023, summary = "A buried city.")
    private val episode = MediaItem(
        ratingKey = "3",
        key = "/library/metadata/3",
        type = "episode",
        title = "Freedom Day",
        grandparentTitle = "Silo",
        parentIndex = 1,
        index = 1,
        duration = 2_700_000,
        viewOffset = 1_290_000,
        media = part(3),
    )

    private fun library(kind: MediaKind, key: String, items: List<MediaItem>) = Library(kind, Section(key, kind.name.lowercase(), kind.label), items)

    private val home = Home(
        session,
        den,
        listOf(den, cabin),
        libraries = listOf(library(MediaKind.Movies, "1", listOf(movie)), library(MediaKind.Tv, "2", listOf(show)), library(MediaKind.Music, "3", emptyList())),
        continueWatching = listOf(episode),
        liveTv = null,
    )

    private fun idleSession(room: String) = SyncPlaySession(
        SyncPlayOptions(url = "wss://syncplay.plex.tv/ws", token = null, room = room, username = session.user.username),
        transport = { _, _ ->
            object : SyncPlaySocket {
                override fun send(text: String) = true
                override fun close(code: Int, reason: String) = Unit
            }
        },
    )

    private val room = Room("room-1", "Heat", sourceUri = SourceUri(cabin.machineIdentifier, movie.key).toString())
    private fun inRoom(host: String?) = TogetherState.InRoom(room, idleSession(room.id), itemRatingKey = movie.ratingKey, hostUsername = host)

    private fun snapshot(link: LinkState, vararg seats: Pair<String, Boolean?>) = RoomSnapshot(
        machine = SyncplayMachine(session.user.username, 0, paused = true, positionMs = 0, lastUpdateMs = 0),
        seats = seats.associate { (name, ready) -> name to Seat(name, ready) },
        link = link,
    )

    /** Each screen's reachable states, as the text they render. */
    private fun sweep(): Map<String, List<String>> = mapOf(
        "sign-in" to listOf(
            linkPrompt(Endpoints.Live.linkUrl),
            linkPrompt(Endpoints.Emulator("http://127.0.0.1:32401").linkUrl),
            openLinkLabel(Endpoints.Live.linkUrl),
        ),
        "home" to home.continueWatching.flatMap { listOfNotNull(HeroCopy.of(it).title, HeroCopy.of(it).meta) } +
            listOfNotNull(HeroCopy.of(movie).meta),
        "libraries" to LibraryTab.available(home, pins = emptyList(), hasDownloads = false).map { it.label } +
            home.libraries.map { MediaFormat.itemCount(it.items.size) } +
            listOf(true, false).map(LibraryPin::label),
        "rooms-empty" to listOf(SyncStatus.Offline.label) + (0..2).map(WatchTogether::startRoomLabel),
        "rooms-active" to SyncStatus.entries.map { it.label } +
            listOf(RoomStart.Ready, RoomStart.WaitingForReady, RoomStart.WaitingForHost).map(WatchTogether::startHint) +
            listOf(true, false, null).map(WatchTogether::seatStatus) +
            room.title,
        "details-movie" to listOfNotNull(detailsMeta(movie), heroMetadata(movie), timeLeft(movie)),
        "details-show" to listOfNotNull(heroMetadata(show), detailsMeta(episode), episodeNumber(episode), timeLeft(episode)),
        "player-solo" to listOfNotNull(HeroCopy.of(movie).meta),
        "player-room" to listOf(room.title, SyncStatus.InSync.label),
        "search" to listOfNotNull(episodeNumber(episode)?.let { "${episode.grandparentTitle} · $it" }, movie.year?.toString()),
        "account-sheet" to home.servers.map { it.name } + session.user.title,
    )

    /** Sources each screen renders from; the whole app is scanned too. */
    private val screenSources = mapOf(
        "sign-in" to listOf("ui/screens/StatusScreens.kt", "MainActivity.kt", "RoomDeepLink.kt"),
        "home" to listOf("ui/screens/LibraryScreen.kt", "ui/primitives/MultiplexHero.kt", "ui/PhoneTopChrome.kt", "ui/FloatingNavBar.kt"),
        "libraries" to listOf("ui/screens/LibrariesScreen.kt", "ui/screens/LibraryScreen.kt", "ui/screens/LiveTvScreen.kt", "ui/screens/LibraryOrder.kt"),
        "rooms-empty" to listOf("ui/screens/TogetherScreen.kt"),
        "rooms-active" to listOf("ui/screens/TogetherScreen.kt", "ui/primitives/MultiplexRoom.kt", "WatchTogether.kt"),
        "details-movie" to listOf("ui/screens/DetailsSheet.kt"),
        "details-show" to listOf("ui/screens/ShowScreen.kt", "ui/screens/DetailsSheet.kt"),
        "player-solo" to listOf("ui/MultiplexApp.kt", "ui/screens/PlayerControls.kt", "ui/primitives/MultiplexTransport.kt"),
        "player-room" to listOf("ui/MultiplexApp.kt", "ui/screens/TogetherScreen.kt", "ui/primitives/MultiplexRoom.kt"),
        "search" to listOf("ui/screens/SearchScreen.kt"),
        "account-sheet" to listOf("ui/screens/ServerSheet.kt"),
    )

    private fun source(path: String): File = File(appSources, "kotlin/gg/multiplex/android/$path").also { assertTrue("missing source $it", it.isFile) }

    private fun assertClean(where: String, text: String) {
        banned.forEach { assertFalse("$where renders banned live UI string \"$it\"", text.contains(it)) }
    }

    @Test
    fun `the sweep covers exactly the contract's Android screens`() {
        assertTrue(screens.isNotEmpty())
        assertEquals(screens.toSet(), sweep().keys)
        assertEquals(screens.toSet(), screenSources.keys)
    }

    @Test
    fun `no reachable screen state renders a banned live UI string`() {
        sweep().forEach { (screen, texts) ->
            assertTrue("$screen renders nothing", texts.isNotEmpty())
            texts.forEach { assertClean(screen, it) }
        }
    }

    @Test
    fun `no screen source or app source holds a banned live UI string`() {
        screenSources.forEach { (screen, paths) -> paths.forEach { assertClean("$screen ($it)", source(it).readText()) } }
        val all = appSources.walkTopDown().filter { it.isFile && it.extension in setOf("kt", "xml") }.toList()
        assertTrue(all.size > 20)
        all.forEach { assertClean(it.relativeTo(appSources).path, it.readText()) }
    }

    // sign-in

    @Test
    fun `sign-in sends the user to the configured endpoint's link page`() {
        assertEquals("Go to plex.tv/link and enter", linkPrompt(Endpoints.Live.linkUrl))
        assertEquals("Go to http://127.0.0.1:32401/link and enter", linkPrompt(Endpoints.Emulator("http://127.0.0.1:32401/").linkUrl))
        assertEquals("Copy code & open plex.tv/link", openLinkLabel(Endpoints.Live.linkUrl))
        assertEquals("Copy code & open http://127.0.0.1:32401/link", openLinkLabel(Endpoints.Emulator("http://127.0.0.1:32401/").linkUrl))
    }

    // home, details, show: one set of formats

    @Test
    fun `hero, show and details copy use the contract formats`() {
        assertEquals(HeroCopy("Silo", "S1 · E1 · 24m left · Freedom Day"), HeroCopy.of(episode))
        assertEquals(HeroCopy("Heat", "1995 · 2h 50m"), HeroCopy.of(movie))
        assertEquals("1995 · 2h 50m", heroMetadata(movie))
        assertEquals("Silo · S1 · E1", heroMetadata(episode))
        assertEquals("S1 · E1 · 24m left", detailsMeta(episode))
        assertEquals("1995 · 2h 50m", detailsMeta(movie))
        assertEquals("1m left", timeLeft(episode.copy(duration = 1_320_000, viewOffset = 1_290_000)))
        assertNull(timeLeft(movie))
        assertNull(timeLeft(episode.copy(viewOffset = episode.duration)))
    }

    // libraries

    @Test
    fun `empty libraries get no tab`() {
        val tabs = { h: Home, downloads: Boolean -> LibraryTab.available(h, pins = emptyList(), hasDownloads = downloads).map { it.id } }
        assertEquals(listOf("section:1", "section:2"), tabs(home, false))
        assertEquals(listOf("section:1", "section:2", "downloads"), tabs(home, true))
        val emptyOnly = home.copy(libraries = listOf(library(MediaKind.Movies, "1", emptyList())))
        assertEquals(emptyList<String>(), tabs(emptyOnly, false))
    }

    // rooms-empty -> rooms-active

    @Test
    fun `a new room names its video and starts with nobody invited`() {
        val creation = WatchTogether.creation(movie.title, SourceUri(den.machineIdentifier, movie.key))
        assertEquals("Heat", creation.title)
        assertEquals("server://machine-den/com.plexapp.plugins.library/library/metadata/1", creation.sourceUri)
        assertEquals(emptyList<Long>(), creation.users)
    }

    @Test
    fun `friends picked before the room is made are invited with it`() {
        val creation = WatchTogether.creation(movie.title, SourceUri(den.machineIdentifier, movie.key), setOf(9L, 4L))
        assertEquals(listOf(4L, 9L), creation.users)
        assertEquals(listOf("Start room", "Start room with 1 friend", "Start room with 2 friends"), (0..2).map(WatchTogether::startRoomLabel))
    }

    @Test
    fun `a host lands in the lobby, a guest on the video, and a recreated activity stays put`() {
        val hosted = inRoom(host = session.user.username)
        val joined = inRoom(host = null)
        assertEquals(RoomEntry.Lobby, WatchTogether.entry(hosted, lastEntered = null))
        assertEquals(RoomEntry.Player, WatchTogether.entry(joined, lastEntered = null))
        assertEquals(RoomEntry.Player, WatchTogether.entry(joined, lastEntered = "another-room"))
        assertEquals(RoomEntry.Lobby, WatchTogether.entry(joined.copy(itemRatingKey = null), lastEntered = null))
        assertNull(WatchTogether.entry(joined, lastEntered = room.id))
    }

    @Test
    fun `no app source renders text with a trailing ellipsis`() {
        val trailing = Regex(""""[^"\n]*(\.\.\.|…)"""")
        appSources.walkTopDown().filter { it.isFile && it.extension in setOf("kt", "xml") }.forEach { file ->
            assertNull("${file.name} holds ellipsis text", trailing.find(file.readText())?.value)
        }
    }

    @Test
    fun `a room resolves its source on any discovered server, not only the selected one`() {
        val source = SourceUri.parse(room.sourceUri.orEmpty())
        assertEquals(cabin, source?.let { WatchTogether.serverFor(it, home.servers) })
        assertEquals(den, WatchTogether.serverFor(SourceUri(den.machineIdentifier, movie.key), home.servers))
        assertNull(WatchTogether.serverFor(SourceUri("machine-unknown", movie.key), home.servers))
    }

    @Test
    fun `only the host gets Start, and it unlocks once everyone present is ready on an open link`() {
        val host = session.user.username
        assertEquals(RoomStart.WaitingForHost, WatchTogether.start(snapshot(LinkState.Open, host to true, "sam" to true), hostUsername = null))
        assertEquals(RoomStart.WaitingForHost, WatchTogether.start(snapshot(LinkState.Open, host to true, "sam" to true), hostUsername = "sam"))
        assertEquals(RoomStart.WaitingForReady, WatchTogether.start(snapshot(LinkState.Open), host))
        assertEquals(RoomStart.WaitingForReady, WatchTogether.start(snapshot(LinkState.Open, host to true, "sam" to false), host))
        assertEquals(RoomStart.WaitingForReady, WatchTogether.start(snapshot(LinkState.Open, host to true, "sam" to null), host))
        assertEquals(RoomStart.WaitingForReady, WatchTogether.start(snapshot(LinkState.Connecting, host to true, "sam" to true), host))
        assertEquals(RoomStart.Ready, WatchTogether.start(snapshot(LinkState.Open, host to true, "sam" to true), host))
    }

    // player-solo vs player-room

    @Test
    fun `only the room item plays synced, so solo media in a room keeps speed and Up Next`() {
        val lobby = TogetherState.Lobby(emptyList())
        val active = inRoom(host = session.user.username)
        assertFalse("player-solo outside a room", WatchTogether.syncs(lobby, movie.ratingKey))
        assertTrue("player-room plays the room's item", WatchTogether.syncs(active, movie.ratingKey))
        assertFalse("unrelated media in a room is solo", WatchTogether.syncs(active, episode.ratingKey))
        assertFalse("nothing playing", WatchTogether.syncs(active, null))
        assertFalse("a room without a resolved item syncs nothing", WatchTogether.syncs(active.copy(itemRatingKey = null), null))
    }
}
